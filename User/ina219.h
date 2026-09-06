/********************************** (C) COPYRIGHT *********************************
 * File Name          : ina219.h
 * Description        : INA219 电压/电流计驱动头文件(与 SSD1306 共享 I2C 总线)
 *
 *   本项目两片 INA219, 7 位地址:
 *     OUT1 -> 1000000 = 0x40  (A1=GND, A0=GND)
 *     OUT2 -> 1000001 = 0x41  (A1=GND, A0=VCC)
 *   量程/校准由 hub_config.h 配置, 换采样电阻只需改 HUB_INA219_SHUNT_MOHM。
 **********************************************************************************/
#ifndef __INA219_H
#define __INA219_H

#include <stdint.h>

/*
 * 初始化一片 INA219(写配置 + 校准寄存器, 进入连续转换模式)。
 * 前置条件: i2c_bus_init() 已被调用(hub_init() -> ssd1306_init() 里已完成)。
 * @param addr7  7 位地址(0x40 / 0x41)
 * @return 1 = 初始化成功(设备 ACK), 0 = 设备不在线/初始化失败
 */
uint8_t ina219_begin(uint8_t addr7);

/*
 * 读母线电压(VBUS 引脚上的电压, 即 OUT 轨电压)。
 * @return 电压 mV; 读取失败返回 0
 */
uint16_t ina219_read_bus_mv(uint8_t addr7);

/*
 * 读电流(经采样电阻, 校准寄存器换算, 有符号: 允许反接显示 0)。
 * @return 电流 mA(0~满量程); 读取失败返回 0
 */
uint16_t ina219_read_current_ma(uint8_t addr7);

/*
 * 读功率(寄存器直读, 换算单位见 hub_config.h 的校准宏)。
 * @return 功率 mW; 读取失败返回 0
 */
uint32_t ina219_read_power_mw(uint8_t addr7);

#endif /* __INA219_H */
