/********************************** (C) COPYRIGHT *********************************
 * File Name          : measure.c
 * Description        : OUT1/OUT2 电压电流数据源
 *
 *   HUB_USE_INA219 = 1: 读两片 INA219(0x40/0x41) 寄存器取真实电压电流,
 *                       采样电阻等校准参数在 hub_config.h; 器件掉线显示 0
 *   HUB_USE_INA219 = 0: 演示数据 —— 三角波让 OUT1 电流在 0.3~2.8A、
 *                       OUT2 在 0.25~1.45A 之间摆动, 验证 A/mA 自动切换
 **********************************************************************************/
#include "measure.h"
#include "hub_config.h"

#if HUB_USE_INA219

/*---------------------------------------------------------------------------
 * 真实采样: INA219 (与 SSD1306 共享 I2C 总线, 总线已在 hub_init() 里就绪)
 *-------------------------------------------------------------------------*/
#include "ina219.h"

static uint8_t s_ina_online[2];         /* 每通道在线标志 */

void measure_init(void)
{
    s_ina_online[0] = ina219_begin(HUB_INA219_ADDR_CH1);
    s_ina_online[1] = ina219_begin(HUB_INA219_ADDR_CH2);
}

/* measure_poll 无需推进任何状态, 保留空实现维持接口 */
void measure_poll(void)
{
}

uint16_t measure_voltage_mv(uint8_t ch)
{
    if (ch == 1 && s_ina_online[0]) {
        return ina219_read_bus_mv(HUB_INA219_ADDR_CH1);
    }
    if (ch == 2 && s_ina_online[1]) {
        return ina219_read_bus_mv(HUB_INA219_ADDR_CH2);
    }
    return 0;                           /* 通道不存在/器件掉线: 显示 0.00V */
}

uint16_t measure_current_ma(uint8_t ch)
{
    if (ch == 1 && s_ina_online[0]) {
        return ina219_read_current_ma(HUB_INA219_ADDR_CH1);
    }
    if (ch == 2 && s_ina_online[1]) {
        return ina219_read_current_ma(HUB_INA219_ADDR_CH2);
    }
    return 0;                           /* 通道不存在/器件掉线: 显示 0mA */
}

#else  /* 演示数据 */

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

#endif /* HUB_USE_INA219 */
