#!/usr/bin/env python3
"""Rasterise the OFL source fonts into 1-bit bitmap fonts for XType.

Usage: .tools/venv/bin/python tools/fontgen.py [--preview out.png]

E-paper fast refresh is black/white only, so glyphs are rendered with
FreeType's monochrome hinter rather than anti-aliased. Output goes to
lib/xcore/src/fonts/ as C++ sources plus lib/xcore/include/xcore/FontData.h.
"""
import argparse
import ctypes
import sys
from pathlib import Path

import freetype

ROOT = Path(__file__).resolve().parent.parent
FONT_DIR = ROOT / "tools" / "fonts"
OUT_SRC = ROOT / "lib" / "xcore" / "src" / "fonts"
OUT_HDR = ROOT / "lib" / "xcore" / "include" / "xcore" / "FontData.h"

# Pixel sizes. Body sizes XS..XXL are the first six; the two larger sizes exist
# only so rendered headings can step up from the XXL body size.
SIZES = [20, 24, 28, 33, 39, 46, 54, 64]
BODY_SIZES = SIZES[:6]
MONO_SCALE = 0.86  # JetBrains Mono runs wide; shrink so code matches body text

# family -> style -> (file, weight, (embolden_x_frac, embolden_y_frac)). Weight only matters for variable fonts.
# The regular and italic faces are a little lighter than the fonts' own regular (Literata at 360 rather than
# 400; Atkinson with half the thickening it had): about 7% less ink on the page. The bold faces are unchanged.
FAMILIES = {
    "serif": {
        "regular": ("Literata.ttf", 360, (0.0, 0.0)),
        "bold": ("Literata.ttf", 700, (0.0, 0.0)),
        "italic": ("Literata-Italic.ttf", 360, (0.0, 0.0)),
        "bolditalic": ("Literata-Italic.ttf", 700, (0.0, 0.0)),
    },
    "sans": {
        "regular": ("AtkinsonHyperlegible-Regular.ttf", 400, (0.011, 0.007)),
        "bold": ("AtkinsonHyperlegible-Bold.ttf", 700, (0.025, 0.016)),
        "italic": ("AtkinsonHyperlegible-Italic.ttf", 400, (0.011, 0.007)),
        "bolditalic": ("AtkinsonHyperlegible-BoldItalic.ttf", 700, (0.025, 0.016)),
    },
}
FAMILY_LABELS = {"serif": "Serif", "sans": "Sans"}
# Menus, bars and dialogs use their own regular face, at the fonts' full regular weight: only the text of a
# note is lightened. family -> (file, weight, embolden), at the two sizes the UI uses.
UI_FACES = {
    "serif": ("Literata.ttf", 400, (0.0, 0.0)),
    "sans": ("AtkinsonHyperlegible-Regular.ttf", 400, (0.022, 0.014)),
}
UI_SIZES = SIZES[:2]
STYLE_ORDER = ["regular", "bold", "italic", "bolditalic"]  # matches xcore::Face
MONO = ("JetBrainsMono.ttf", 400)
# The wordmark on the sleep screen: only its own letters, at a size no text uses.
LOGO = ("AtkinsonHyperlegible-Bold.ttf", 700, 116, "XType")

CODEPOINTS = (
    list(range(0x20, 0x7F))
    + list(range(0xA0, 0x100))
    + [0x2013, 0x2014, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2026, 0x20AC, 0x2192, 0x2122]
)
REPLACEMENT = 0xFFFD


def load_face(filename, weight, px):
    face = freetype.Face(str(FONT_DIR / filename))
    try:
        info = face.get_variation_info()
        coords = []
        for axis in info.axes:
            tag = axis.tag
            if tag == "wght":
                coords.append(float(weight))
            elif tag == "opsz":
                # Optical size in points; the panel is ~217 ppi.
                coords.append(max(axis.minimum, min(axis.maximum, px * 72.0 / 217.0)))
            else:
                coords.append(axis.default)
        face.set_var_design_coords(coords)
    except Exception:  # static font: nothing to set
        pass
    face.set_pixel_sizes(0, px)
    return face


def render_font(filename, weight, px, codepoints=None, embolden=(0.0, 0.0)):
    face = load_face(filename, weight, px)
    embolden_x, embolden_y = embolden
    do_embolden = embolden_x > 0.0 or embolden_y > 0.0
    xs = int(round(px * embolden_x * 64))
    ys = int(round(px * embolden_y * 64))
    flags = freetype.FT_LOAD_TARGET_MONO if do_embolden else (freetype.FT_LOAD_RENDER | freetype.FT_LOAD_TARGET_MONO)
    glyphs = []
    missing = []
    for cp in (CODEPOINTS if codepoints is None else codepoints):
        if face.get_char_index(cp) == 0:
            missing.append(cp)
            continue
        face.load_char(cp, flags)
        if do_embolden:
            slot = face.glyph._FT_GlyphSlot
            if slot.contents.outline.n_points > 0:
                freetype.raw.FT_Outline_EmboldenXY(ctypes.byref(slot.contents.outline), xs, ys)
                slot.contents.advance.x += xs
            freetype.raw.FT_Render_Glyph(slot, freetype.FT_RENDER_MODE_MONO)
        g = face.glyph
        bm = g.bitmap
        rows = []
        for y in range(bm.rows):
            start = y * bm.pitch
            rows.append(bytes(bm.buffer[start:start + (bm.width + 7) // 8]))
        glyphs.append({
            "cp": cp, "w": bm.width, "h": bm.rows, "left": g.bitmap_left, "top": g.bitmap_top,
            "adv": (g.advance.x + 32) >> 6, "rows": rows,
        })
    m = face.size
    ascent = (m.ascender + 63) >> 6
    descent = (-m.descender + 63) >> 6
    # Replacement glyph: a hollow box the size of a capital letter.
    cap_h = next((g["top"] for g in glyphs if g["cp"] == ord("H")), ascent)
    bw = max(6, px // 2)
    row_bytes = (bw + 7) // 8
    box = []
    for y in range(cap_h):
        bits = [1 if (y in (0, cap_h - 1) or x in (0, bw - 1)) else 0 for x in range(bw)]
        b = bytearray(row_bytes)
        for x, bit in enumerate(bits):
            if bit:
                b[x // 8] |= 0x80 >> (x % 8)
        box.append(bytes(b))
    glyphs.append({"cp": REPLACEMENT, "w": bw, "h": cap_h, "left": 1, "top": cap_h, "adv": bw + 2, "rows": box})
    glyphs.sort(key=lambda g: g["cp"])
    return {"px": px, "ascent": ascent, "descent": descent, "glyphs": glyphs, "missing": missing}


def emit_font(name, font):
    bitmap = bytearray()
    lines = []
    for g in font["glyphs"]:
        off = len(bitmap)
        for r in g["rows"]:
            bitmap.extend(r)
        for field, lo, hi in (("w", 0, 255), ("h", 0, 255), ("left", -128, 127), ("top", -128, 127), ("adv", 0, 255)):
            if not lo <= g[field] <= hi:
                raise ValueError(f"{name} U+{g['cp']:04X}: {field}={g[field]} out of range")
        lines.append(f"  {{0x{g['cp']:04X}, {off}, {g['w']}, {g['h']}, {g['left']}, {g['top']}, {g['adv']}}},")
    src = [
        "// Generated by tools/fontgen.py. Do not edit.",
        '#include "xcore/Font.h"',
        "namespace xcore {",
        f"static const uint8_t kBitmap_{name}[] = {{",
    ]
    for i in range(0, len(bitmap), 24):
        src.append("  " + ",".join(str(b) for b in bitmap[i:i + 24]) + ",")
    src += ["};", f"static const Glyph kGlyphs_{name}[] = {{"] + lines + ["};"]
    line_h = font["ascent"] + font["descent"]
    src.append(
        f"extern const Font kFont_{name} = {{kBitmap_{name}, kGlyphs_{name}, {len(font['glyphs'])}, "
        f"{font['px']}, {font['ascent']}, {font['descent']}, {line_h}}};"
    )
    src.append("}  // namespace xcore")
    (OUT_SRC / f"font_{name}.cpp").write_text("\n".join(src) + "\n")
    return len(bitmap) + 8 * len(font["glyphs"])


def preview(fonts, path):
    from PIL import Image

    sample = "The quick brown fox jumps — over “lazy” dogs. 0123456789 # *md* é ü"
    names = [n for n in fonts if n.startswith("sans_") and n.endswith(("_20", "_28", "_39"))]
    height = sum(fonts[n]["ascent"] + fonts[n]["descent"] + 6 for n in names) + 10
    img = Image.new("1", (800, height), 1)
    px = img.load()
    y = 5
    for n in names:
        f = fonts[n]
        table = {g["cp"]: g for g in f["glyphs"]}
        x = 6
        base = y + f["ascent"]
        for ch in sample:
            g = table.get(ord(ch), table[REPLACEMENT])
            for ry, row in enumerate(g["rows"]):
                for rx in range(g["w"]):
                    if row[rx // 8] & (0x80 >> (rx % 8)):
                        xx, yy = x + g["left"] + rx, base - g["top"] + ry
                        if 0 <= xx < 800 and 0 <= yy < height:
                            px[xx, yy] = 0
            x += g["adv"]
        y += f["ascent"] + f["descent"] + 6
    img.save(path)
    print(f"preview: {path} ({', '.join(names)})")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--preview")
    args = ap.parse_args()

    OUT_SRC.mkdir(parents=True, exist_ok=True)
    OUT_HDR.parent.mkdir(parents=True, exist_ok=True)
    for old in OUT_SRC.glob("font_*.cpp"):
        old.unlink()

    def font_name(family, style, px):
        # Serif keeps the short names (regular_28, ...); other families are prefixed.
        return f"{style}_{px}" if family == "serif" else f"{family}_{style}_{px}"

    fonts = {}
    for family, styles in FAMILIES.items():
        for style in STYLE_ORDER:
            filename, weight, embolden = styles[style]
            for px in SIZES:
                fonts[font_name(family, style, px)] = render_font(filename, weight, px, embolden=embolden)
    def ui_name(family, px):
        return f"ui_{px}" if family == "serif" else f"{family}_ui_{px}"

    for family, (filename, weight, embolden) in UI_FACES.items():
        for px in UI_SIZES:
            fonts[ui_name(family, px)] = render_font(filename, weight, px, embolden=embolden)
    for px in BODY_SIZES:
        fonts[f"mono_{px}"] = render_font(MONO[0], MONO[1], round(px * MONO_SCALE))
    fonts["logo"] = render_font(LOGO[0], LOGO[1], LOGO[2], sorted(set(map(ord, LOGO[3]))))

    total = 0
    for name, font in fonts.items():
        total += emit_font(name, font)
        if font["missing"]:
            print(f"{name}: missing {['U+%04X' % c for c in font['missing']]}")

    hdr = [
        "// Generated by tools/fontgen.py. Do not edit.",
        "#pragma once",
        '#include "xcore/Font.h"',
        "namespace xcore {",
        f"inline constexpr int kNumSizes = {len(SIZES)};      // sizes available per style",
        f"inline constexpr int kNumBodySizes = {len(BODY_SIZES)};  // XS..XXL",
        "inline constexpr int kSizePx[kNumSizes] = {" + ", ".join(map(str, SIZES)) + "};",
    ]
    for name in fonts:
        hdr.append(f"extern const Font kFont_{name};")
    hdr.append(f"inline constexpr int kNumFamilies = {len(FAMILIES)};")
    hdr.append("inline const char* const kFamilyNames[kNumFamilies] = {"
               + ", ".join(f'"{FAMILY_LABELS[f]}"' for f in FAMILIES) + "};")
    hdr.append("// [family][face][size]; faces in the order of xcore::Face.")
    hdr.append("inline const Font* const kFamilyFonts[kNumFamilies][4][kNumSizes] = {")
    for family in FAMILIES:
        hdr.append("    {")
        for style in STYLE_ORDER:
            hdr.append("        {" + ", ".join(f"&kFont_{font_name(family, style, px)}" for px in SIZES) + "},")
        hdr.append("    },")
    hdr.append("};")
    hdr.append(f"inline constexpr int kNumUiSizes = {len(UI_SIZES)};")
    hdr.append("// [family][size]: the regular face of menus, bars and dialogs.")
    hdr.append("inline const Font* const kUiFonts[kNumFamilies][kNumUiSizes] = {")
    for family in FAMILIES:
        hdr.append("    {" + ", ".join(f"&kFont_{ui_name(family, px)}" for px in UI_SIZES) + "},")
    hdr.append("};")
    hdr.append("inline const Font* const kMonoFonts[kNumBodySizes] = {"
               + ", ".join(f"&kFont_mono_{px}" for px in BODY_SIZES) + "};")
    hdr.append("}  // namespace xcore")
    OUT_HDR.write_text("\n".join(hdr) + "\n")
    print(f"{len(fonts)} fonts, {total / 1024:.0f} KB of glyph data")

    if args.preview:
        preview(fonts, args.preview)


if __name__ == "__main__":
    main()
