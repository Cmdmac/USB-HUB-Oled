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

/* 每行固定 16 字符: "OUT1" + 空格 + 电压(5) + 空格 + 电流(5) = 16 */
#define HUB_LINE_MAX    16

/* 上一次已上屏的数值(相同则跳过整屏刷新, 省 I2C 带宽) */
static uint16_t s_last_mv[2];
static uint16_t s_last_ma[2];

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
    char    line[2][HUB_LINE_MAX + 1];
    uint8_t row[2] = { 0, 16 };          /* 128x32: 两行 16px 高的页对齐行 */
    uint8_t i;

    /* 数值没变化就跳过(防止没意义的整屏刷新) */
    if (v1_mv == s_last_mv[0] && a1_ma == s_last_ma[0] &&
        v2_mv == s_last_mv[1] && a2_ma == s_last_ma[1]) {
        return;
    }

    build_line('1', v1_mv, a1_ma, line[0]);
    build_line('2', v2_mv, a2_ma, line[1]);

    ssd1306_clear();
    for (i = 0; i < 2; i++) {
        ssd1306_draw_text(0, row[i], line[i]);
    }
    ssd1306_update();

    s_last_mv[0] = v1_mv;
    s_last_ma[0] = a1_ma;
    s_last_mv[1] = v2_mv;
    s_last_ma[1] = a2_ma;
}
