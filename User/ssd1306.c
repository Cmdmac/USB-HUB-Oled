/********************************** (C) COPYRIGHT *********************************
 * File Name          : ssd1306.c
 * Description        : SSD1306 128x32 OLED 驱动
 *                      I2C 底层支持两种模式(由 hub_config.h 的
 *                      HUB_I2C_USE_BITBANG 选择):
 *                        =0 硬件 I2C1(PC1=SDA, PC2=SCL, WCH EVT 标准库)
 *                        =1 软件 I2C bit-bang(同引脚, 软件逐位, 时序宽松,
 *                           用于与硬件 I2C 交叉定位问题)
 *
 * @Note   接线:
 *           CH32V003         SSD1306 模组
 *           PC2  (SCL)     -> SCL  (接 2.2k~4.7k 上拉至 3.3V)
 *           PC1  (SDA)     -> SDA  (接 2.2k~4.7k 上拉至 3.3V)
 *           3.3V            -> VCC
 *           GND             -> GND
 **********************************************************************************/
#include "ssd1306.h"
#include "hub_config.h"
#include "font8x16.h"

#include "ch32v00x.h"
#include <string.h>

static uint8_t  s_oled_fb[SSD1306_FB_SIZE];   /* 512B 本地显存(列x页 -> 垂直字节) */
static uint16_t s_i2c_err = 0;                /* I2C 传输失败计数(调试用) */

/*==========================================================================
 * I2C 底层模式 A: 软件 I2C(bit-bang)
 *   PC2=SCL, PC1=SDA, 均开漏(靠外部上拉), 信号翻转用微秒级延时
 *========================================================================*/
#if HUB_I2C_USE_BITBANG

#define SW_SCL_PIN   GPIO_Pin_2
#define SW_SDA_PIN   GPIO_Pin_1

static void sw_i2c_gpio_init(void)
{
    GPIO_InitTypeDef gpio_its = {0};

    RCC_APB2PeriphClockCmd(RCC_APB2Periph_GPIOC, ENABLE);

    gpio_its.GPIO_Pin   = SW_SCL_PIN;
    gpio_its.GPIO_Mode  = GPIO_Mode_Out_OD;
    gpio_its.GPIO_Speed = GPIO_Speed_30MHz;
    GPIO_Init(GPIOC, &gpio_its);

    gpio_its.GPIO_Pin   = SW_SDA_PIN;
    gpio_its.GPIO_Mode  = GPIO_Mode_Out_OD;
    gpio_its.GPIO_Speed = GPIO_Speed_30MHz;
    GPIO_Init(GPIOC, &gpio_its);

    /* 空闲态两条线都释放(高电平) */
    GPIO_SetBits(GPIOC, SW_SCL_PIN | SW_SDA_PIN);
}

static void sw_scl(uint8_t v)
{
    if (v) { GPIO_SetBits(GPIOC, SW_SCL_PIN); } else { GPIO_ResetBits(GPIOC, SW_SCL_PIN); }
}

static void sw_sda(uint8_t v)
{
    if (v) { GPIO_SetBits(GPIOC, SW_SDA_PIN); } else { GPIO_ResetBits(GPIOC, SW_SDA_PIN); }
}

/* SDA 置高并读回真实电平(0=被从机拉低, 即 ACK) */
static uint8_t sw_sda_read(void)
{
    return GPIO_ReadInputDataBit(GPIOC, SW_SDA_PIN) == SET ? 1 : 0;
}

/* 半位周期 ~5us => SCL 约 100kHz, 时序余量充足 */
static void sw_half_delay(void)
{
    ssd1306_delay_us(5);
}

static void sw_i2c_start(void)
{
    sw_sda(1);
    sw_scl(1);
    sw_half_delay();
    sw_sda(0);              /* SCL 高电平时 SDA 下降沿 = START */
    sw_half_delay();
    sw_scl(0);
    sw_half_delay();
}

static void sw_i2c_stop(void)
{
    sw_sda(0);
    sw_scl(0);
    sw_half_delay();
    sw_scl(1);
    sw_half_delay();
    sw_sda(1);              /* SCL 高电平时 SDA 上升沿 = STOP */
    sw_half_delay();
}

/* 发送一个字节(MSB 在前), 返回 1 = 收到 ACK */
static uint8_t sw_i2c_write_byte(uint8_t b)
{
    uint8_t i;
    uint8_t ack;

    for (i = 0; i < 8; i++) {
        sw_sda((b & 0x80) ? 1 : 0);
        b <<= 1;
        sw_half_delay();
        sw_scl(1);
        sw_half_delay();
        sw_scl(0);
        sw_half_delay();
    }

    /* 第 9 个时钟: 释放 SDA, 读从机 ACK */
    sw_sda(1);
    sw_half_delay();
    sw_scl(1);
    sw_half_delay();
    ack = sw_sda_read();    /* 0 = 从机拉低 = ACK */
    sw_scl(0);
    sw_half_delay();

    return (ack == 0) ? 1 : 0;
}

static uint8_t oled_i2c_write(const uint8_t *buf, uint16_t n)
{
    uint16_t i;

    if (n == 0) {
        return 1;
    }

    sw_i2c_start();
    if (!sw_i2c_write_byte((uint8_t)(HUB_I2C_ADDR << 1))) {
        s_i2c_err++;
        sw_i2c_stop();
        return 0;
    }
    for (i = 0; i < n; i++) {
        if (!sw_i2c_write_byte(buf[i])) {
            s_i2c_err++;
            sw_i2c_stop();
            return 0;
        }
    }
    sw_i2c_stop();
    return 1;
}

static void ssd1306_i2c_init(void)
{
    sw_i2c_gpio_init();
}

/* 探测: 发地址看有无 ACK */
uint8_t ssd1306_is_addr_present(uint8_t addr7)
{
    uint8_t ok;

    sw_i2c_start();
    ok = sw_i2c_write_byte((uint8_t)(addr7 << 1));
    sw_i2c_stop();
    return ok;
}

/*==========================================================================
 * I2C 底层模式 B: 硬件 I2C1(事件轮询, 与 EVT I2C_EEPROM 例程同款)
 *========================================================================*/
#else  /* HUB_I2C_USE_BITBANG == 0 */

#define OLED_I2C        I2C1

/*
 * 注意: WCH 的 I2C_Send7bitAddress() 是直接把参数写进数据寄存器(bit0 当读写位),
 * 所以这里必须传"左移 1 位后的 8 位地址" —— 即 (7 位地址 << 1)。
 * (官方 EEPROM 例程传 0xA0 就是这个原因, 其 7 位地址是 0x50)
 * hub_config.h 里的 HUB_I2C_ADDR 仍按习惯写 7 位值 0x3C。
 */
#define OLED_I2C_ADDR8  ((uint8_t)((HUB_I2C_ADDR) << 1))

/* 等待事件/标志的轮询上限, 防止未接屏时死循环 */
#define I2C_POLL_LIMIT    0x7FFF   /* 数据传输阶段 */
#define I2C_PROBE_LIMIT   2000     /* 地址探测阶段: ACK 在微秒级出现,
                                    * 短超时让"无应答地址"秒过 */

/* 事件常量是 32 位(如 I2C_EVENT_MASTER_MODE_SELECT = 0x00030001),
 * 形参必须是 uint32_t —— 用 uint16_t 会被截断, 事件永远比较失败 */
static uint8_t i2c_wait_event(uint32_t ev)
{
    uint32_t t = I2C_POLL_LIMIT;
    while (t--) {
        if (I2C_CheckEvent(OLED_I2C, ev)) {
            return 1;
        }
    }
    return 0;
}

static uint8_t i2c_bus_free(void)
{
    uint32_t t = I2C_POLL_LIMIT;
    while (t--) {
        if (I2C_GetFlagStatus(OLED_I2C, I2C_FLAG_BUSY) == RESET) {
            return 1;
        }
    }
    return 0;
}

/* 发送一帧: START + [ADDR|W] + buf[0..n-1] + STOP, 成功返回 1 */
static uint8_t oled_i2c_write(const uint8_t *buf, uint16_t n)
{
    uint16_t i;

    if (!i2c_bus_free()) {
        s_i2c_err++;
        return 0;
    }

    I2C_GenerateSTART(OLED_I2C, ENABLE);
    if (!i2c_wait_event(I2C_EVENT_MASTER_MODE_SELECT)) {
        goto fail;
    }

    I2C_Send7bitAddress(OLED_I2C, OLED_I2C_ADDR8, I2C_Direction_Transmitter);
    if (!i2c_wait_event(I2C_EVENT_MASTER_TRANSMITTER_MODE_SELECTED)) {
        /* 屏幕不在线上(无 ACK), 直接放弃, 不阻塞主流程 */
        goto fail;
    }

    for (i = 0; i < n; i++) {
        I2C_SendData(OLED_I2C, buf[i]);
        if (!i2c_wait_event(I2C_EVENT_MASTER_BYTE_TRANSMITTED)) {
            goto fail;
        }
    }

    I2C_GenerateSTOP(OLED_I2C, ENABLE);
    return 1;

fail:
    s_i2c_err++;
    I2C_GenerateSTOP(OLED_I2C, ENABLE);
    return 0;
}

static void ssd1306_i2c_init(void)
{
    GPIO_InitTypeDef  gpio_its = {0};
    I2C_InitTypeDef   i2c_its  = {0};

    RCC_APB2PeriphClockCmd(RCC_APB2Periph_GPIOC | RCC_APB2Periph_AFIO, ENABLE);
    RCC_APB1PeriphClockCmd(RCC_APB1Periph_I2C1, ENABLE);

    /* PC2 = I2C1_SCL, PC1 = I2C1_SDA, 复用开漏 */
    gpio_its.GPIO_Pin   = GPIO_Pin_2;
    gpio_its.GPIO_Mode  = GPIO_Mode_AF_OD;
    gpio_its.GPIO_Speed = GPIO_Speed_30MHz;
    GPIO_Init(GPIOC, &gpio_its);

    gpio_its.GPIO_Pin   = GPIO_Pin_1;
    gpio_its.GPIO_Mode  = GPIO_Mode_AF_OD;
    gpio_its.GPIO_Speed = GPIO_Speed_30MHz;
    GPIO_Init(GPIOC, &gpio_its);

    i2c_its.I2C_ClockSpeed          = HUB_I2C_SPEED_HZ;
    i2c_its.I2C_Mode                = I2C_Mode_I2C;
    i2c_its.I2C_DutyCycle           = I2C_DutyCycle_2;
    i2c_its.I2C_OwnAddress1         = 0x00;
    i2c_its.I2C_Ack                 = I2C_Ack_Enable;
    i2c_its.I2C_AcknowledgedAddress = I2C_AcknowledgedAddress_7bit;
    I2C_Init(OLED_I2C, &i2c_its);

    I2C_Cmd(OLED_I2C, ENABLE);
}

/* 只发地址看有无 ACK: 1=有设备, 0=无应答 */
uint8_t ssd1306_is_addr_present(uint8_t addr7)
{
    uint32_t t;

    t = I2C_PROBE_LIMIT;
    while (t--) {
        if (I2C_GetFlagStatus(OLED_I2C, I2C_FLAG_BUSY) == RESET) {
            break;
        }
    }
    if (t == 0) {
        return 0;
    }

    I2C_GenerateSTART(OLED_I2C, ENABLE);

    t = I2C_PROBE_LIMIT;
    while (t--) {
        if (I2C_CheckEvent(OLED_I2C, I2C_EVENT_MASTER_MODE_SELECT)) {
            break;
        }
    }
    if (t == 0) {
        I2C_GenerateSTOP(OLED_I2C, ENABLE);
        return 0;
    }

    I2C_Send7bitAddress(OLED_I2C, (uint8_t)(addr7 << 1), I2C_Direction_Transmitter);

    t = I2C_PROBE_LIMIT;
    while (t--) {
        if (I2C_CheckEvent(OLED_I2C, I2C_EVENT_MASTER_TRANSMITTER_MODE_SELECTED)) {
            I2C_GenerateSTOP(OLED_I2C, ENABLE);
            return 1;               /* 地址被 ACK: 设备在线上 */
        }
    }

    I2C_GenerateSTOP(OLED_I2C, ENABLE);     /* 地址无 ACK: 没接/地址错/上拉或接线问题 */
    return 0;
}

#endif /* HUB_I2C_USE_BITBANG */

/*==========================================================================
 * 帧封装(两种模式共用): 命令帧/数据帧
 *========================================================================*/

/* 命令帧: 控制字节 0x00 + 命令序列 (单帧命令最多 31 条, 超长需自行分段) */
static void oled_send_cmds(const uint8_t *cmds, uint8_t n)
{
    uint8_t buf[32];

    if (n > sizeof(buf) - 1) {
        n = sizeof(buf) - 1;
    }
    buf[0] = 0x00;               /* SSD1306: 后续字节均为命令 */
    memcpy(&buf[1], cmds, n);
    oled_i2c_write(buf, n + 1);
}

/* 数据帧: 控制字节 0x40 + 显存数据, 按 32 字节分帧防止单帧过长 */
static void oled_send_data(const uint8_t *data, uint16_t len)
{
    uint8_t buf[33];
    uint16_t chunk;

    while (len) {
        chunk = (len > 32) ? 32 : len;
        buf[0] = 0x40;           /* SSD1306: 后续字节均为显存数据 */
        memcpy(&buf[1], data, chunk);
        oled_i2c_write(buf, chunk + 1);
        data += chunk;
        len  -= chunk;
    }
}

/*==========================================================================
 * 延时: 与 WCH EVT Debug/debug.c 完全同构的 SysTick 阻塞延时
 *        (青稞 V2A 的 SysTick 计数值 = SystemCoreClock/8/1000 每毫秒)
 * 单独命名, 避免与工程里已链接的 Delay_Ms 等重名冲突。
 *========================================================================*/
static uint32_t s_dly_us = 0;    /* 每微秒 SysTick 计数 */

static void ssd1306_delay_tick_init(void)
{
    s_dly_us = SystemCoreClock / 8000000;
}

void ssd1306_delay_us(uint32_t us)
{
    if (s_dly_us == 0) {
        ssd1306_delay_tick_init();
    }
    SysTick->SR  &= ~(1 << 0);
    SysTick->CMP  = us * s_dly_us;
    SysTick->CNT  = 0;
    SysTick->CTLR |= (1 << 0);
    while ((SysTick->SR & (1 << 0)) != (1 << 0));
    SysTick->CTLR &= ~(1 << 0);
}

void ssd1306_delay_ms(uint32_t ms)
{
    if (s_dly_us == 0) {
        ssd1306_delay_tick_init();
    }
    SysTick->SR  &= ~(1 << 0);
    SysTick->CMP  = ms * s_dly_us * 1000;
    SysTick->CNT  = 0;
    SysTick->CTLR |= (1 << 0);
    while ((SysTick->SR & (1 << 0)) != (1 << 0));
    SysTick->CTLR &= ~(1 << 0);
}

/*==========================================================================
 * SSD1306 控制器操作
 *========================================================================*/

void ssd1306_init(void)
{
    const uint8_t init_cmds[] = {
        0xAE,             /* 显示关闭 */
        0xD5, 0x80,       /* 时钟分频 */
        0xA8, 0x1F,       /* 复用比 1/32 (128x32) */
        0xD3, 0x00,       /* 显示偏移 0 */
        0x40,             /* 起始行 0 */
        0x8D, 0x14,       /* 电荷泵使能 */
        0x20, 0x00,       /* 水平寻址模式 */
        HUB_SSD1306_SEG,  /* 段重映射(0xA1) */
        HUB_SSD1306_COM,  /* COM 扫描方向(0xC8) */
        0xDA, 0x02,       /* COM 引脚配置: 128x32 用 0x02 */
        0x81, 0xFF,       /* 对比度: 最高(调试阶段保证可见, 后续可按需调低) */
        0xD9, 0xF1,       /* 预充电周期 */
        0xDB, 0x40,       /* VCOMH 电平 */
        0xA4,             /* 从 RAM 恢复显示 */
        0xA6,             /* 正常显示(非反色) */
        0xAF              /* 显示开启 */
    };

    ssd1306_delay_tick_init();
    ssd1306_i2c_init();
    ssd1306_delay_ms(100);        /* 上电等待屏幕内部稳定 */

    oled_send_cmds(init_cmds, sizeof(init_cmds));
    ssd1306_clear();
    ssd1306_update();
}

/*==========================================================================
 * 本地显存操作 (布局: fb[page*128 + col], 1 字节 = 该列 8 个垂直像素)
 *========================================================================*/
void ssd1306_clear(void)
{
    memset(s_oled_fb, 0, sizeof(s_oled_fb));
}

void ssd1306_draw_char(uint8_t x, uint8_t y, char ch)
{
    uint8_t c, ptop;

    /* 只支持页对齐(8 的倍数)行坐标绘制, 否则直接忽略 */
    if ((y & 0x07) || y > SSD1306_H - FONT8X16_H) {
        return;
    }
    if (x > SSD1306_W - FONT8X16_W) {
        return;
    }
    if (ch < FONT8X16_FIRST || ch >= FONT8X16_FIRST + FONT8X16_COUNT) {
        ch = ' ';               /* 越界字符按空格处理 */
    }

    ptop = y >> 3;              /* 上半页号 (0 或 2) */

    /* 字库列序两段式: byte[c]=上半页列c, byte[8+c]=下半页列c */
    for (c = 0; c < 8; c++) {
        s_oled_fb[(ptop)     * SSD1306_W + x + c] = font8x16[ch - FONT8X16_FIRST][c];
        s_oled_fb[(ptop + 1) * SSD1306_W + x + c] = font8x16[ch - FONT8X16_FIRST][8 + c];
    }
}

void ssd1306_draw_text(uint8_t x, uint8_t y, const char *s)
{
    while (*s && x + FONT8X16_W <= SSD1306_W) {
        ssd1306_draw_char(x, y, *s);
        s++;
        x += FONT8X16_W;
    }
}

void ssd1306_update(void)
{
    uint8_t cmds[6];

    /* 水平寻址: 列 0..127, 页 0..3, 然后顺序灌 512 字节 */
    cmds[0] = 0x21; cmds[1] = 0;    cmds[2] = SSD1306_W - 1;
    cmds[3] = 0x22; cmds[4] = 0;    cmds[5] = SSD1306_H / 8 - 1;
    oled_send_cmds(cmds, sizeof(cmds));

    oled_send_data(s_oled_fb, SSD1306_FB_SIZE);
}

/*==========================================================================
 * 调试/自检接口
 *========================================================================*/

uint8_t ssd1306_probe(void)
{
    return ssd1306_is_addr_present(HUB_I2C_ADDR);
}

uint16_t ssd1306_get_err_count(void)
{
    return s_i2c_err;
}

void ssd1306_clear_err_count(void)
{
    s_i2c_err = 0;
}

/* 0xA5: 忽略显存全屏点亮; 0xA4: 恢复按显存显示 */
void ssd1306_set_all_on(uint8_t on)
{
    uint8_t cmd = on ? 0xA5 : 0xA4;

    oled_send_cmds(&cmd, 1);
}
