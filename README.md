# DropDAP

基于 AT32F403A 的 SWD 调试器/烧录器固件。一根 USB 线同时提供在线调试、虚拟串口和 U 盘，把固件拷进 U 盘后，按一下按键即可脱机烧录。

> 硬件参考了雅特力（Artery）官方 AT-Link 的原理图；固件为自行编写，没有使用 AT-Link 的固件，用到的第三方库见文末。本项目原名 ATLINK，是个人开源项目，不是雅特力官方产品。工程文件名和代码内部标识仍沿用 `ATLINK`。

## 功能

- **CMSIS-DAP v2 调试器**：可用于 OpenOCD、pyOCD 等支持 CMSIS-DAP v2 的工具。Windows 下自动绑定 WinUSB，无需另装驱动。仅支持 SWD，不支持 JTAG。
- **虚拟串口**：USB CDC 与 USART1 透传，波特率、校验位和停止位由上位机设置。
- **离线烧录**：使用目标芯片的 Keil `.FLM` 算法，将 U 盘中的 HEX/BIN 写入目标芯片，并逐页回读校验。
- **15 MB U 盘**：存放离线烧录文件，数据保存在板载 W25Q128 中。
- **隐藏算法库**：W25Q128 末尾 1 MB 专门保存 `.FLM`，电脑上看不到，不会被误删。

## 硬件连接

主控为 AT32F403ACGT7，外部晶振 25 MHz，主频 240 MHz。

本节对应嘉立创EDA工程 `ATLINK` 的原理图 `Schematic1`（2026-12-21 版），LED 和按键均用板上位号表示。

### 目标板接口 CN3

| CN3 | 信号 | 主控引脚 | 接法 |
| --- | --- | --- | --- |
| 1 | GND | - | 接目标板 GND，必须共地 |
| 2 | nRESET | PB15 | 接目标板复位脚，开漏输出 |
| 3 | TX | PA9 | 接目标板 RX，默认 115200 8N1 |
| 4 | RX | PA10 | 接目标板 TX |
| 5 | SWCLK | PB12 | 接目标板 SWCLK |
| 6 | SWDIO | PB13 | 接目标板 SWDIO |
| 7 | 5V 输出 | - | 由开关 SW2 控制通断 |

> **注意：** CN3 第 7 脚输出的是 USB 5V，不是 3.3V。不要接到目标板的 3.3V 电源上；目标板自行供电时，请关闭 SW2 或不接此脚。

### 编程接口 H2

用于给 DropDAP 自身烧录固件：1 = GND，2 = SWCLK，3 = SWDIO，4 = 3.3V。

### 按键和指示灯

| 位号 | 连接 | 作用 |
| --- | --- | --- |
| SW3（KEY1） | PB0 | 启动离线烧录 |
| SW1 | CN3 的 nRESET | 手动复位目标板 |
| SW2 | CN3 第 7 脚 | 5V 输出开关 |
| LED1 | 3.3V | 电源指示 |
| LED2 | PA9 | 串口发送时闪烁 |
| LED3 | PA10 | 串口接收时闪烁 |
| LED4 | PA0 | 已连接目标 |
| LED5 | PA1 | 正在运行，或离线烧录结果 |
| LED6 | PB6 | 离线烧录，或在线烧录、读取数据时快闪 |

LED1、LED2、LED3 由电路直接驱动，不受固件控制。

### 板载 Flash

W25Q128 接 SPI1：CS = PA4，SCK = PA5，MISO = PA6，MOSI = PA7。

## 在线调试

接好 SWD 后，在调试软件中选择 CMSIS-DAP。以 OpenOCD 为例，将 `<目标>` 换成目标芯片的配置文件名：

```bash
openocd -f interface/cmsis-dap.cfg -c "transport select swd" -f target/<目标>.cfg
```

## 离线烧录

1. 将 DropDAP 接到电脑，打开名为 `DROPDAP` 的 U 盘。
2. 拷入一个 `.HEX` 或 `.BIN` 固件（两者同时存在时使用 HEX），并准备烧录算法：
   - **STM32F103、F407、L431、H723**：首次使用时，将对应的 `.FLM` 放到 U 盘根目录，或放到 U 盘的 `FLM` 文件夹内。按 SW3 时会自动存入隐藏算法库，之后可从 U 盘删除。
   - **其他芯片**：将对应的 `.FLM` 放到 U 盘根目录，只放一个（怎么选见 [FLM 选型说明](FLM/选型说明.md)）。

   `.FLM` 需自行从 Keil 器件包中提取，方法见 [FLM 选型说明](FLM/选型说明.md)。
3. 如需修改默认参数，再放入 `CONFIG.INI`。
4. 在电脑上安全弹出 U 盘，确保文件已写完。
5. 接好目标板并确认已供电，按下 SW3（KEY1）。

烧录过程中 LED5 和 LED6 闪烁。结束后：

- **成功**：LED5 常亮，LED4 熄灭。
- **失败**：LED4 和 LED5 一起闪烁，闪烁次数即错误码，每轮间隔 1 秒。

虚拟串口会输出以 `[DropDAP]` 开头的详细日志。

### 自动识别芯片

U 盘根目录没有 `.FLM` 时，固件会读取芯片 ID 和 Flash 容量，再从隐藏算法库中选择算法，库中没有时再找 U 盘的 `FLM` 文件夹：

| 芯片 | Flash 容量 | 使用的算法 |
| --- | --- | --- |
| STM32F103 | 16 ~ 128 KB | `STM32F1/STM32F10x_128.FLM` |
| STM32F103 | 256 ~ 512 KB | `STM32F1/STM32F10x_512.FLM` |
| STM32F103 | 768 KB ~ 1 MB | `STM32F1/STM32F10x_1024.FLM` |
| STM32F407 | 512 KB / 1 MB | `STM32F4/STM32F4xx_512.FLM` / `STM32F4xx_1024.FLM` |
| STM32L431 | 128 / 256 KB | `STM32L4/STM32L4xx_128.FLM` / `STM32L4xx_256.FLM` |
| STM32H723 | 512 KB / 1 MB | `STM32H7/STM32H72x-73x_1024.FLM` |

- 根目录有 `.FLM` 时直接使用它，不做自动识别。换用自动识别前，请先删除根目录的 `.FLM`。
- 芯片 ID 相同的型号会一并识别，例如 STM32F405/415/417 和 STM32L432/433/442/443。
- 程序超出芯片标称容量时会报错误 8，不会写入超出的部分。
- 识别不出的芯片报错误 9，不会擦写。

### 隐藏算法库

每次按 SW3，固件会先把 U 盘根目录和 `FLM` 文件夹中的算法存入算法库，虚拟串口日志显示 `saved in the hidden library` 即为成功。

- 只保存上表中的算法。其他芯片无法自动识别，其 `.FLM` 须一直放在 U 盘根目录。
- 要更新算法，把新的 `.FLM` 放到 U 盘再按一次 SW3，同名算法会被替换。
- 格式化 U 盘不会清除算法库。
- 从旧固件升级后，U 盘仍为 16 MB，算法库不启用。请备份文件，再[重新格式化](#格式化-u-盘)一次。

### 错误码

| 闪烁次数 | 含义 | 检查方向 |
| --- | --- | --- |
| 1 | 找不到文件，或 U 盘无法挂载 | U 盘中是否有 `.HEX`/`.BIN` 和对应的 `.FLM` |
| 2 | FLM 无法解析 | 算法文件是否完整 |
| 3 | 目标无响应，或烧录途中连接中断 | SWDIO、SWCLK、GND 接线和目标供电；可调低 `swd_clock` |
| 4 | 算法加载或初始化失败 | FLM 是否匹配芯片，`ram_start`/`ram_size` 是否正确 |
| 5 | 擦除失败 | 芯片是否有读写保护 |
| 6 | 编程失败 | FLM 是否匹配，供电是否稳定 |
| 7 | 校验失败 | 供电、接线；可调低 `swd_clock` |
| 8 | 固件文件有误 | HEX 是否损坏、地址是否递增、是否超出 Flash 范围 |
| 9 | 无法识别芯片 | 将对应的 `.FLM` 放到 U 盘根目录 |

### CONFIG.INI

所有参数均可省略，数值可用十进制或 `0x` 十六进制。参数名须小写，注释须单独成行，以 `#` 或 `;` 开头。

```ini
# 目标芯片中用于运行算法的 RAM
ram_start = 0x20000000
ram_size  = 0x2000
# SWD 时钟，单位 Hz
swd_clock = 20000000
# sector：只擦除用到的扇区；chip：整片擦除
erase     = sector
# 1：回读校验；0：不校验
verify    = 1
# 1：完成后复位运行；0：不复位
reset_run = 1
```

以上均为默认值。`ram_size` 须能容纳算法、页缓冲和至少 1 KB 栈。烧录 BIN 时默认从 FLM 中的 Flash 起始地址写入，要写到其他地址可加一行，例如 `bin_base = 0x08004000`。

### 格式化 U 盘

按住 SW3（KEY1）上电，会重新格式化 U 盘并**清空其中所有文件**。首次上电时，如果没有文件系统，也会自动格式化。

## 编译

1. 安装 VS Code、[EIDE](https://marketplace.visualstudio.com/items?itemName=CL.eide) 插件和 Arm GNU 工具链（`arm-none-eabi-gcc`），并在 EIDE 中设置工具链路径。
2. 用 VS Code 打开 `project/Eclipse_gcc/ATLINK.code-workspace`。
3. 选择 `Debug` 配置并编译。`Release` 尚未配置完整，请勿使用。

产物位于 `project/Eclipse_gcc/build/Debug/`，包括 `ATLINK.elf` 和 `ATLINK.hex`。该目录不纳入版本管理。

## 烧录 DropDAP 自身

将 ST-Link 接到 DropDAP 的 H2 接口，在 Git Bash 中运行：

```bash
cd project/Eclipse_gcc
bash flash.sh
```

脚本会烧录 `build/Debug/ATLINK.elf` 并回读校验，失败时最多尝试 5 次。运行前需要：

- 安装 Python 和 STM32CubeIDE（使用其自带的 OpenOCD 和 objcopy）。
- 按本机安装位置修改 `flash.sh` 开头的 `CUBE`、`GCC`、`OPENOCD` 和 `SCRIPTS` 路径。

如果在 EIDE 中点击烧录，还需将烧录命令中的 `bash.exe` 路径改为本机路径。

## 目录结构

```text
├── FLM/                    烧录算法的获取和选型说明
├── libraries/              AT32F403A 外设库和 CMSIS
├── middlewares/            USB 设备协议栈
├── ATLINK.ATWP             AT32 Work Bench 工程
└── project/
    ├── Eclipse_gcc/        EIDE/Eclipse 工程、链接脚本、烧录脚本
    ├── inc/                头文件
    ├── src/                源文件
    │   ├── atlink_app.c        主任务、串口透传、LED
    │   ├── atlink_class.c      USB 复合设备
    │   ├── atlink_desc.c       USB 描述符
    │   ├── atlink_offline.c    离线烧录流程
    │   ├── atlink_flm.c        FLM 解析与加载
    │   ├── atlink_swd.c        离线烧录的 SWD 访问
    │   ├── atlink_storage.c    U 盘挂载与格式化
    │   ├── atlink_msc_scsi.c   U 盘 SCSI 命令
    │   ├── spi_flash.c         W25Q128 驱动
    │   ├── free_dap/           CMSIS-DAP 实现
    │   └── fatfs/              FAT 文件系统
    └── tools/              Windows 串口改名工具
```

## 常见问题

**设备管理器中的串口显示为 "USB 串行设备"**
这是 Windows 的默认名称，不影响使用。双击 `project/tools/rename_com_port.bat` 并允许管理员权限，可改名为 `DropDAP Virtual COM Port`。串口号变化后需重新运行。

**U 盘中的 README.TXT 与本文不一致**
以本文为准。该文件只在格式化 U 盘时生成，升级固件不会更新旧文件。如需更新，请先备份 U 盘中的文件，再重新格式化。

**能否直接用于产品**
当前 USB VID 为 Artery 的 `0x2E3C`，仅适合开发测试。正式产品需换成自己的 VID/PID。

## 许可证

本项目自有代码采用 [MIT 许可证](LICENSE)。以下第三方代码不在 MIT 范围内，各自遵循原有条款：

| 位置 | 来源 | 条款 |
| --- | --- | --- |
| `project/src/free_dap/dap.c`、`project/inc/free_dap/dap.h` | [free-dap](https://github.com/ataradov/free-dap) | BSD 3-Clause，见 `project/src/free_dap/LICENSE` |
| `project/src/fatfs/ff.c`、`project/inc/fatfs/` | [FatFs](http://elm-chan.org/fsw/ff/) | 见 `project/src/fatfs/LICENSE.txt` |
| `libraries/cmsis/cm4/core_support/` | Arm CMSIS | Apache-2.0，见文件头部 |
| `libraries/` 其余部分、`middlewares/`、启动文件和链接脚本 | 雅特力 AT32F403A BSP | 仅授权配合雅特力单片机使用，见文件头部 |
| `project/` 中文件头部带 Artery 版权声明的文件，包括 `atlink_msc_scsi.*` | 雅特力 BSP 例程和 AT32 Work Bench 生成的代码，部分有修改 | 同上 |
| `atlink_class.c`、`atlink_desc.c` 中源自例程的部分 | 雅特力 BSP 例程 | 同上 |

Keil `.FLM` 烧录算法版权归芯片原厂所有，本仓库不提供。
