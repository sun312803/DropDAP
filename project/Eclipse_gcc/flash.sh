#!/usr/bin/env bash
# 通过 ST-Link + OpenOCD（STM32CubeIDE 自带）烧录 AT32F403A
# ST 版 OpenOCD 不识别 AT32 的 ID，这里用 at32_flash.py 生成直接操作 Flash 寄存器的脚本
# 用法: bash flash.sh [elf 文件]   (默认 build/Debug/ATLINK.elf)
set -e
cd "$(dirname "$0")"

CUBE=/d/STMicroelectronics/STM32CubeIDE_2.1.0/STM32CubeIDE/plugins
GCC=$CUBE/com.st.stm32cube.ide.mcu.externaltools.gnu-tools-for-stm32.14.3.rel1.win32_1.0.100.202602081740/tools/bin
OPENOCD=$CUBE/com.st.stm32cube.ide.mcu.externaltools.openocd.win32_2.4.400.202601091506/tools/bin/openocd.exe
SCRIPTS=$CUBE/com.st.stm32cube.ide.mcu.debug.openocd_2.3.300.202602021527/resources/openocd/st_scripts

ELF=${1:-build/Debug/ATLINK.elf}
OUT=$(dirname "$ELF")
BIN=$OUT/ATLINK.bin
[ -f "$ELF" ] || { echo "找不到 $ELF，请先编译"; exit 1; }

OCD=("$OPENOCD" -s "$SCRIPTS" -f interface/stlink-dap.cfg -c "transport select dapdirect_swd"
     -c "set CPUTAPID 0" -f target/stm32f1x.cfg)

"$GCC/arm-none-eabi-objcopy" -O binary "$ELF" "$BIN"
SIZE=$(stat -c %s "$BIN")
for try in 1 2 3 4 5; do
    echo "== 烧录 $BIN ($SIZE 字节)，第 $try 次"
    python at32_flash.py "$BIN" "$OUT/flash.cfg"
    "${OCD[@]}" -f "$OUT/flash.cfg" 2>&1 | grep -E "STLINK|voltage|Cortex|Error: (open|init)" || true

    echo "== 回读校验"
    rm -f "$OUT/readback.bin"
    "${OCD[@]}" -c "init; reset halt; dump_image $OUT/readback.bin 0x08000000 $SIZE; reset run; shutdown" >/dev/null 2>&1 || true
    if cmp -s "$BIN" "$OUT/readback.bin"; then
        echo "== 烧录成功，校验通过，芯片已复位运行"
        exit 0
    fi
    echo "== 校验不一致"; sleep 2
done
echo "== 烧录失败！请检查 ST-Link 连接，并确认没有其他程序占用 ST-Link"
exit 1
