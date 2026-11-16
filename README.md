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
