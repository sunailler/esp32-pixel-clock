#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
从 maxims.txt 生成 16x16 中文点阵 + 格言表，输出到 arduino/pixel_clock/cn_font16.h

用法：python3 tools/gen_cn_font.py
换字库：改 FONT 变量（默认 GNU Unifont，本身就是 16x16 点阵设计，最清晰）
"""
import shutil
from pathlib import Path
from PIL import Image, ImageDraw, ImageFont

HERE = Path(__file__).resolve().parent
SRC = HERE / "maxims.txt"
EXTRA = HERE / "extra_chars.txt"      # 格言用不到、但程序要单独显示的字（如 周一~周日）
OUT = HERE.parent / "arduino" / "pixel_clock" / "cn_font16.h"

CANDIDATES = [
    "/usr/share/fonts/truetype/unifont/unifont.ttf",
    "/usr/share/fonts/opentype/unifont/unifont.otf",
    "/usr/share/fonts/truetype/arphic/uming.ttc",
    "/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc",
]
FONT = next((p for p in CANDIDATES if Path(p).exists()), None)
THRESHOLD = 110  # 二值化门限：>110 算亮点


def bitmap(ch, font):
    img = Image.new("L", (16, 16), 0)
    ImageDraw.Draw(img).text((0, 0), ch, fill=255, font=font)
    rows = []
    for y in range(16):
        bits = 0
        for x in range(16):
            if img.getpixel((x, y)) > THRESHOLD:
                bits |= 1 << (15 - x)   # 最高位 = 最左像素
        rows.append(bits)
    return rows


def main():
    if FONT is None:
        raise SystemExit("找不到中文字体，请设置 CANDIDATES 里的路径")

    maxims = []
    for line in SRC.read_text(encoding="utf-8").splitlines():
        line = line.strip()
        if not line or line.startswith("#"):
            continue
        maxims.append(line)

    chars = []
    for m in maxims:
        if len(m) > 8:
            print(f"[警告] 「{m}」{len(m)} 个字，超过 8 个会被裁掉")
        for ch in m:
            if ch not in chars:
                chars.append(ch)

    # 额外字：格言里没有、但界面要显示的字
    if EXTRA.exists():
        for ch in EXTRA.read_text(encoding="utf-8").replace("\n", "").replace("\r", ""):
            if ch.strip() and ch not in chars:
                chars.append(ch)

    font = ImageFont.truetype(FONT, 16)
    out = []
    out.append("// 自动生成，别手动改！改 tools/maxims.txt 后跑：python3 tools/gen_cn_font.py")
    out.append(f"// 字体来源：{Path(FONT).name}  16x16 二值点阵，共 {len(chars)} 个字")
    out.append("#pragma once")
    out.append("#include <stdint.h>")
    out.append("")
    out.append("typedef struct {")
    out.append("  uint16_t cp;          // Unicode 码位")
    out.append("  uint16_t rows[16];    // 16 行，每行 16 位，最高位=最左像素")
    out.append("} CnGlyph;")
    out.append("")
    out.append(f"static const CnGlyph CN_FONT[{len(chars)}] = {{")
    for ch in chars:
        rows = bitmap(ch, font)
        body = ", ".join(f"0x{r:04X}" for r in rows)
        out.append(f"  {{0x{ord(ch):04X}, {{{body}}}}},  // {ch}")
    out.append("};")
    out.append("#define CN_FONT_COUNT (int)(sizeof(CN_FONT) / sizeof(CN_FONT[0]))")
    out.append("")
    out.append(f"static const char* const CN_MAXIMS[{len(maxims)}] = {{")
    for m in maxims:
        out.append(f'  "{m}",')
    out.append("};")
    out.append("#define CN_MAXIM_COUNT (int)(sizeof(CN_MAXIMS) / sizeof(CN_MAXIMS[0]))")
    out.append("")

    OUT.write_text("\n".join(out), encoding="utf-8")
    kb = OUT.stat().st_size / 1024
    print(f"已生成 {OUT.relative_to(HERE.parent)}：{len(chars)} 个字、{len(maxims)} 句格言、{kb:.1f} KB 源码")
    print(f"点阵占 Flash 约 {len(chars) * 34} 字节")


if __name__ == "__main__":
    main()
