/********************************** (C) COPYRIGHT *********************************
 * File Name          : hub.h
 * Description        : USB-HUB 界面层: 8x16 文字 + A/mA 单位自动切换
 *
 *   布局随 hub_config.h 的 HUB_OLED_TYPE 自动切换(每行固定 16 字符, 满宽 128px):
 *
 *   0.91 寸 128x32 (2 行):
 *     第 1 行:  OUT1:5.02V 830mA      <- 电流 <1A 显示 mA
 *     第 2 行:  OUT2:12.3V 2.05A      <- 电流 >=1A 显示 A
 *
 *   0.96 寸 128x64 (4 行):
 *     第 1 行:  USB-HUB POWER         <- 标题
 *     第 2 行:  OUT1:5.02V 830mA
 *     第 3 行:  OUT2:5.01V 1.25A
 *     第 4 行:  TOTAL: 2.08A          <- 两路电流合计
 *
 *   数值域右对齐, 单位切换后小数点位置不动。
 **********************************************************************************/
#ifndef __HUB_H
#define __HUB_H

#include <stdint.h>

/*
 * 初始化屏幕(内部含 ssd1306_init, 开机清屏)。
 */
void hub_init(void);

/*
 * 刷新界面。电压电流使用整数毫单位, 便于底层直接对接 ADC/INA 采样换算:
 *   @param v1/v2  输出电压, 单位 mV   (如 5020 表示 5.020V)
 *   @param a1/a2  输出电流, 单位 mA   (如 2050 表示 2.050A)
 * 数值与上次相同则跳过整屏刷新(省 I2C 带宽)。
 */
void hub_refresh(uint16_t v1_mv, uint16_t a1_ma,
                 uint16_t v2_mv, uint16_t a2_ma);

#endif /* __HUB_H */
