/********************************** (C) COPYRIGHT *******************************
 * File Name          : main.c
 * Author             : WCH
 * Version            : V1.0.0
 * Date               : 2026/09/06
 * Description        : Main program body.
 *                      USB-HUB: 双通道电压/电流在 SSD1306 128x32 上分两行显示
 *********************************************************************************
 * Copyright (c) 2021 Nanjing Qinheng Microelectronics Co., Ltd.
 * Attention: This software (modified or not) and binary are used for
 * microcontroller manufactured by Nanjing Qinheng Microelectronics.
 *******************************************************************************/

/*
 *@Note
 *USB-HUB 双通道电压/电流显示
 *硬件: CH32V003 + SSD1306 128x32 OLED (I2C)
 *接线: PC2 (I2C1_SCL) -> OLED SCL   (需上拉 2.2k~4.7k 至 3.3V)
 *      PC1 (I2C1_SDA) -> OLED SDA   (需上拉 2.2k~4.7k 至 3.3V)
 *      3.3V -> VCC, GND -> GND
 *日志: SDI 单线打印(走 WCH-LinkE 调试口, 不占 UART 引脚), 工程宏 -DSDI_PRINT=1;
 *      用 WCH-LinkUtility(>=1.8) 勾选 Enable SDI Printf 并打开其 COM 口查看
 *
 *显示(每行 16 字符, 8x16 字模, 满宽 128 像素):
 *      行1: OUT1 5.02V 2.05A      电流 >=1A -> 单位 A
 *      行2: OUT2 5.01V 830mA      电流 <1A  -> 单位 mA
 *
 *文件说明(与 EVT 例程一致的 User 目录结构):
 *      main.c          - 本文件, 主循环 + 开机自检
 *      i2c_bus.c/.h    - I2C1 公共总线层(OLED 与 INA219 共用, 软件/硬件双模式)
 *      ssd1306.c/.h    - SSD1306 驱动 + 自检接口
 *      ina219.c/.h     - INA219 电压电流计驱动(0x40/0x41, 与 OLED 同总线)
 *      font8x16.c/.h   - ASCII 8x16 点阵字库(0x20~0x7E)
 *      hub.c/.h        - 两行界面排版 + A/mA 单位自动切换
 *      hub_config.h    - 可裁剪配置(I2C 地址/速率/屏幕朝向/单位阈值/INA219/刷新节拍)
 *      measure.c/.h    - 电压电流数据源(HUB_USE_INA219=1 真实采样, =0 演示数据)
 */

#include "debug.h"

#include "hub.h"
#include "hub_config.h"
#include "i2c_bus.h"
#include "measure.h"
#include "ssd1306.h"

/*********************************************************************
 * @fn      usb_hub_diag
 *
 * @brief   开机自检: 扫 I2C 总线上有哪些设备、屏幕有没有应答、
 *          首帧刷新有没有传输出错, 最后全屏点亮 1 秒确认屏幕硬件正常。
 *          结论通过 SDI 单线打印输出(WCH-Link 调试口), 不用猜。
 *
 * @return  none
 */
#if HUB_ENABLE_DIAG
static void usb_hub_diag(void)
{
    uint8_t p3c;
    uint8_t p3d;

    printf("\r\n=== USB-HUB boot ===\r\n");
    printf("SystemClk:%d  OLED addr:0x%02X\r\n", SystemCoreClock, HUB_I2C_ADDR);

    /* 1) 探测 SSD1306 两个候选地址(0x3C/0x3D), 毫秒级完成 */
    p3c = ssd1306_is_addr_present(0x3C);
    p3d = ssd1306_is_addr_present(0x3D);
    printf("I2C probe 0x3C:%s 0x3D:%s\r\n",
           p3c ? "FOUND" : "-", p3d ? "FOUND" : "-");

    /* 1.1) 探测两片 INA219(OUT1=0x40, OUT2=0x41) */
    printf("I2C probe 0x40:%s 0x41:%s\r\n",
           i2c_bus_probe(HUB_INA219_ADDR_CH1) ? "FOUND" : "-",
           i2c_bus_probe(HUB_INA219_ADDR_CH2) ? "FOUND" : "-");

    /* 2) 配置地址上有没有屏幕 */
    if (ssd1306_probe()) {
        printf("OLED: FOUND @0x%02X\r\n", HUB_I2C_ADDR);
    } else {
        printf("OLED: NOT FOUND @0x%02X -> check addr/pullup/wiring\r\n", HUB_I2C_ADDR);
    }

    /* 3) 刷一帧看有没有传输错误(计数应为 0) */
    ssd1306_clear_err_count();
    hub_refresh(measure_voltage_mv(1), measure_current_ma(1),
                measure_voltage_mv(2), measure_current_ma(2));
    printf("first refresh: i2c errors = %u\r\n", ssd1306_get_err_count());

    /* 4) 全屏点亮自检(连闪 3 次便于观察): 区分"I2C通不通"和"屏幕面板/供电"。
     *    若面板正常: 会看到 全亮→文字(OUT1/OUT2)→全亮→文字 闪烁; 结束常显文字 */
    {
        uint8_t k;
        for (k = 0; k < 3; k++) {
            ssd1306_set_all_on(1);
            Delay_Ms(400);
            ssd1306_set_all_on(0);
            Delay_Ms(150);
        }
    }
}
#endif /* HUB_ENABLE_DIAG */

/*********************************************************************
 * @fn      main
 *
 * @brief   Main program.
 *
 * @return  none
 */
int main(void)
{
    SystemCoreClockUpdate();          /* 更新全局内核时钟变量(延时依赖) */
    Delay_Init();                     /* EVT 标准 SysTick 延时初始化 */

    /* 日志通道: SDI 单线打印(走 WCH-Link 调试口, 不占 UART 引脚)。
     * 需在 .cproject 里加编译宏 -DSDI_PRINT=1(本工程已加), 否则走 USART PD5 分支。
     * 查看: WCH-LinkUtility(>=1.8) 勾选 Enable SDI Printf 并打开 LinkE 的 COM 口。 */
#if (SDI_PRINT == SDI_PR_OPEN)
    SDI_Printf_Enable();
#else
    USART_Printf_Init(115200);
#endif

    /* 屏幕初始化: I2C1 + SSD1306 配置 + 清屏(内部含上电延时) */
    hub_init();

    /* 演示数据初始化(接真实 ADC/INA 采样后可删) */
    measure_init();

    /* 开机自检(仅调试期开启: SDI 打印 + 全屏点亮 1 秒)。
     * 独立运行前把 hub_config.h 的 HUB_ENABLE_DIAG 置 0。 */
#if HUB_ENABLE_DIAG
    usb_hub_diag();
#endif

    while (1) {
        /* 1) 采集/推进数据: 当前为模拟三角波, 换成真实采样即可 */
        measure_poll();

        /* 2) 刷新界面(电压 mV / 电流 mA; 数值未变会自动跳过整屏刷新) */
        hub_refresh(measure_voltage_mv(1), measure_current_ma(1),
                    measure_voltage_mv(2), measure_current_ma(2));

        /* 3) 节拍延时, 与 hub_config.h 的 HUB_POLL_MS 一致 */
        Delay_Ms(HUB_POLL_MS);
    }
}
