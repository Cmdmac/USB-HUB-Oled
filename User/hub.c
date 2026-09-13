/********************************** (C) COPYRIGHT *********************************
 * File Name          : hub.c
 * Description        : USB-HUB 界面层实现
 *
 *   - 两路通道 OUT1/OUT2, 电压电流均用整数毫单位传递(对接 ADC/INA 换算)
 *   - 电流单位自动切换: >=1A 显示 A(2位小数), <1A 显示整数 mA
 *   - 数值右对齐到固定列, 单位切换时数值不左右跳动
 *   - 无浮点 / 无 sprintf, 纯整数拼串, 适配 16KB Flash / 2KB RAM 的小芯片
 **********************************************************************************/
#include "hub.h"
#include "hub_config.h"
#include "ssd1306.h"

/* 每行固定 16 字符: "OUT1" + ':' + 电压(5) + 空格 + 电流(5) = 16 */
#define HUB_LINE_MAX    16

/* 界面行数(8x16 字模): 128x32 放 2 行; 128x64 放 4 行 */
#if (SSD1306_H >= 64)
  #define HUB_UI_LINES  4
#else
  #define HUB_UI_LINES  2
#endif

/* 上一次已上屏的数值(相同则跳过整屏刷新, 省 I2C 带宽) */
static uint16_t s_last_mv[2];
static uint16_t s_last_ma[2];

/* 连续跳过的刷新次数: 用来做"数值很久没变也强制重发一帧"的自愈。
 * 理由: 万一从机收错了字节但 ACK 正常(纯电气干扰, 总线错误计数查不出来),
 *       不强制重发的话, 这帧坏屏会一直挂在屏上(见 HUB_FORCE_REFRESH_EVERY)。 */
static uint16_t s_skip = 0;

/*---------------------------------------------------------------------------
 * 十进制整数写入 dst, 返回字符个数
 *-------------------------------------------------------------------------*/
static uint8_t put_uint(char *dst, uint16_t v)
{
    char    t[6];
    uint8_t n = 0, i;

    do {
        t[n++] = '0' + (uint8_t)(v % 10);
        v /= 10;
    } while (v);

    for (i = n; i > 0; i--) {
        *dst++ = t[i - 1];
    }
    return n;
}

/*---------------------------------------------------------------------------
 * 电压格式化: 固定输出 5 字符(含单位 V), 例如
 *   4990 -> "4.99V"   5020 -> "5.02V"   12030 -> "12.0V"
 * 整数部分>=10 时只保留 1 位小数, 保证不超过 5 字符
 *-------------------------------------------------------------------------*/
static void fmt_volt(uint16_t mv, char out[6])
{
    uint16_t whole = mv / 1000;
    uint8_t  i = put_uint(out, whole);

    if (whole >= 10) {
        out[i++] = '.';
        out[i++] = '0' + (uint8_t)((mv % 1000) / 100);
    } else {
        uint16_t c = (mv % 1000) / 10;       /* 0..99, 单位: 百分之一伏 */
        out[i++] = '.';
        out[i++] = '0' + (uint8_t)(c / 10);
        out[i++] = '0' + (uint8_t)(c % 10);
    }
    out[i++] = 'V';
    out[i] = '\0';
}

/*---------------------------------------------------------------------------
 * 电流格式化: 固定输出 5 字符(含单位, 右对齐)
 *   >=1A(阈值见 hub_config.h): 2050 -> "2.05A", 12050 -> "12.0A"
 *   <1A                  :    830 -> "830mA",  80 -> " 80mA"
 *-------------------------------------------------------------------------*/
static void fmt_cur(uint16_t ma, char out[6])
{
    char    num[5];
    uint8_t n, i;

    if (ma >= HUB_CURRENT_A_TH_MA) {
        uint16_t whole = ma / 1000;

        n = put_uint(num, whole);
        if (whole >= 10) {
            num[n++] = '.';
            num[n++] = '0' + (uint8_t)((ma % 1000) / 100);
        } else {
            uint16_t c = (ma % 1000) / 10;   /* 0..99, 单位: 百分之一安 */
            num[n++] = '.';
            num[n++] = '0' + (uint8_t)(c / 10);
            num[n++] = '0' + (uint8_t)(c % 10);
        }
        /* n == 4: 数字部分, 后接 'A' */
        for (i = 0; i < n; i++) {
            out[i] = num[i];
        }
        out[n] = 'A';
        out[n + 1] = '\0';
    } else {
        uint8_t pad;

        n = put_uint(num, ma);               /* 1..3 位 */
        pad = 3 - n;                         /* 整数 mA 右对齐到 3 位宽 */
        for (i = 0; i < pad; i++) {
            out[i] = ' ';
        }
        for (i = 0; i < n; i++) {
            out[pad + i] = num[i];
        }
        out[pad + n]     = 'm';
        out[pad + n + 1] = 'A';
        out[pad + n + 2] = '\0';
    }
}

/*---------------------------------------------------------------------------
 * 组装一行: "OUT1:5.02V 830mA" (label+':'+v+sp+a = 4+1+5+1+5=16 字符)
 *-------------------------------------------------------------------------*/
static void build_line(char ch, uint16_t mv, uint16_t ma, char out[HUB_LINE_MAX + 1])
{
    char    v[6], a[6];
    uint8_t k = 0;

    out[k++] = 'O';
    out[k++] = 'U';
    out[k++] = 'T';
    out[k++] = ch;
    out[k++] = ':';

    fmt_volt(mv, v);
    fmt_cur(ma, a);

    /* 电压紧跟冒号, 电流前留一个空格 */
    {
        const char *p = v;
        while (*p && k < HUB_LINE_MAX) {
            out[k++] = *p++;
        }
    }
    if (k < HUB_LINE_MAX) {
        out[k++] = ' ';
    }
    {
        const char *p = a;
        while (*p && k < HUB_LINE_MAX) {
            out[k++] = *p++;
        }
    }
    out[k] = '\0';
}

#if (HUB_UI_LINES >= 4)
/*---------------------------------------------------------------------------
 * 仅标签一行(128x64 标题行用)
 *-------------------------------------------------------------------------*/
static void build_label(const char *label, char out[HUB_LINE_MAX + 1])
{
    uint8_t k = 0;

    while (*label && k < HUB_LINE_MAX) {
        out[k++] = *label++;
    }
    out[k] = '\0';
}

/*---------------------------------------------------------------------------
 * 标签 + 数值一行(128x64 合计行用): "TOTAL:" + ' ' + "2.08A"
 *-------------------------------------------------------------------------*/
static void build_label_value(const char *label, const char *value,
                              char out[HUB_LINE_MAX + 1])
{
    uint8_t k = 0;

    while (*label && k < HUB_LINE_MAX) {
        out[k++] = *label++;
    }
    if (k < HUB_LINE_MAX) {
        out[k++] = ' ';
    }
    while (*value && k < HUB_LINE_MAX) {
        out[k++] = *value++;
    }
    out[k] = '\0';
}
#endif /* HUB_UI_LINES >= 4 */

/*---------------------------------------------------------------------------
 * 对外接口
 *-------------------------------------------------------------------------*/
void hub_init(void)
{
    ssd1306_init();
}

void hub_refresh(uint16_t v1_mv, uint16_t a1_ma,
                 uint16_t v2_mv, uint16_t a2_ma)
{
    char    line[HUB_UI_LINES][HUB_LINE_MAX + 1];
    uint8_t i, n;

    /* 数值没变化就跳过(防止没意义的整屏刷新)。
     * 但连续跳过 HUB_FORCE_REFRESH_EVERY 次后, 强制重发一帧:
     * 这样"从机收错但 ACK 正常"造成的偶发坏屏最多存活约 2 秒就被覆盖。 */
    if (v1_mv == s_last_mv[0] && a1_ma == s_last_ma[0] &&
        v2_mv == s_last_mv[1] && a2_ma == s_last_ma[1]) {
#if (HUB_FORCE_REFRESH_EVERY > 0)
        if (++s_skip < HUB_FORCE_REFRESH_EVERY) {
            return;
        }
        s_skip = 0;                  /* 到点: 落下去重画同一帧 */
#else
        return;
#endif
    } else {
        s_skip = 0;
    }

#if (HUB_UI_LINES >= 4)
    /* 0.96 寸 128x64: 4 行 —— 标题 / OUT1 / OUT2 / 两路合计电流 */
    build_label("USB-HUB POWER", line[0]);
    build_line('1', v1_mv, a1_ma, line[1]);
    build_line('2', v2_mv, a2_ma, line[2]);
    {
        char total[6];
        fmt_cur((uint16_t)(a1_ma + a2_ma), total);
        build_label_value("TOTAL:", total, line[3]);
    }
    n = 4;
#else
    /* 0.91 寸 128x32: 2 行 —— OUT1 / OUT2(布局与旧版完全一致) */
    build_line('1', v1_mv, a1_ma, line[0]);
    build_line('2', v2_mv, a2_ma, line[1]);
    n = 2;
#endif

    ssd1306_clear();
    for (i = 0; i < n; i++) {
        ssd1306_draw_text(0, (uint8_t)(i * 16), line[i]);   /* 行距 16px, 页对齐 */
    }

    /* 整帧上屏失败(重试用尽)时不要提交 s_last_*:
     * 下一轮主循环会当作"数值又变了"而重画同一帧 —— 坏帧自动自愈。
     * 提交了的话, 屏上会一直停着"半屏错位"的坏画面(数值不变就跳过刷新)。 */
    if (!ssd1306_update()) {
        return;
    }

    s_last_mv[0] = v1_mv;
    s_last_ma[0] = a1_ma;
    s_last_mv[1] = v2_mv;
    s_last_ma[1] = a2_ma;
}
