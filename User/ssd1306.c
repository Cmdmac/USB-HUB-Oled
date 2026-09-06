/********************************** (C) COPYRIGHT *********************************
 * File Name          : ssd1306.c
 * Description        : SSD1306 128x32 OLED 驱动
 *                      I2C 底层在 i2c_bus.c(与 INA219 共用), 由 hub_config.h
 *                      的 HUB_I2C_USE_BITBANG 选择:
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
#include "i2c_bus.h"
#include "font8x16.h"

#include <string.h>

static uint8_t  s_oled_fb[SSD1306_FB_SIZE];   /* 512B 本地显存(列x页 -> 垂直字节) */

/*==========================================================================
 * I2C 底层收发: 全部委托给 i2c_bus 公共总线层(OLED/INA219 共用)
 *========================================================================*/

/* 写一帧(地址固定为屏幕地址), 保留原函数名, 错误计数由总线层统一维护 */
static uint8_t oled_i2c_write(const uint8_t *buf, uint16_t n)
{
    return i2c_bus_write(HUB_I2C_ADDR, buf, n);
}

static void ssd1306_i2c_init(void)
{
    i2c_bus_init();
}

uint8_t ssd1306_is_addr_present(uint8_t addr7)
{
    return i2c_bus_probe(addr7);
}

/*==========================================================================
 * 延时: 公共接口保留(诊断代码/主循环在用), 实现在 i2c_bus.c
 *========================================================================*/
void ssd1306_delay_us(uint32_t us)
{
    i2c_bus_delay_us(us);
}

void ssd1306_delay_ms(uint32_t ms)
{
    i2c_bus_delay_ms(ms);
}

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
    return i2c_bus_get_err_count();     /* 总线级错误(OLED+INA219 全算) */
}

void ssd1306_clear_err_count(void)
{
    i2c_bus_clear_err_count();
}

/* 0xA5: 忽略显存全屏点亮; 0xA4: 恢复按显存显示 */
void ssd1306_set_all_on(uint8_t on)
{
    uint8_t cmd = on ? 0xA5 : 0xA4;

    oled_send_cmds(&cmd, 1);
}
