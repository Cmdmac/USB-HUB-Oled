/********************************** (C) COPYRIGHT *********************************
 * File Name          : measure.h
 * Description        : OUT1/OUT2 电压电流数据源接口
 *
 *   数据源由 hub_config.h 的 HUB_USE_INA219 选择:
 *     =1 读两片 INA219(0x40/0x41), 真实电压电流
 *     =0 演示用模拟数据(三角波)
 *   界面层(hub)与 main 完全不感知数据来源。
 **********************************************************************************/
#ifndef __MEASURE_H
#define __MEASURE_H

#include <stdint.h>

/* 每次主循环 tick 调用一次(默认 100ms), 用于驱动演示波形 */
void measure_init(void);
void measure_poll(void);

/* 通道电压(单位 mV): ch = 1 -> OUT1, 2 -> OUT2 */
uint16_t measure_voltage_mv(uint8_t ch);

/* 通道电流(单位 mA): ch = 1 -> OUT1, 2 -> OUT2 */
uint16_t measure_current_ma(uint8_t ch);

#endif /* __MEASURE_H */
