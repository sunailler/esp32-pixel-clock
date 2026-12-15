#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
生成农历表 arduino/pixel_clock/lunar_table.h

原理：ESP32 上不做天文计算，只把「每年正月初一的公历日期 + 闰月 + 各月大小」
压成一张 23 年的小表（2023–2045，约 115 字节 Flash），运行期用日期差直接查。

用法：python3 tools/gen_lunar_table.py
依赖：pip install lunardate
"""
from datetime import date, timedelta
from pathlib import Path

from lunardate import LunarDate

HERE = Path(__file__).resolve().parent
OUT = HERE.parent / "arduino" / "pixel_clock" / "lunar_table.h"

YEAR_FROM = 2023
YEAR_TO = 2045
EPOCH = date(2024, 1, 1)   # 固定基准，C 侧 daysFrom2024() 用同一基准


def collect():
    """扫描每天的农历，抽出每个农历年的正月初一、闰月、各月天数（按月份顺序）。"""
    years = {}
    d = date(YEAR_FROM, 1, 1)
    end = date(YEAR_TO + 1, 3, 15)         # 多扫一年，保证最后一年腊月长度和下一年正月初一都拿到
    while d < end:
        ld = LunarDate.fromSolarDate(d.year, d.month, d.day)
        if ld.day == 1:                    # 某农历月的初一
            y = years.setdefault(ld.year, {"newYear": None, "months": []})
            if ld.month == 1 and not ld.isLeapMonth:
                y["newYear"] = d
            y["months"].append((ld.month, ld.isLeapMonth, d))
        d += timedelta(days=1)

    table = []
    for ly in range(YEAR_FROM, YEAR_TO + 1):
        y = years[ly]
        months = y["months"]
        # 按时间顺序排，算出每个月天数
        lens = []
        leap = 0
        for i, (m, is_leap, start) in enumerate(months):
            nxt = months[i + 1][2] if i + 1 < len(months) else None
            if nxt is None:                # 最后一个月（腊月）到下一年正月初一
                nxt = years[ly + 1]["newYear"]
            lens.append((nxt - start).days)
            if is_leap:
                leap = m
        assert 12 <= len(lens) <= 13, (ly, len(lens))
        assert all(n in (29, 30) for n in lens), (ly, lens)
        mask = 0
        for i, n in enumerate(lens):
            if n == 30:
                mask |= 1 << i
        table.append({
            "year": ly,
            "start": (y["newYear"] - EPOCH).days,
            "leap": leap,
            "lens": lens,
            "mask": mask,
        })
    return table


def main():
    table = collect()

    out = []
    out.append("// 自动生成，别手动改！跑 python3 tools/gen_lunar_table.py 重新生成")
    out.append(f"// 农历表 {YEAR_FROM}-{YEAR_TO}：每年 正月初一(相对 {EPOCH} 的天数) + 闰月 + 各月大小(1=30天)")
    out.append("#pragma once")
    out.append("#include <stdint.h>")
    out.append("")
    out.append("typedef struct {")
    out.append("  int16_t  startDay;   // 正月初一，相对 2024-01-01 的天数（可为负）")
    out.append("  uint8_t  leapMonth;  // 闰几月，0 = 无闰月")
    out.append("  uint16_t longMask;   // 第 i 个月 1=30 天、0=29 天（含闰月的顺序槽位）")
    out.append("} LunarYear;")
    out.append("")
    out.append(f"static const LunarYear LUNAR[{len(table)}] = {{")
    for r in table:
        out.append(f"  {{{r['start']}, {r['leap']}, 0x{r['mask']:04X}}},  // {r['year']}  "
                   f"闰{r['leap'] if r['leap'] else '无'}  {'/'.join(map(str, r['lens']))}")
    out.append("};")
    out.append("#define LUNAR_COUNT  (int)(sizeof(LUNAR) / sizeof(LUNAR[0]))")
    out.append(f"#define LUNAR_FIRST  {YEAR_FROM}")
    out.append("// 农历月名：正月…腊月；日名：初一…三十")
    out.append("static const char* const LUNAR_MONTH[12] = {")
    out.append('  "正月","二月","三月","四月","五月","六月",')
    out.append('  "七月","八月","九月","十月","冬月","腊月"')
    out.append("};")
    out.append("static const char* const LUNAR_DAY[31] = {")
    days = []
    for d in range(1, 31):
        if d <= 10:
            name = "初" + "一二三四五六七八九十"[d - 1]
        elif d < 20:
            name = "十" + "一二三四五六七八九"[d - 11]
        elif d == 20:
            name = "二十"
        elif d < 30:
            name = "廿" + "一二三四五六七八九"[d - 21]
        else:
            name = "三十"
        days.append(f'"{name}"')
    for i in range(0, 30, 5):
        out.append("  " + ",".join(days[i:i + 5]) + ("," if i + 5 < 30 else ""))
    out.append("};")
    out.append("")

    OUT.write_text("\n".join(out), encoding="utf-8")
    print(f"已生成 {OUT.relative_to(HERE.parent)}：{len(table)} 年，"
          f"{len(table) * 5} 字节数据")
    for r in table[:3]:
        print(f"  {r['year']}: 正月初一 = {(EPOCH + timedelta(days=r['start']))}, "
              f"闰{r['leap'] if r['leap'] else '无'}, 月长 {r['lens']}")


if __name__ == "__main__":
    main()
