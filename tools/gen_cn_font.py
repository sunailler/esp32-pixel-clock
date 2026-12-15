#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
生成 16x16 中文点阵头文件，输出两个：

  arduino/pixel_clock/cn_font16.h      精简字库：内置格言用字 + 界面专用字（约 90 字，14KB）
  arduino/pixel_clock/cn_font_full.h   完整字库：GB2312 一级常用汉字 3755 + 常用标点（约 3775 字，125KB Flash）

固件里用 __has_include 自动挑：放了这个完整字库就用完整的，没放就用精简的。
网页上传自定义格言时，字库里没有的字会被跳过并列出。

用法：python3 tools/gen_cn_font.py
换字体：改 CANDIDATES（默认 GNU Unifont，本身就是 16x16 点阵设计，最清晰）
"""
from pathlib import Path
from PIL import Image, ImageDraw, ImageFont

HERE = Path(__file__).resolve().parent
SRC = HERE / "maxims.txt"
EXTRA = HERE / "extra_chars.txt"      # 格言用不到、但程序要单独显示的字（如 周一~周日）
OUT_DIR = HERE.parent / "arduino" / "pixel_clock"
OUT_SMALL = OUT_DIR / "cn_font16.h"
OUT_FULL = OUT_DIR / "cn_font_full.h"

CANDIDATES = [
    "/usr/share/fonts/truetype/unifont/unifont.ttf",
    "/usr/share/fonts/opentype/unifont/unifont.otf",
    "/usr/share/fonts/truetype/arphic/uming.ttc",
    "/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc",
]
FONT = next((p for p in CANDIDATES if Path(p).exists()), None)
THRESHOLD = 110  # 二值化门限：>110 算亮点

# 中文标点：一句格言里常有，16x16 里也能画得开
PUNCT = "，。、！？；：“”‘’（）《》…—-·"


def gb2312_level1():
    """GB2312 一级常用汉字：0xB0A1 - 0xD7F9，共 3755 个"""
    out = []
    for hi in range(0xB0, 0xD8):
        for lo in range(0xA1, 0xFF):
            try:
                out.append(bytes([hi, lo]).decode("gb2312"))
            except UnicodeDecodeError:
                continue
    return out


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


def emit(out_path, chars, maxims, font, note):
    out = []
    out.append("// 自动生成，别手动改！改 tools/maxims.txt 后跑：python3 tools/gen_cn_font.py")
    out.append(f"// 字体来源：{Path(FONT).name}  16x16 二值点阵")
    out.append(f"// {note}，共 {len(chars)} 个字，按码位升序（固件里二分查找）")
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
    out_path.write_text("\n".join(out), encoding="utf-8")
    print(f"  {out_path.name}: {len(chars)} 字 / {len(maxims)} 句格言 / "
          f"{out_path.stat().st_size / 1024:.0f} KB 源码 / Flash {len(chars) * 34 / 1024:.0f} KB")


def main():
    if FONT is None:
        raise SystemExit("找不到中文字体，请设置 CANDIDATES 里的路径")

    maxims = []
    for line in SRC.read_text(encoding="utf-8").splitlines():
        line = line.strip()
        if not line or line.startswith("#"):
            continue
        maxims.append(line)

    base = set()
    for m in maxims:
        if len(m) > 8:
            print(f"[警告] 「{m}」{len(m)} 个字，超过 8 个会被裁掉")
        base |= set(m)

    extra = set()
    if EXTRA.exists():
        for ch in EXTRA.read_text(encoding="utf-8").replace("\n", "").replace("\r", ""):
            if ch.strip():
                extra.add(ch)
    base |= extra

    font = ImageFont.truetype(FONT, 16)

    # 1. 精简字库：内置格言 + 界面用字（仓库里默认带这个，编译快）
    small = sorted(base, key=ord)
    emit(OUT_SMALL, small, maxims, font, "精简字库（内置格言 + 界面用字）")

    # 2. 完整字库：GB2312 一级常用汉字 + 常用标点 + 上面的字
    full = sorted(set(gb2312_level1()) | set(PUNCT) | base, key=ord)
    emit(OUT_FULL, full, maxims, font, "完整字库（GB2312 一级常用汉字 + 常用标点 + 界面用字）")


if __name__ == "__main__":
    main()
