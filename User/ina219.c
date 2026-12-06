/********************************** (C) COPYRIGHT *********************************
 * File Name          : ina219.c
 * Description        : INA219 电压/电流计驱动(共享 i2c_bus 总线层)
 *
 *   校准逻辑(TI 手册 8.5.1/8.5.2):
 *     cal      = trunc(0.04096 / (CURRENT_LSB[A] * R_SHUNT[ohm]))
 *     电流寄存器值 * CURRENT_LSB = 实际电流
 *     功率寄存器值 * 20 * CURRENT_LSB = 实际功率
 *   本工程: R_SHUNT=0.05R(R3 实物 50mΩ), CURRENT_LSB=0.1mA/LSB
 *     -> cal = 0.04096 / (0.0001 * 0.05) = 8192 = 0x2000
 *     -> 量程 +-3.2768A(3.27A*0.05R=164mV, 仍在 PGA /8 的 +-320mV 窗内)
 *   换采样电阻时: 只改 HUB_INA219_SHUNT_MOHM, 并保证
 *     满量程电流 * R_SHUNT <= 320mV(PGA /8), 否则把 INA219_PGA_GAIN 调小。
 *
 *   !!! 这个宏填错 => 电流**按比例**错, 而且不报任何错:
 *       实测 50mΩ 却写成 100, CAL 只算一半 -> 读数正好是实际电流的一半,
 *       临床表现就是"比别的检测器小一倍"。排查顺序: 先看 R3 实物丝印
 *       (R050 = 50mΩ, R100 = 100mΩ)或量阻值, 再回来对代码。
 *       判软/硬件的关键手段: 用万用表 **DC mV 档量 R3 两端(VIN 与 VBUS_OUT3,
 *       即 IN+ / IN-)**, 与 SHUNT 寄存器(0x01, 10µV/LSB)原始值 × 10µV 对照:
 *         两者一致 => 芯片看到的就是真实压降, "电流读数错"只能是 CAL/换算(软件);
 *         两者不一致 => 采样点/并联分流/走线旁路(硬件)。
 *       注意: 0.05Ω 用欧姆档量不准(表笔线阻就有 0.2Ω), 只能看丝印或量 mV。
 *       另: 单纯"再读一次 SHUNT 寄存器"不算交叉验证 —— 它与 Current 寄存器
 *       的关系由 CAL 唯一确定(Current = Shunt × CAL / 4096), 不产生新信息。
 **********************************************************************************/
#include "ina219.h"
#include "hub_config.h"
#include "i2c_bus.h"

/*==========================================================================
 * 寄存器地址(TI INA219 手册 Table 1)
 *========================================================================*/
#define INA219_REG_CONFIG    0x00
#define INA219_REG_SHUNTV    0x01
#define INA219_REG_BUSV      0x02
#define INA219_REG_POWER     0x03
#define INA219_REG_CURRENT   0x04
#define INA219_REG_CAL       0x05

/*==========================================================================
 * 校准常量(由 hub_config.h 的采样电阻推出)
 *========================================================================*/
/* CURRENT_LSB = 0.1mA/LSB (单位: A) */
#define INA219_CURRENT_LSB_UA    100u

/* cal = 0.04096 / (current_lsb * r_shunt) = 8192 @0.05R/0.1mA */
#define INA219_CAL_VALUE                                                            \
    ((uint16_t)((0.04096f /                                                         \
                 ((float)INA219_CURRENT_LSB_UA * 1e-6f *                            \
                  ((float)HUB_INA219_SHUNT_MOHM / 1000.0f))) + 0.5f))

/* 配置字: 16V 量程 + PGA/8 + 12bit 转换 + 连续测总线&分流
 *   BRNG=0(bit13=0 -> 16V FSR) | PG=11(bit12-11, +-320mV) |
 *   BADC=1111(bit10-7, 12bit x128 平均) | SADC=1110(bit6-3, 12bit x64 平均) |
 *   MODE=111(连续 bus+shunt)
 *
 * 注意: BRNG 是 bit13(TI SBOS448 8.6.2.1): 0 = 16V FSR, 1 = 32V FSR,
 *   而 Bus Voltage 寄存器的 LSB 随之翻倍(16V -> 4mV, 32V -> 8mV)。
 *   本工程 INA219_BUS_MV_LSB 按 4mV 写, 所以 BRNG 必须为 0。
 *   原值 0x3FF7 的 bit13=1(实际是 32V FSR), 母线电压只会读到一半。 */
#define INA219_CONFIG_VALUE   0x1FF7

/* 换算系数 */
#define INA219_BUS_MV_LSB     4u        /* BUSV 寄存器: 4mV/LSB(15 位有效) */
#define INA219_POWER_MW_LSB   2u        /* 功率 = 寄存器 * 20 * 0.1mA = 2mW/LSB */

/*==========================================================================
 * 内部: 16 位寄存器读写
 *========================================================================*/
static uint8_t ina219_write16(uint8_t addr7, uint8_t reg, uint16_t val)
{
    uint8_t buf[3];

    buf[0] = reg;
    buf[1] = (uint8_t)(val >> 8);
    buf[2] = (uint8_t)(val & 0xFF);
    return i2c_bus_write(addr7, buf, 3);
}

/* 成功返回 1 且 *out = 寄存器值; 失败返回 0 */
static uint8_t ina219_read16(uint8_t addr7, uint8_t reg, int16_t *out)
{
    uint8_t w = reg;
    uint8_t r[2];

    if (!i2c_bus_write_read(addr7, &w, 1, r, 2)) {
        return 0;
    }
    *out = (int16_t)(((uint16_t)r[0] << 8) | r[1]);
    return 1;
}

/*==========================================================================
 * 对外接口
 *========================================================================*/
uint8_t ina219_begin(uint8_t addr7)
{
    /* 先探测, 不在线就不写寄存器(省总线时间, 也避免把失败记录刷多) */
    if (!i2c_bus_probe(addr7)) {
        return 0;
    }
    /* 复位后默认配置即可写: 先校准再配置(顺序无强约束, 校准不丢) */
    if (!ina219_write16(addr7, INA219_REG_CAL, INA219_CAL_VALUE)) {
        return 0;
    }
    if (!ina219_write16(addr7, INA219_REG_CONFIG, INA219_CONFIG_VALUE)) {
        return 0;
    }
    return 1;
}

uint16_t ina219_read_bus_mv(uint8_t addr7)
{
    int16_t raw;

    if (!ina219_read16(addr7, INA219_REG_BUSV, &raw)) {
        return 0;
    }
    /* 高 15 位有效(bit0 是 CNVR/ ConversionReady 标志位) */
    return (uint16_t)(((uint16_t)raw >> 3) * INA219_BUS_MV_LSB);
}

uint16_t ina219_read_current_ma(uint8_t addr7)
{
    int16_t raw;

    /* 读 CURRENT 寄存器前必须确保已写 CAL(ina219_begin 里做过) */
    if (!ina219_read16(addr7, INA219_REG_CURRENT, &raw)) {
        return 0;
    }
    /* 有符号电流(uA) -> mA, 负值(反接)按 0 显示 */
    if (raw < 0) {
        return 0;
    }
    return (uint16_t)((uint16_t)raw * INA219_CURRENT_LSB_UA / 1000u);
}

uint32_t ina219_read_power_mw(uint8_t addr7)
{
    int16_t raw;

    if (!ina219_read16(addr7, INA219_REG_POWER, &raw)) {
        return 0;
    }
    return (uint32_t)(uint16_t)raw * INA219_POWER_MW_LSB;
}
