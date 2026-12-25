# 生成 OpenOCD 脚本：直接操作 AT32F403A Flash 寄存器烧录 bin（ST 版 OpenOCD 不识别 AT32）
import sys, struct
binf, out = sys.argv[1], sys.argv[2]
base = 0x08000000
data = open(binf, 'rb').read()
data += b'\xff' * (-len(data) % 4)
SECTOR = 2048
FLASH = 0x40022000
L = ["init", "reset halt",
     f"mww {FLASH+0x04:#x} 0x45670123", f"mww {FLASH+0x04:#x} 0xCDEF89AB",  # 解锁 bank1
     f"mww {FLASH+0x0C:#x} 0x34"]                                           # 清状态
for s in range((len(data) + SECTOR - 1) // SECTOR):                         # 扇区擦除
    L += [f"mww {FLASH+0x10:#x} 0x2", f"mww {FLASH+0x14:#x} {base+s*SECTOR:#x}",
          f"mww {FLASH+0x10:#x} 0x42", "sleep 50"]
L += [f"mww {FLASH+0x10:#x} 0x1"]                                          # FPRGM
for i in range(0, len(data), 4):
    w = struct.unpack_from('<I', data, i)[0]
    if w != 0xFFFFFFFF:
        L.append(f"mww {base+i:#x} {w:#010x}")
L += ["sleep 10", f"mww {FLASH+0x10:#x} 0x80",                             # 清 FPRGM 并上锁
      f"mdw {FLASH+0x0C:#x}",
      f"verify_image {binf} {base:#x} bin",
      "reset run", "shutdown"]
open(out, 'w').write("\n".join(L) + "\n")
