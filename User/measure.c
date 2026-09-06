/********************************** (C) COPYRIGHT *********************************
 * File Name          : measure.c
 * Description        : OUT1/OUT2 电压电流数据源 (占位/演示)
 *
 *   当前实现为"模拟数据"——用三角波让 OUT1 电流在 0.3~2.8A、OUT2 电流在
 *   0.25~1.45A 之间来回摆动, 电压做缓慢漂移, 专门用来验证屏幕的
 *   "电流 >=1A 显示 A、<1A 显示 mA" 自动切换。
 *
 *   ===== 接真实采样时替换这里 =====
 *   例: 用片内 ADC(10bit, VDD=3.3V 参考):
 *       电压: V_mv = adc * 3300 / 1024 * 分压比 ;
 *       电流: 见 ESP-Switch 同款 INA180A1(增益20)+100mR 采样电阻方案
 *             I_mA = (adc * 3300 / 1024) / 20 / 0.1 * 1000 (再考虑 2/3 分压)
 *   例: 用挂在同一 I2C1 总线上的 INA219/INA226(与 OLED 地址不冲突):
 *       在 measure_poll() 里按轮询读芯片寄存器做换算即可。
 **********************************************************************************/
#include "measure.h"

static uint32_t s_tick = 0;      /* 每次 measure_poll 前进 1 (默认 = 100ms) */

/*---------------------------------------------------------------------------
 * 三角波: lo -> lo+amp -> lo (周期 2*half tick)
 *-------------------------------------------------------------------------*/
static uint16_t tri_wave(uint32_t tick, uint32_t half, uint16_t lo, uint16_t amp)
{
    uint32_t phase = tick % (half * 2);
    uint32_t y     = (phase < half) ? phase : (half * 2 - phase);

    return (uint16_t)(lo + (uint32_t)(((uint32_t)y * amp) / half));
}

void measure_init(void)
{
    s_tick = 0;
}

void measure_poll(void)
{
    s_tick++;
}

uint16_t measure_voltage_mv(uint8_t ch)
{
    if (ch == 1) {
        /* OUT1: 5.00V 附近缓慢漂移(每 10 tick 变 1mV) */
        return (uint16_t)(5006 - ((s_tick / 10) % 40));   /* 5006 ~ 4967 mV */
    }
    /* OUT2: 5.01V 附近更缓慢漂移 */
    return (uint16_t)(5012 - ((s_tick / 16) % 24));       /* 5012 ~ 4989 mV */
}

uint16_t measure_current_ma(uint8_t ch)
{
    if (ch == 1) {
        /* OUT1: 300~2800mA 缓慢三角波(半周期 200 tick = 20s) */
        return tri_wave(s_tick, 200, 300, 2500);
    }
    /* OUT2: 250~1450mA 较快三角波(半周期 120 tick = 12s), 频繁跨越 1A */
    return tri_wave(s_tick, 120, 250, 1200);
}
