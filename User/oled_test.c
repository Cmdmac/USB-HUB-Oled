/********************************** (C) COPYRIGHT *********************************
 * File Name          : oled_test.c
 * Description        : 屏幕点亮测试程序实现
 *
 *   排查思路(黑屏分两类, 测试程序要能区分开):
 *     A. 总线/硬件问题   -> 地址扫描没有 ACK / SCL-SDA 空闲电平不对
 *     B. 初始化参数不对  -> 地址有 ACK, 但用错型号的参数(典型是电荷泵 8Dh
 *                           没打开)导致面板全黑, I2C 传输却"没有报错"
 *   所以本程序先扫总线给结论, 再逐组换参数点亮, 让屏幕自己说话。
 *
 *   每组参数点一次屏: 画"信息帧"(屏上标出当前编号 + 传输错误数)。
 *   屏上第 4 行 "E:xx F:xx":
 *     E = 本轮累计 I2C 传输错误数(涨 => 电气/时序问题)
 *     F = 整帧上屏失败(重试用尽)次数, 也就是出现过"半屏错乱"坏帧的次数
 *
 *   可选白屏验证步骤(默认关, 见下方 OLED_TEST_WHITE_STEPS):
 *     (a) 0xA5 全屏点亮  -> 只走命令通路, 不看显存
 *     (b) 显存全 0xFF    -> 验证寻址设置 + 数据通路
 *   这两步只在"屏完全不亮"时才有判别价值(区分命令通路 vs 数据通路故障),
 *   屏已点亮后就没必要了 —— 开着会整屏闪白。
 *
 *   可选行数过滤(默认开, 见下方 OLED_TEST_ONLY_MATCHING_H):
 *     只跑与编译期分辨率一致的候选, 避免 32/64 行混跑把面板扫成"半屏"。
 *
 *   覆盖维度: 型号(SSD1312/SSD1306) x 行数(64/32) x IREF(内部 0x50/外部 0x40/不发)
 *   —— SSD1312 独有的 ADh(IREF 选择)默认是"外部 IREF", 模组上没装那只
 *      电阻时, 面板会一个点都不亮, 而 I2C 侧 err=0 完全正常。
 **********************************************************************************/
#include "oled_test.h"
#include "hub_config.h"
#include "i2c_bus.h"
#include "ssd1306.h"

#include "debug.h"

/*==========================================================================
 * 白屏验证步骤开关
 *   1 = 每组参数先做 "0xA5 全屏点亮"(1.2s) + "显存全 0xFF 上屏"(0.4s)
 *       两个整屏白步骤 —— 用来区分"命令通路"和"数据通路"故障,
 *       即"黑屏到底是命令没到, 还是命令到了但寻址/显存不对"。
 *   0 = 跳过, 只画信息帧(屏幕不会闪白)。
 * 现在屏已点亮, 默认 0; 以后换模组/换面板排查黑屏时再置 1。
 *========================================================================*/
#define OLED_TEST_WHITE_STEPS   0

/*==========================================================================
 * 只测与编译期分辨率一致的候选
 *   1 = 跳过 h != SSD1306_H 的候选(默认), 只跑和当前面板同行的参数。
 *       理由: 32 行候选会把复用比 A8h 改成 1/32 并只灌 4 页, 在 64 行面板上
 *       只有上半屏被扫描、下半屏留着上一帧 -> 看上去就是"半屏错乱", 会干扰
 *       对故障的判断。屏已点亮、型号已确定后, 没必要再混着跑。
 *   0 = 全测(64/32 都试), 仅在"手里这块到底是 64 行还是 32 行"时用。
 *========================================================================*/
#define OLED_TEST_ONLY_MATCHING_H   1

/* 整帧上屏失败(重试用尽)的累计次数, 屏上会显示成 F:xx */
static uint16_t s_flush_fail = 0;

/*==========================================================================
 * 候选初始化参数
 *   分辨率也做成运行期(RAM 只够一屏 1024B, 但页数按 h 现算),
 *   这样一个固件能同时试 64 行(0.96")和 32 行(0.91")两种面板;
 *   iref 单独一列, 因为 SSD1312 的 ADh 漏发就是"全黑但 I2C 正常"。
 *   名称请控制在 8 字符内(屏上一行 16 字符, 留位置给别的信息)。
 *========================================================================*/
typedef struct {
    const char *name;
    uint8_t h;          /* 面板行数: 32 或 64 */
    uint8_t seg;        /* A0h/A1h 段重映射(左右镜像) */
    uint8_t com;        /* C0h/C8h COM 扫描方向(上下颠倒) */
    uint8_t comcfg;     /* DAh SEG/COM 引脚配置 */
    uint8_t cp;         /* 8Dh 电荷泵: 1306=14h, 1312=12h/52h/72h/92h */
    uint8_t prechg;     /* D9h 预充电周期 */
    uint8_t vcomh;      /* DBh VCOMH 电平 */
    uint8_t contrast;   /* 81h 对比度 */
    uint8_t iref;       /* ADh 数据字节: 0=不发, 50h=内部 IREF, 40h=外部 IREF */
} oled_cfg_t;

static const oled_cfg_t s_cfgs[] = {
    /* name        h   seg   com   comcfg cp    prechg vcomh contrast iref */
    { "1312 int", 64, 0xA1, 0xC0, 0x10, 0x72, 0x22, 0x30, 0x7F, 0x50 }, /* 首选 */
    { "1312 ext", 64, 0xA1, 0xC0, 0x10, 0x72, 0x22, 0x30, 0x7F, 0x40 },
    { "1312 10V", 64, 0xA1, 0xC0, 0x10, 0x92, 0x22, 0x30, 0x7F, 0x50 },
    { "1306 64",  64, 0xA1, 0xC0, 0x12, 0x14, 0xF1, 0x40, 0xCF, 0x00 },
    { "1306 32",  32, 0xA1, 0xC0, 0x02, 0x14, 0xF1, 0x40, 0xFF, 0x00 },
    { "1312 32",  32, 0xA1, 0xC0, 0x10, 0x72, 0x22, 0x30, 0x7F, 0x50 },
};
#define CFG_N   ((uint8_t)(sizeof(s_cfgs) / sizeof(s_cfgs[0])))

/*---------------------------------------------------------------------------
 * 按候选参数发一遍初始化序列(与 ssd1306_init 同构, 只是参数来自运行期)
 *-------------------------------------------------------------------------*/
static void cfg_send_init(const oled_cfg_t *c)
{
    uint8_t cmds[32];
    uint8_t n = 0;

    cmds[n++] = 0xAE;                            /* 显示关闭 */
    if (c->iref != 0) {                          /* SSD1312 必发: IREF 选择 */
        cmds[n++] = 0xAD;
        cmds[n++] = c->iref;
    }
    cmds[n++] = 0xD5; cmds[n++] = 0x80;          /* 时钟分频 / 振荡频率 */
    cmds[n++] = 0xA8; cmds[n++] = (uint8_t)(c->h - 1);  /* 复用比: 32->1F, 64->3F */
    cmds[n++] = 0xD3; cmds[n++] = 0x00;          /* 显示偏移 0 */
    cmds[n++] = 0x40;                            /* 起始行 0 */
    cmds[n++] = 0x8D; cmds[n++] = c->cp;         /* 电荷泵(最容易搞黑屏的一条) */
    cmds[n++] = 0x20; cmds[n++] = 0x00;          /* 水平寻址模式 */
    cmds[n++] = c->seg;                          /* 段重映射 */
    cmds[n++] = c->com;                          /* COM 扫描方向 */
    cmds[n++] = 0xDA; cmds[n++] = c->comcfg;     /* SEG/COM 引脚配置 */
    cmds[n++] = 0x81; cmds[n++] = c->contrast;   /* 对比度 */
    cmds[n++] = 0xD9; cmds[n++] = c->prechg;     /* 预充电周期 */
    cmds[n++] = 0xDB; cmds[n++] = c->vcomh;      /* VCOMH 电平 */
    cmds[n++] = 0xA4;                            /* 从显存恢复显示 */
    cmds[n++] = 0xA6;                            /* 正常显示(非反色) */
    cmds[n++] = 0xAF;                            /* 显示开启 */

    ssd1306_send_cmds(cmds, n);
}

/*---------------------------------------------------------------------------
 * 小工具: 无符号数转十进制字符串(避免拉进 sprintf)
 *-------------------------------------------------------------------------*/
static void u16_to_str(uint16_t v, char *out)
{
    char    tmp[6];
    uint8_t n = 0, i;

    if (v == 0) {
        out[0] = '0';
        out[1] = '\0';
        return;
    }
    while (v > 0 && n < 5) {
        tmp[n++] = (char)('0' + (v % 10));
        v /= 10;
    }
    for (i = 0; i < n; i++) {
        out[i] = tmp[n - 1 - i];
    }
    out[n] = '\0';
}

static char hex1(uint8_t v)
{
    return (v < 10) ? (char)('0' + v) : (char)('A' + v - 10);
}

/*---------------------------------------------------------------------------
 * 信息帧: 屏上打出"当前地址 + 第几组参数 + 参数名 + 传输错误数"
 *   h=64 -> 4 行(y = 0/16/32/48); h=32 -> 只画前 2 行
 *-------------------------------------------------------------------------*/
static void show_frame(uint8_t addr, uint8_t idx, uint8_t h)
{
    char    line[20];
    char    num[6];
    uint8_t k = 0, i;

    /* 第 1 行 */
    ssd1306_fill(0x00);
    ssd1306_draw_text(0, 0, "OLED TEST");

    /* 第 2 行: "A:3C CFG 1/6" */
    line[k++] = 'A';
    line[k++] = ':';
    line[k++] = hex1((uint8_t)(addr >> 4));
    line[k++] = hex1((uint8_t)(addr & 0x0F));
    line[k++] = ' ';
    line[k++] = 'C';
    line[k++] = 'F';
    line[k++] = 'G';
    line[k++] = ' ';
    line[k++] = (char)('1' + idx);
    line[k++] = '/';
    line[k++] = (char)('0' + CFG_N);
    line[k]   = '\0';
    ssd1306_draw_text(0, 16, line);

    if (h < 48) {
        return;                     /* 32 行面板: 只有 2 行可用 */
    }

    /* 第 3 行: 参数名 */
    ssd1306_draw_text(0, 32, s_cfgs[idx].name);

    /* 第 4 行: "E:总线错误数 F:整帧上屏失败次数"
     *   E 在涨  => I2C 真的传输出错了(电气/时序: 上拉、走线、电源纹波)
     *   F 在涨  => 出现过"半屏错乱"式坏帧, 但已被重试机制整帧重发修正
     *   两个都不涨却仍看到错乱 => 从机收错但 ACK 正常, 纯电气干扰 */
    line[0] = 'E';
    line[1] = ':';
    k = 2;
    u16_to_str(ssd1306_get_err_count(), num);
    for (i = 0; num[i] != '\0' && k < 17; i++) {
        line[k++] = num[i];
    }
    line[k++] = ' ';
    line[k++] = 'F';
    line[k++] = ':';
    u16_to_str(s_flush_fail, num);
    for (i = 0; num[i] != '\0' && k < 19; i++) {
        line[k++] = num[i];
    }
    line[k] = '\0';
    ssd1306_draw_text(0, 48, line);
}

/*==========================================================================
 * 测试主流程(不返回)
 *========================================================================*/
void oled_test_run(void)
{
    uint8_t addr_list[2];
    uint8_t addr_n = 0;
    uint8_t addr;
    uint8_t lines;
    uint8_t n_ack;
    uint8_t i, c;
    uint8_t ok;

    i2c_bus_init();
    ssd1306_delay_ms(200);

    printf("\r\n\r\n===== OLED TEST =====\r\n");
    printf("H=%d  addr_cfg=0x%02X  i2c=%s\r\n",
           (int)SSD1306_H, (unsigned)HUB_I2C_ADDR,
           HUB_I2C_USE_BITBANG ? "bitbang" : "hw");

    /* 参数表一览: 屏亮时按编号回来对照 */
    for (i = 0; i < CFG_N; i++) {
        printf("cfg %u = %s  h=%u iref=0x%02X cp=0x%02X comcfg=0x%02X seg=0x%02X\r\n",
               (unsigned)(i + 1), s_cfgs[i].name, (unsigned)s_cfgs[i].h,
               (unsigned)s_cfgs[i].iref, (unsigned)s_cfgs[i].cp,
               (unsigned)s_cfgs[i].comcfg, (unsigned)s_cfgs[i].seg);
    }

    /* --- 1) 空闲线电平: 正常两根都该被上拉拉高 --- */
    lines = i2c_bus_read_lines();
    printf("idle: SCL=%d SDA=%d (both should be 1)\r\n",
           (lines & 0x01) ? 1 : 0, (lines & 0x02) ? 1 : 0);

    if ((lines & 0x03) != 0x03) {
        i2c_bus_recover();
        lines = i2c_bus_read_lines();
        printf("after recover: SCL=%d SDA=%d\r\n",
               (lines & 0x01) ? 1 : 0, (lines & 0x02) ? 1 : 0);
    }
    if ((lines & 0x01) == 0) {
        printf("!! SCL stays low -> no pull-up / no 3.3V / wiring short\r\n");
    }
    if ((lines & 0x02) == 0) {
        printf("!! SDA stays low -> slave holding bus / wiring short\r\n");
    }

    /* --- 2) 全总线扫描: 屏幕上有没有应答, 这一步就给答案 ---
     * !!! err=0 并不能证明"真有从机": bit-bang 下读 ACK 就是读 SDA 电平,
     *     如果模块没供电/上拉不在, SDA 悬空读到 0, 会被当成 ACK,
     *     于是每个地址都"应答"、每次写都"成功(err=0)" —— 假 ACK。
     *     所以这里数一下应答个数: 正常只有 0x3C(+INA219 0x40/0x41)。 */
    printf("scan:");
    n_ack = 0;
    for (addr = 0x08; addr <= 0x77; addr++) {
        if (i2c_bus_probe(addr)) {
            if (n_ack < 8) {
                printf(" 0x%02X", (unsigned)addr);
            }
            n_ack++;
        }
    }
    printf("   (total %u)\r\n", (unsigned)n_ack);

    if (n_ack > 4) {
        printf("!! %u addresses ACK -> IMPOSSIBLE: this is a FALSE ACK.\r\n",
               (unsigned)n_ack);
        printf("   -> bus has no pull-up / module not powered / SDA-SCL shorted\r\n");
        printf("   -> check idle levels above and the 4 wires (VCC/GND/SCL/SDA)\r\n");
    } else if (n_ack == 0) {
        printf("!! no address ACK -> bus dead or nothing connected\r\n");
    }

    /* --- 3) 待测地址: 0x3C/0x3D 谁应答测谁; 都不应答也各试一次 ---
     *   假 ACK 时所有地址都"应答", 只试 0x3C 一个, 免得白等一整轮 */
    if (n_ack > 4) {
        addr_list[addr_n++] = HUB_I2C_ADDR;
    } else {
        if (i2c_bus_probe(0x3C)) {
            addr_list[addr_n++] = 0x3C;
        }
        if (i2c_bus_probe(0x3D)) {
            addr_list[addr_n++] = 0x3D;
        }
        if (addr_n == 0) {
            printf("!! no ACK at 0x3C/0x3D -> check wiring / pull-up / SA0\r\n");
            printf("   (still trying 0x3C - screen stays blank if nothing answers)\r\n");
            addr_list[addr_n++] = HUB_I2C_ADDR;
        }
    }

    /* --- 4) 死循环遍历: 屏幕亮了记下 "A:xx CFG n/6" 的编号 --- */
    for (;;) {
        for (i = 0; i < addr_n; i++) {
            ssd1306_set_addr(addr_list[i]);

            for (c = 0; c < CFG_N; c++) {
                uint8_t pages;

#if OLED_TEST_ONLY_MATCHING_H
                /* 行数与编译期分辨率不一致的候选直接跳过:
                 * 32 行候选会把复用比改成 1/32 且只灌 4 页, 在 64 行面板上
                 * 就是"半屏"效果, 会干扰对故障的判断(见宏说明)。 */
                if (s_cfgs[c].h != (uint8_t)SSD1306_H) {
                    continue;
                }
#endif
                pages = (uint8_t)(s_cfgs[c].h / 8);

                printf("-- addr 0x%02X  cfg %u/%u  %s  (h=%u iref=0x%02X cp=0x%02X)\r\n",
                       (unsigned)addr_list[i], (unsigned)(c + 1), (unsigned)CFG_N,
                       s_cfgs[c].name, (unsigned)s_cfgs[c].h,
                       (unsigned)s_cfgs[c].iref, (unsigned)s_cfgs[c].cp);

                ssd1306_clear_err_count();
                cfg_send_init(&s_cfgs[c]);
                ssd1306_delay_ms(80);

#if OLED_TEST_WHITE_STEPS
                /* (a) 命令通路: 全屏点亮(0xA5, 忽略显存), 能看到 => 命令通路+面板都通。
                 *     停留 1.2s, 方便肉眼确认是哪一组亮的 */
                ssd1306_set_all_on(1);
                ssd1306_delay_ms(1200);
                ssd1306_set_all_on(0);
                ssd1306_delay_ms(200);

                /* (b) 数据通路: 显存全 0xFF 再上屏(按本次的行数推 4/8 页) */
                ssd1306_fill(0xFF);
                ssd1306_flush_pages(pages);
                ssd1306_delay_ms(400);
#endif /* OLED_TEST_WHITE_STEPS */

                /* 信息帧: 屏上标出当前编号, 方便对应是哪一组参数
                 * (show_frame 内部会先 fill(0x00) 清成黑底再画字, 不会白屏) */
                show_frame(addr_list[i], c, s_cfgs[c].h);

                /* 整帧上屏(内部已含"失败重设窗口 + 整帧重发"):
                 * flush=FAIL 说明重试用尽都没送出去, 屏上留下的就是坏帧。
                 * 屏上第 4 行的 "E:xx F:xx" 与本行日志是一回事。 */
                ok = ssd1306_flush_pages(pages);
                if (!ok) {
                    s_flush_fail++;
                }
                printf("   err=%u flush=%s\r\n",
                       (unsigned)ssd1306_get_err_count(), ok ? "ok" : "FAIL");
                ssd1306_delay_ms(1500);      /* 信息帧停留久一点, 方便逐组核对 */
            }
        }
    }
}
