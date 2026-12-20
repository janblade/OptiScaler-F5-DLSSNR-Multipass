#!/usr/bin/env python3
"""Write OptiScaler/menu/i18n_strings.inc from translations/zh-strings.json.

The JSON is one object: English key -> Simplified Chinese. The table is written sorted, as
{ "English", u8"Chinese" } rows and UTF-8 with BOM (MSVC decodes the u8 literals the same way).
Run from the repository root:  python tools/make_i18n_table.py [--force]
--force writes the table although rows have problems (they are still listed).
Exit code 1 when an entry loses or changes a printf conversion (same grammar as SameConversions in
i18n_tr.h), a {} placeholder or a "##widget-id" suffix. English with an odd % is only a warning.
"""
from __future__ import annotations

import json
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
SOURCE = ROOT / "translations" / "zh-strings.json"
TABLE = ROOT / "OptiScaler" / "menu" / "i18n_strings.inc"

# Mirrors NextPrintfConversion in OptiScaler/menu/i18n_tr.h (MSVC runtime grammar):
# %[flags][width][.precision][length]type. Keep the two in step; tests/i18n_table_conversions.cpp
# checks the generated table with the C++ one.
_LENGTHS = [("I32", 1), ("I64", 2), ("hh", 3), ("ll", 4), ("h", 5), ("l", 6), ("L", 7), ("w", 8),
            ("z", 9), ("j", 10), ("t", 11), ("I", 12)]
_TYPES = "cCdiouxXeEfFgGaAnpsSZ"
INVALID = 0x80000000


def scan(text: str) -> list[tuple[int, bool]]:
    """Packed tokens: type<<16 | length<<8 | stars, or INVALID|next char for a stray '%'."""
    data = text.encode("utf-8")
    out: list[tuple[int, bool]] = []
    p = 0
    n = len(data)

    def at(i: int) -> int:
        return data[i] if i < n else 0

    while p < n:
        if data[p] != 0x25:
            p += 1
            continue
        p += 1
        if at(p) == 0x25:
            p += 1
            continue
        q = p
        flag_end = p
        while at(q) in b"-+ #0" and at(q) != 0:
            q += 1
        flag_end = q
        stars = 0
        if at(q) == 0x2A:
            stars += 1
            q += 1
        else:
            while 0x30 <= at(q) <= 0x39:
                q += 1
        if at(q) == 0x2E:
            q += 1
            if at(q) == 0x2A:
                stars += 1
                q += 1
            else:
                while 0x30 <= at(q) <= 0x39:
                    q += 1
        length = 0
        for name, code in _LENGTHS:
            if data[q:q + len(name)] == name.encode():
                length = code
                q += len(name)
                break
        t = at(q)
        if t != 0 and chr(t) in _TYPES:
            # Prose: a non-empty run of only space flags and a letter right after the type, as in
            # "100% and", "about 90% of": a word continues, so it is text, not a conversion.
            nxt = at(q + 1)
            prose = flag_end > p and data[p:flag_end].strip(b" ") == b"" and (0x41 <= nxt <= 0x5A or 0x61 <= nxt <= 0x7A)
            out.append(((t << 16) | (length << 8) | stars, prose))
            p = q + 1
        else:
            out.append((INVALID | at(p), False))
            if at(p) != 0:
                p += 1
    return out


def conversions(text: str) -> list[int]:
    return [token for token, _prose in scan(text)]


def is_format_row(text: str) -> bool:
    """A row the runtime may use as a printf format: it has a conversion and none is prose."""
    tokens = scan(text)
    return bool(tokens) and all(not (t & INVALID) and not prose for t, prose in tokens)


BRACES_RE = re.compile(r"\{[^{}]*\}")


def brace_tokens(text: str) -> list[str]:
    return BRACES_RE.findall(text.replace("{{", "").replace("}}", ""))


def id_suffix(text: str) -> str:
    idx = text.find("##")
    return "" if idx < 0 else text[idx:]


def c_escape(text: str) -> str:
    out = []
    for ch in text:
        if ch == "\\":
            out.append("\\\\")
        elif ch == '"':
            out.append('\\"')
        elif ch == "\n":
            out.append("\\n")
        elif ch == "\r":
            out.append("\\r")
        elif ch == "\t":
            out.append("\\t")
        else:
            out.append(ch)
    return "".join(out)


def main() -> int:
    sys.stdout.reconfigure(encoding="utf-8")
    pairs: dict[str, str] = json.loads(SOURCE.read_text(encoding="utf-8"))
    problems = []
    warnings = []
    for en, zh in pairs.items():
        if not isinstance(zh, str) or not zh.strip():
            problems.append(f"empty translation: {en[:70]!r}")
            continue
        en_conv = conversions(en)
        if is_format_row(en):
            if conversions(zh) != en_conv:
                problems.append(f"printf conversions differ: {en[:70]!r} -> {zh[:70]!r}")
        elif conversions(zh) != en_conv:
            # English with an odd '%' ("about 90% of": "% o" parses as a conversion) is plain
            # text; the runtime lookup keeps the English line when such a row is used as a format.
            warnings.append(f"odd, prose or unmatched '%' (not a format row; runtime falls back to English): {en[:70]!r}")
        if brace_tokens(en) != brace_tokens(zh):
            problems.append(f"brace placeholders differ: {en[:70]!r} -> {zh[:70]!r}")
        suffix = id_suffix(en)
        if suffix and not zh.endswith(suffix):
            problems.append(f"widget id lost: {en[:70]!r} -> {zh[:70]!r}")
    for w in warnings:
        print("  warning:", w)
    force = "--force" in sys.argv[1:]
    if problems:
        print(f"PROBLEMS: {len(problems)}")
        for p in problems:
            print("  x", p)
        if not force:
            return 1
        print("--force: writing the table anyway")

    lines = [
        "// Generated from translations/zh-strings.json. Do not edit by hand.",
        "// Each entry: { English key as ImGui passes it, Simplified Chinese shown to the player }.",
        "// UTF-8 with BOM so MSVC decodes the u8 literals correctly.",
    ]
    for en, zh in sorted(pairs.items()):
        lines.append(f'    {{ "{c_escape(en)}", u8"{c_escape(zh)}" }},')
    TABLE.write_text("\n".join(lines) + "\n", encoding="utf-8-sig")
    print(f"table : {TABLE.relative_to(ROOT)} ({len(pairs)} entries)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
