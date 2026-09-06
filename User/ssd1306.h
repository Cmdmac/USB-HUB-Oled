/********************************** (C) COPYRIGHT *********************************
 * File Name          : ssd1306.h
 * Description        : SSD1306 128x32 OLED (I2C, CH32V003 硬件 I2C1) 驱动头文件
 **********************************************************************************/
#ifndef __SSD1306_H
#define __SSD1306_H

#include <stdint.h>

#define SSD1306_W           128      /* 宽 128 像素 */
#define SSD1306_H           32       /* 高 32 像素 */
#define SSD1306_FB_SIZE     (SSD1306_W * SSD1306_H / 8)   /* 512 字节显存 */

/*
 * 初始化 I2C1(PC1=SDA, PC2=SCL) 与屏幕控制器。
 * 上电后需等待屏幕稳定(内部延时约 100ms), 会顺带清屏。
 */
void ssd1306_init(void);

/* 清空本地显存(不立即上屏, 需再调 ssd1306_update) */
void ssd1306_clear(void);

/*
 * 画一个 8x16 字符到本地显存。
 * @param x  字符左上角列(0..120)
 * @param y  字符左上角行, 必须是 8 的倍数(本驱动只支持页对齐绘制):
 *           128x32 上第 1 行文字用 y=0, 第 2 行用 y=16
 * @param ch 0x20~0x7E 内可打印字符, 越界字符按空格处理
 */
void ssd1306_draw_char(uint8_t x, uint8_t y, char ch);

/* 按顺序绘制一串字符(每字符 8px 宽), 超宽自动截断 */
void ssd1306_draw_text(uint8_t x, uint8_t y, const char *s);

/* 把本地显存整屏推送到屏幕(内部自动按 32 字节分帧) */
void ssd1306_update(void);

/* 毫秒/微秒阻塞延时 (SysTick 方案, 依赖 SystemCoreClock) */
void ssd1306_delay_ms(uint32_t ms);
void ssd1306_delay_us(uint32_t us);

/*==========================================================================
 * 调试/自检接口(不依赖串口, 应用层拿返回值自己打印)
 *========================================================================*/

/*
 * 只发地址看有没有 ACK(不发数据), 用来判断"这一路 I2C 上有没有这个设备"。
 * @param addr7 7 位地址(如 0x3C)
 * @return 1 = 有设备应答, 0 = 无 ACK(没接 / 地址错 / 上拉或接线问题)
 */
uint8_t ssd1306_is_addr_present(uint8_t addr7);

/* 用 hub_config.h 里配置的 HUB_I2C_ADDR 探测屏幕是否存在 */
uint8_t ssd1306_probe(void);

/*
 * 累计 I2C 传输失败次数(地址无 ACK 或字节传输超时)。
 * 初始化 + 刷屏后读一次: 一直是 0 说明这条总线通讯正常。
 */
uint16_t ssd1306_get_err_count(void);
void     ssd1306_clear_err_count(void);

/*
 * 整屏全亮自检(SSD1306 的 0xA5 命令, 忽略显存直接点亮全部像素)。
 * 用来区分"I2C 通不通"和"字库/排版对不对":
 *   全亮 => I2C 与屏幕硬件 OK, 问题在软件; 不亮 => 先查硬件。
 */
void ssd1306_set_all_on(uint8_t on);

#endif /* __SSD1306_H */
