# USB-HUB-Oled

基于 **CH32V003J4M6**（SOP8 封装）的双通道 USB HUB 功率监测器：用两片 **INA219** 采集 OUT1 / OUT2 两路输出的电压与电流，实时显示在 **I2C OLED** 上，主循环同时用 PD6 上的 LED 做心跳闪烁。

```
┌──────────────┐   VBUS/负载
│  USB HUB     │──┬────────────► OUT1 ──[0.1R]──► 设备1
│  (双口)      │  │                 │
│              │  └────────────► OUT2 ──[0.1R]──► 设备2
└──────┬───────┘                    │  │
       │        ┌──────────┐        │  │
       └────────┤ CH32V003 ├── I2C ─┴──┴─ INA219 ×2 (0x40 / 0x41)
                │          ├── I2C ───── OLED (SSD1306 / SSD1312)
                └──────────┘
```

---

## 功能特性

| 功能 | 说明 |
|---|---|
| 双通道实时监测 | OUT1 / OUT2 各自独立的电压、电流，由两片 INA219（0x40 / 0x41）提供 |
| 单位自动切换 | 电流 ≥ 1000mA 显示为 `A`（两位小数，如 `2.05A`），< 1000mA 显示整数 `mA`（如 `830mA`） |
| 右对齐不跳动 | 电压/电流字段固定列宽，单位切换时数字不会左右抖动 |
| 多屏型支持 | 0.91" 128x32 SSD1306（默认）、0.96" 128x64 SSD1312、0.96" 128x64 SSD1306，改一个宏即可 |
| 自适应布局 | 128x32 显示 2 行（OUT1/OUT2）；128x64 显示 4 行（标题 / OUT1 / OUT2 / TOTAL 合计电流） |
| 坏帧自愈 | 整帧上屏失败自动重试；数值长期不变时定期强制重发，规避"半屏错乱" |
| 共享总线层 | OLED 与 INA219 共用同一条 I2C1，收发、探测、总线恢复统一在 `i2c_bus` |
| 双 I2C 驱动模式 | 硬件 I2C1 外设 / 软件 bit-bang 一键切换，用于交叉验证"代码问题 vs 电气问题" |
| 开机自检 | 扫 I2C 地址、查屏幕应答、统计首帧传输错误、全屏点亮确认面板，结论走 SDI 单线打印 |
| 屏幕点亮测试模式 | 独立测试流程，遍历候选初始化参数逐一点亮，用于定位黑屏 |
| 零浮点零 sprintf | 纯整数拼串实现，适配 16KB Flash / 2KB RAM |
| 演示数据回退 | `HUB_USE_INA219=0` 时用三角波模拟数据，无硬件也能验证界面与单位切换 |
| 驱动可独立复用 | `ssd1306` 层只依赖 `i2c_bus` + `font8x16` + 一组宏，换 MCU 只改总线层，详见[复用 OLED 驱动](#复用-oled-驱动ssd1312--ssd1306) |

---

## 硬件

### 主控

- **CH32V003J4M6**（SOP8 封装，RISC-V QingKe V2A / RV32EC，16KB Flash / 2KB SRAM，6 个 GPIO）
- 调试/烧录：**WCH-LinkE**（MounRiver Studio 内置 OpenOCD + `wch-riscv.cfg`），走 PD1 的 1-wire SDI

**J4M6 (SOP8) 引脚分配**

| 脚号 | 引脚 | 复用能力 | 本工程用途 |
|---|---|---|---|
| 1 | **PD6** | ADC A1/A6、USART RX、TIM2_CH3 | **心跳 LED**（推挽输出） |
| 2 | VSS | 地 | GND |
| 3 | PA2 | ADC A0、OSCO | 未用（预留 ADC） |
| 4 | VDD | 电源 | 3.3V |
| 5 | **PC1** | I2C SDA（FT） | **OLED / INA219 的 SDA** |
| 6 | **PC2** | I2C SCL（FT） | **OLED / INA219 的 SCL** |
| 7 | PC4 | ADC A2、TIM1_CH4 | 未用（预留 ADC） |
| 8 | **PD1** | SWIO（SDI 调试口） | **WCH-LinkE 调试/烧录 + SDI printf** |

> 1 号脚在部分资料里写作 `PA1/PD6`（同一焊盘的双名称），代码里按 `PD6` 使用即可。

**SOP8 封装的硬限制（与 20 脚的 F4P6 相比）**

| 限制 | 影响 |
|---|---|
| 只有 6 个 GPIO（PD6 / PA2 / PC1 / PC2 / PC4 / PD1） | 本工程已用掉 PD6（LED）、PC1/PC2（I2C）、PD1（SWIO），**只剩 PA2 / PC4 可扩展** |
| 无 NRST 引脚 | 没有复位按键可接，只能靠上电复位（POR）或软件复位 |
| 无 PD5（USART TX 默认脚） | **串口只能收不能发**，`main.c` 里 `USART_Printf_Init(115200)` 那条分支在 SOP8 上无效 —— 日志必须走 SDI printf（工程已加 `-DSDI_PRINT=1`） |
| 无 SPI、无 PC0/PC3/PC5~PC7 | 不能用 SPI 外设，SPI 类器件只能软件模拟 |
| PD1 被 SWIO 占用 | 该脚不可挪作普通 IO（一挪就丢了调试/烧录口） |

> Flash / SRAM 与 20 脚版本完全一致（16KB / 2KB），移植只涉及引脚可用性，代码逻辑与资源占用不变。注意 0.96" 128x64 模式显存占 1024B，已占掉 2KB SRAM 的一半，改大缓冲前先算好栈空间。

### 接线

| 信号 | CH32V003 引脚（SOP8 脚号） | 外接 |
|---|---|---|
| I2C1_SCL | **PC2**（6 脚） | OLED SCL、两片 INA219 SCL（复用开漏，需 2.2k~4.7k 上拉至 3.3V） |
| I2C1_SDA | **PC1**（5 脚） | OLED SDA、两片 INA219 SDA（同上拉） |
| 电源 | VDD（4 脚）/ VSS（2 脚） | OLED VCC / GND |
| 心跳 LED | **PD6**（1 脚） | 推挽输出，主循环每 250ms 翻转（约 2Hz） |
| 调试/烧录 | **PD1**（8 脚） | WCH-LinkE 的 SWIO/SDI |

> 上拉电阻是硬性要求。缺少上拉或阻值过大（如 10k）+ 杜邦线偏长，典型表现是偶发错字、半屏错乱。

### INA219 配置

| 项目 | 值 | 说明 |
|---|---|---|
| OUT1 地址 | `0x40`（1000000） | A1=GND，A0=GND |
| OUT2 地址 | `0x41`（1000001） | A1=GND，A0=VCC |
| 采样电阻 | 0.1Ω（100mΩ） | 换电阻只改 `HUB_INA219_SHUNT_MOHM` |
| 量程 | 16V / PGA÷8（±320mV） | 配置字 `0x1FF7` |
| 电流满量程 | ±3.2768A | `0.1R × 3.2A = 320mV`，与 PGA 窗口匹配 |
| CURRENT_LSB | 0.1mA/LSB | 校准寄存器 CAL = 4096（0x1000） |
| 总线电压 LSB | 4mV/LSB | 对应 BRNG=0（16V FSR） |

> ⚠️ **改采样电阻时**必须保证 `满量程电流 × R_SHUNT ≤ 320mV`，否则需把 PGA 增益调小（配置字 bit12-11）。

---

## 显示布局

**0.91" 128x32（2 行，每行 16 字符 × 8x16 字模 = 128px 满宽）**

```
OUT1:5.02V 2.05A
OUT2:5.01V 830mA
```

**0.96" 128x64（4 行）**

```
USB-HUB POWER
OUT1:5.02V 2.05A
OUT2:5.01V 830mA
TOTAL: 2.88A
```

---

## 目录结构

```
USB_HUB.wvproj           MounRiver Studio 工程文件
USB_HUB.launch           OpenOCD 调试配置（WCH-LinkE）
.cproject                RISC-V 编译配置（含 -DSDI_PRINT=1）
.template                芯片与烧录参数（CH32V003J4M6 / WCH-Link）
User/
├── main.c               主循环 + 开机自检 usb_hub_diag()
├── hub.c / hub.h        界面层：排版、A/mA 自动切换、右对齐拼串
├── hub_config.h         ★ 全部可裁剪配置集中在此
├── i2c_bus.c / .h       I2C1 公共总线层（硬件/bit-bang 双模式、探测、总线恢复）
├── ssd1306.c / .h       OLED 驱动 + 显存 + 分帧上传 + 失败重发
├── oled_test.c / .h     屏幕点亮测试程序（HUB_OLED_TEST_MODE=1 时接管 main）
├── ina219.c / .h        INA219 驱动（配置、校准、电压/电流/功率读取）
├── measure.c / .h       数据源抽象（真实 INA219 / 三角波演示数据）
├── font8x16.c / .h      ASCII 0x20~0x7E 点阵字库
├── system_ch32v00x.c    WCH EVT 系统时钟
└── ch32v00x_it.c        中断向量
```

---

## 关键配置（`User/hub_config.h`）

| 宏 | 默认值 | 作用 |
|---|---|---|
| `HUB_OLED_TYPE` | `HUB_OLED_0P91_SSD1306` | 屏型三选一：`0P91_SSD1306` / `0P96_SSD1312` / `0P96_SSD1306` |
| `HUB_I2C_ADDR` | `0x3C` | OLED 7 位地址（SA0=GND→0x3C，SA0=VCC→0x3D）。**不要填 0x78** |
| `HUB_I2C_USE_BITBANG` | `1` | `1`=软件 bit-bang（当前，时序宽松）；`0`=硬件 I2C1 外设 |
| `HUB_I2C_SPEED_HZ` | `100000` | 硬件 I2C 模式时钟（稳定后可试 400k，需 2.2k 上拉） |
| `HUB_I2C_BITBANG_HALF_US` | `5` | bit-bang 半位周期（≈100kHz）；偶发错字时试 8~10 降速 |
| `HUB_I2C_SCL_WAIT_US` | `20` | 拉高 SCL 后等待确认，补偿缓上升沿 + 从机时钟拉伸 |
| `HUB_USE_INA219` | `1` | `1`=读真实 INA219；`0`=三角波演示数据 |
| `HUB_INA219_ADDR_CH1/CH2` | `0x40` / `0x41` | 两通道 INA219 地址 |
| `HUB_INA219_SHUNT_MOHM` | `100` | 采样电阻（mΩ），**按实际板子修改** |
| `HUB_CURRENT_A_TH_MA` | `1000` | 电流单位切换阈值 |
| `HUB_POLL_MS` | `100` | 主循环刷新周期（ms） |
| `HUB_OLED_FLUSH_RETRY` | `3` | 整帧上传失败重试次数 |
| `HUB_FORCE_REFRESH_EVERY` | `20` | 数值不变时每 N 次强制重发一帧（≈2s） |
| `HUB_OLED_TEST_MODE` | `0` | `1`=上电进点亮测试，不进主循环 |
| `HUB_ENABLE_DIAG` | `0` | `1`=上电自检（SDI 打印 + 全屏点亮）；**脱机运行前必须置 0** |

---

## 复用 OLED 驱动（SSD1312 / SSD1306）

这套驱动不依赖本项目业务，可以直接抽出来用在别的工程里。下面是把 `ssd1306`（含 SSD1312 128x64）搬到新项目需要知道的全部信息。

### 1. 需要拷走的文件

| 文件 | 必需 | 行数 | 作用 |
|---|---|---|---|
| `User/ssd1306.c / .h` | ✅ | 289 / 121 | 初始化序列、显存、字符绘制、分帧上传、失败重发 |
| `User/font8x16.c / .h` | ✅ | 293 / 24 | ASCII 0x20~0x7E 的 8x16 点阵（没有它 `draw_char` 链接不过） |
| `User/i2c_bus.c / .h` | ✅ | 613 / 63 | 总线层（总线收发、探测、错误计数、延时）。**换 MCU 只改这一个文件** |
| `User/hub_config.h` | ⚠️ 部分 | 177 | 只需取 OLED 相关宏；也可自己写一份（见第 2 节清单） |

依赖方向是单向的，砍掉 `hub.c`（排版业务）不影响驱动：

```
hub.c  →  ssd1306.c  →  i2c_bus.c
                  ↘  font8x16.c
        hub_config.h  ← 三者共用的宏
```

### 2. 驱动只依赖这些宏

`ssd1306.c` 不读寄存器以外的任何全局状态，所需的编译期配置只有 6 组：

```c
HUB_I2C_ADDR            // 7 位地址, 0x3C / 0x3D
HUB_OLED_H              // 32 或 64
HUB_SSD1306_SEG         // 0xA0 / 0xA1
HUB_SSD1306_COM         // 0xC8 / 0xC0
HUB_SSD1306_COMCFG      // 0xDA 参数
HUB_SSD1306_CP          // 0x8D 电荷泵
HUB_SSD1306_PRECHG      // 0xD9 预充电
HUB_SSD1306_VCOMH       // 0xDB VCOMH
HUB_SSD1306_CONTRAST    // 0x81 对比度
HUB_SSD1306_IREF        // 0xAD 参数, SSD1306 填 0 表示不发这条
HUB_OLED_FLUSH_RETRY    // 整帧重试次数
```

最省事的做法：把 `hub_config.h` 里"SSD1306 I2C 参数"到"IREF 预设"这一段（约 100 行）整段拷过去，只改 `HUB_OLED_TYPE`。

### 3. 最小可用代码

```c
#include "ssd1306.h"
#include "hub_config.h"

SystemCoreClockUpdate();
Delay_Init();                 /* WCH EVT 的 SysTick 延时, i2c_bus 的延时依赖它 */

ssd1306_init();               /* 建总线 + 发初始化序列 + 清屏, 内部已等 100ms */

ssd1306_clear();
ssd1306_draw_text(0,  0, "OUT1:5.02V 2.05A");
ssd1306_draw_text(0, 16, "OUT2:5.01V 830mA");
ssd1306_draw_text(0, 32, "TOTAL: 2.88A");
ssd1306_draw_text(0, 48, "SSD1312 128x64");
ssd1306_update();             /* 整帧上屏, 内部自动分帧 + 失败重发 */
```

`y` 只能取 **0 / 16 / 32 / 48**（128x64）或 **0 / 16**（128x32），原因见第 6 节。

### 4. 三种屏型参数对照（复用 SSD1312 最容易出错的地方）

| 参数 | SSD1306 128x32 | SSD1306 128x64 | **SSD1312 128x64** | 填错的后果 |
|---|---|---|---|---|
| `0xAD` IREF | 不发 | 不发 | **`0x50`（必须发）** | **全屏不亮，但 I2C 完全正常** |
| `0x8D` 电荷泵 | `0x14` | `0x14` | **`0x72`（9V）** | 黑屏 / 极暗；SSD1312 只认 `12h/52h/72h/92h` |
| `0xDA` SEG/COM 配置 | `0x02` | `0x12` | **`0x10`** | 花屏、缺行、下半屏不出 |
| `0xD9` 预充电 | `0xF1` | `0xF1` | **`0x22`** | 亮度异常、残影 |
| `0xDB` VCOMH | `0x40` | `0x40` | **`0x30`** | 对比度异常 |
| `0x81` 对比度 | `0xFF` | `0xCF` | **`0x7F`** | 过亮/过暗 |
| `0xA8` 复用比 | `0x1F` | `0x3F` | `0x3F` | 由 `HUB_OLED_H` 自动算，一般不用管 |
| `0xA0/A1` 段重映射 | `0xA1` | `0xA1` | `0xA1` | 文字左右镜像 → 换成 `0xA0` |
| `0xC8/C0` COM 方向 | `0xC8` | `0xC0` | `0xC0` | 文字上下颠倒 → 两者对调 |

> 上表数值均来自本项目实测 + 数据手册；**换屏/换批次时以实测为准**，模组的贴装方向、是否装 IREF 电阻都会影响。

### 5. SSD1312 的四个必知差异

1. **`ADh` 是 SSD1312 独有命令，也是最坑的一条。** 复位默认是"外部 IREF"，需要 IREF 脚外挂电阻到 VSS；0.96" 模组普遍不装这颗电阻 → 段驱动器没有参考电流 → **面板一个点都不亮，而 probe 得通、`err=0`、连 `0xA5` 全屏点亮也不亮**。必须发 `0xAD, 0x50` 切到内部 IREF。这也是最容易误判成"接线/总线坏了"的地方。
2. **电荷泵取值不通用。** SSD1306 的 `0x14` 在 SSD1312 上是无效值，必须用 `12h/52h/72h/92h`，`0x72` = 9V 最常用。
3. **`DAh` 复位默认值不同。** SSD1312 默认 `0x10`，与 SSD1306 的 `0x12`/`0x02` 不同，所以初始化必须显式发 `0xDA`，不能指望上电默认值。
4. **命令集兼容但参数不兼容。** 除了上面几条，`AE/AF/A4/A6/21h/22h/40h/D3h/D5h/81h` 等用法一致，所以一份驱动可以通过宏切屏型 —— 本工程就是这么做的。

若你的 SSD1312 模组初始化后仍不亮，**优先尝试把 `ADh` 命令挪到 `0x8D`（电荷泵）之后再发**，不同批次对命令顺序的容忍度略有差异。

### 6. 驱动层的硬性假设（复用时别踩）

| 假设 | 说明 / 绕过办法 |
|---|---|
| **绘制坐标只能页对齐** | `draw_char` 遇到 `y & 0x07` 直接 return（不画，也不报错）。要任意 y 需改成"读-改-写"的位合成绘制。 |
| **只有 ASCII 字库** | `0x20~0x7E`，越界字符按空格处理。中文要自建 GB2312 点阵表并改 `draw_char` 的取模方式。 |
| **字库列序是两段式** | `font8x16[ch][0..7]` = 上半页列 0~7，`font8x16[ch][8..15]` = 下半页。换字库时要按这个顺序重排。 |
| **显存是静态数组** | `SSD1306_FB_SIZE = 128 × (H/8)`，即 **512B / 1024B**。128x64 在 2KB SRAM 的 CH32V003 上占掉一半；想省 RAM 得改成"按页生成 + 按页推送"。 |
| **单帧长度有上限** | 命令帧 `0x00 + ≤31 字节`（`buf[32]`），数据帧按 32 字节切片，超长必须分段。 |
| **整屏刷新耗时** | 100kHz 下 128x64 一帧约 90~100ms（1KB × 9bit）。主循环节拍要留够，或提到 400kHz / 减少刷新次数。 |
| **失败必须中止，不能续发** | `oled_send_data()` 任一字节失败立刻返回 0，由 `flush_pages()` 重设寻址窗口（21h/22h）后整帧重发。**改成"跳过失败分片继续发"会直接导致半屏错乱**，因为从机 DDRAM 少了字节、后续内容整体前移。 |
| **SH1106 不适用 `flush_pages()`** | SH1106 不认 `21h/22h`，必须自己发页寻址（`0xB0+page`、`0x00`/`0x10`）后调 `ssd1306_send_data()` 一页一页灌。 |

### 7. 移植到其他 MCU

只改 `i2c_bus.c`，`ssd1306.c` 一行都不用动。需要替换的函数：

| 函数 | CH32V003 实现 | 换成 HAL 的写法 |
|---|---|---|
| `i2c_bus_init()` | GPIO 复用开漏 + `I2C_Init` | `HAL_I2C_Init()` |
| `i2c_bus_write(addr7, buf, n)` | 硬件 I2C 事件轮询 / bit-bang | `HAL_I2C_Master_Transmit(&hi2c, addr7 << 1, buf, n, 10)` |
| `i2c_bus_write_read(...)` | 写寄存器再读 | `HAL_I2C_Mem_Read(...)` 或 `Transmit` + `Receive` |
| `i2c_bus_probe(addr7)` | 发地址看 ACK | `HAL_I2C_IsDeviceReady(&hi2c, addr7 << 1, 3, 10)` |
| `i2c_bus_delay_us/ms()` | SysTick 阻塞延时 | `HAL_Delay()` / DWT 计数器 |

两个容易翻车的点：

- **地址要左移**：`i2c_bus` 全层用的是 7 位地址，HAL 的 `DevAddress` 是 8 位，调用时统一 `addr7 << 1`。
- **延时精度**：bit-bang 模式靠 `delay_us` 翻转电平，`HAL_Delay()` 最小 1ms 粒度太粗，必须用 DWT 或定时器做微秒延时。

### 8. 复用后黑屏的三步定位

1. `ssd1306_is_addr_present(0x3C)` / `(0x3D)` —— 都不应答就别看软件了，查上拉、供电、SDA/SCL 是否接反。
2. `ssd1306_set_all_on(1)` —— **全亮**说明 I2C 与面板都好，问题在显存/字库/排版；**不亮**则回第 4 节核 `0xAD`、`0x8D`、`0xDA` 三个参数。
3. 读 `ssd1306_get_err_count()` —— 刷新后一直为 0 说明传输正常，屏幕不亮就是参数/面板问题；不为 0 则先解决电气层（降速、加强上拉、缩短走线）。

> 代码为 Apache-2.0，复用时保留文件头版权声明即可。

---

## 编译与烧录

1. 用 **MounRiver Studio** 打开 `USB_HUB.wvproj`（工程已配置 CH32V003J4M6 / SOP8 + RISC-V GCC + WCH-Link）。
2. 按实际屏幕型号修改 `hub_config.h` 的 `HUB_OLED_TYPE`，按实际采样电阻修改 `HUB_INA219_SHUNT_MOHM`。
3. Build → 生成 `obj/USB_HUB.hex`。
4. **Download**（WCH-LinkE，Erase All + Program + Verify + Reset）。

### 调试日志（SDI 单线打印）

工程已加编译宏 `-DSDI_PRINT=1`，`printf` 走 WCH-LinkE 调试口，**不占用 UART 引脚**：

- 用 **WCH-LinkUtility ≥ 1.8** 勾选 `Enable SDI Printf`，打开 LinkE 的 COM 口查看。
- 把 `HUB_ENABLE_DIAG` 置 `1` 可看到完整自检输出：系统时钟、`0x3C/0x3D` 屏幕探测、`0x40/0x41` INA219 探测、首帧 I2C 错误计数。
- ⚠️ **脱离调试器独立供电时，SDI printf 会卡在等调试器读邮箱**，所以量产/独立运行必须把 `HUB_ENABLE_DIAG` 置 `0`。

---

## 排障手册

| 现象 | 原因与处理 |
|---|---|
| 屏幕全黑，但 I2C 探测 `FOUND`、`err=0` | **0.96" SSD1312 模组缺 IREF 电阻**。复位默认走"外部 IREF"，段驱动器无参考电流 → 一个点都不亮。必须发 `ADh` = `0x50`（启用内部 IREF），已由 `HUB_SSD1306_IREF` 自动处理。 |
| 屏幕全黑，I2C 探测 `NOT FOUND` | 地址错（试 0x3D）、上拉缺失/偏弱、SDA/SCL 接反、供电不足。 |
| 文字左右镜像 | 把 `HUB_SSD1306_SEG` 在 `0xA0` ↔ `0xA1` 之间对调。 |
| 文字上下颠倒 | 把 `HUB_SSD1306_COM` 在 `0xC8` ↔ `0xC0` 之间对调。 |
| 屏幕偏暗 | 调对比度 `HUB_SSD1306_CONTRAST`；SSD1312 的电荷泵只能取 `12h/52h/72h/92h`（0x14 无效）。 |
| **上半屏正常、下半屏错位** | 某个字节从机没 ACK，DDRAM 少收字节导致整帧前移。`ssd1306_update()` 会重设寻址窗口（21h/22h）后整帧重发；配合 `HUB_FORCE_REFRESH_EVERY` 兜底自愈。若频繁出现，先把半位周期降到 `HUB_I2C_BITBANG_HALF_US=8~10`，并加强上拉。 |
| 电压读数只有实际值一半 | 配置字 `BRNG`（bit13）写成了 1（32V FSR），而 `INA219_BUS_MV_LSB` 按 4mV 算。本工程用 `0x1FF7`（BRNG=0，16V FSR）。 |
| 电流恒为 0 / 反向 | 采样电阻值填错（`HUB_INA219_SHUNT_MOHM`）；或负载电流方向与采样点相反；器件掉线时 `measure` 直接返回 0。 |
| 屏幕时好时坏 | 用 `HUB_I2C_USE_BITBANG` 交叉验证：bit-bang 能亮 → 硬件 I2C 外设配置问题；bit-bang 也黑 → 电气/接线/面板问题。 |
| 程序跑飞后无法重新烧录 | J4M6 没有 NRST，按键复位不可用；且 **PD1 是唯一的 SWIO 口**，一旦被代码配成普通 IO 就再也连不上。断电重新上电再烧，并确认 PD1 未被复用。 |
| 打印有输出但串口工具收不到 | SOP8 没有引出 PD5（USART TX），`USART_Printf_Init()` 分支无效。日志只能从 WCH-LinkE 的 SDI 通道看（`-DSDI_PRINT=1`）。 |

---

## 更新记录

| 提交 | 日期 | 内容 |
|---|---|---|
| `806dc62` | 2026-09-25 | 切换为真实 INA219 采样数据（`HUB_USE_INA219=1`） |
| `5a8bd28` | 2026-09-13 | 支持 0.96" 128x64 SSD1312；新增屏幕点亮测试程序；修复半屏错乱 |
| `14f4d92` | 2026-09-06 | 新增 INA219 电压/电流采样（0x40/0x41），抽出共享 `i2c_bus` 层 |
| `c41893c` | 2026-09-06 | OUT1/OUT2 标签后补冒号 |
| `4c87153` | 2026-09-06 | 初始提交：CH32V003 USB HUB + SSD1306 OLED 显示 |

---

## 许可

[Apache License 2.0](LICENSE)
