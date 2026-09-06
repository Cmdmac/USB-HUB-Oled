/********************************** (C) COPYRIGHT *********************************
 * File Name          : measure.h
 * Description        : OUT1/OUT2 电压电流数据源接口(占位/演示实现)
 *
 *   !!! 接入真实硬件时, 只需修改 measure.c 里的 4 个取值函数:
 *       measure_voltage_mv(ch) / measure_current_ma(ch)
 *       把它们替换成你的 ADC 采样(分压+电流采样电阻)或 INA219/226 读取结果,
 *       界面层(hub)与 main 完全不用动。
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
