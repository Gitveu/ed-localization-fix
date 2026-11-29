#!/usr/bin/env python3
"""
Builds ed_custom_fonts.gfx (Scaleform CFX v27) combining Elite Dangerous's
original English fonts (Telegrama Render, Euro Caps, Sintony, Sintony Bold)
from fonts_roman.gfx with full Cyrillic glyphs compiled from open-source TTFs
(Jura / Play) into native SWF DefineFont3 (Tag 75) vector shapes.

Usage:
    python build_custom_font_gfx.py [out_gfx]
"""

import os
import struct
import sys
import zlib
from fontTools.ttLib import TTFont
from fontTools.varLib.instancer import instantiateVariableFont


SWF_EM = 20480  # DefineFont3 standard EM square (20 * 1024 twips)

# Full Cyrillic + Russian typography codepoints to inject
CYRILLIC_CPS = (
    [0x0401, 0x0451]                        # Ё, ё
    + list(range(0x0410, 0x0450))           # А..Я, а..я
    + [0x2116, 0x00AB, 0x00BB, 0x2013, 0x2014, 0x2026, 0x00A0]  # № « » – — … NBSP
)


class BitWriter:
    def __init__(self):
        self.buf = bytearray()
        self.cur = 0
        self.nbits = 0

    def write_ub(self, val: int, n: int):
        if n == 0:
            return
        for i in range(n - 1, -1, -1):
            self.cur = (self.cur << 1) | ((val >> i) & 1)
            self.nbits += 1
            if self.nbits == 8:
                self.buf.append(self.cur)
                self.cur = 0
                self.nbits = 0

    def write_sb(self, val: int, n: int):
        if n == 0:
            return
        if val < 0:
            val = (1 << n) + val
        self.write_ub(val, n)

    def align(self):
        if self.nbits > 0:
            self.buf.append(self.cur << (8 - self.nbits))
            self.cur = 0
            self.nbits = 0

    def to_bytes(self) -> bytes:
        self.align()
        return bytes(self.buf)


def sb_bits(*vals: int) -> int:
    m = 0
    for v in vals:
        if v == 0:
            b = 1
        elif v > 0:
            b = v.bit_length() + 1
        else:
            b = (-v - 1).bit_length() + 1
        if b > m:
            m = b
    return m


def encode_swf_rect(xmin: int, xmax: int, ymin: int, ymax: int) -> bytes:
    nb = max(1, sb_bits(xmin, xmax, ymin, ymax))
    bw = BitWriter()
    bw.write_ub(nb, 5)
    bw.write_sb(xmin, nb)
    bw.write_sb(xmax, nb)
    bw.write_sb(ymin, nb)
    bw.write_sb(ymax, nb)
    return bw.to_bytes()


def ttf_glyph_to_swf_shape(tt: TTFont, glyph_name: str, scale_x: float, scale_y: float, x_offset: float = 0.0):
    """
    Converts a TrueType glyph (glyf table, quadratic Beziers) into SWF DefineFont3
    SHAPE bytes + (xmin, xmax, ymin, ymax) bounds in SWF twips (Y down).
    """
    glyf_table = tt["glyf"]
    g = glyf_table[glyph_name]
    coords, end_pts, flags = g.getCoordinates(glyf_table)

    bw = BitWriter()
    # NumFillBits = 1, NumLineBits = 0
    bw.write_ub(1, 4)
    bw.write_ub(0, 4)

    if len(coords) == 0 or len(end_pts) == 0:
        # Empty glyph (e.g., space): just EndShapeRecord (6 zero bits)
        bw.write_ub(0, 6)
        return bw.to_bytes(), (0, 0, 0, 0)

    def to_swf(pt):
        return (int(round(pt[0] * scale_x + x_offset)), int(round(-pt[1] * scale_y)))

    xmin = ymin = 10**9
    xmax = ymax = -10**9

    def track(x, y):
        nonlocal xmin, xmax, ymin, ymax
        if x < xmin: xmin = x
        if x > xmax: xmax = x
        if y < ymin: ymin = y
        if y > ymax: ymax = y

    cur_x, cur_y = 0, 0
    first_contour = True
    start_idx = 0

    for end_idx in end_pts:
        pts = [(coords[i][0], coords[i][1], bool(flags[i] & 1)) for i in range(start_idx, end_idx + 1)]
        start_idx = end_idx + 1
        n = len(pts)
        if n < 2:
            continue

        # Build sequence of on-curve / off-curve segments with implied midpoints
        # Find starting on-curve point
        if pts[0][2]:
            p0 = to_swf(pts[0])
            seq = pts[1:] + [pts[0]]
        elif pts[-1][2]:
            p0 = to_swf(pts[-1])
            seq = pts
        else:
            mid = ((pts[-1][0] + pts[0][0]) * 0.5, (pts[-1][1] + pts[0][1]) * 0.5)
            p0 = to_swf(mid)
            seq = pts + [(mid[0], mid[1], True)]

        # StyleChangeRecord: MoveTo p0 (+ StateFillStyle0 = 1 on first contour)
        bw.write_ub(0, 1)  # TypeFlag = 0 (non-edge)
        bw.write_ub(0, 1)  # StateNewStyles
        bw.write_ub(0, 1)  # StateLineStyle
        bw.write_ub(0, 1)  # StateFillStyle1
        bw.write_ub(1 if first_contour else 0, 1)  # StateFillStyle0
        bw.write_ub(1, 1)  # StateMoveTo

        mb = max(1, sb_bits(p0[0], p0[1]))
        bw.write_ub(mb, 5)
        bw.write_sb(p0[0], mb)
        bw.write_sb(p0[1], mb)
        if first_contour:
            bw.write_ub(1, 1)  # FillStyle0 = 1
            first_contour = False

        cur_x, cur_y = p0
        track(cur_x, cur_y)

        i = 0
        while i < len(seq):
            x, y, on = seq[i]
            if on:
                nx, ny = to_swf((x, y))
                dx, dy = nx - cur_x, ny - cur_y
                if dx != 0 or dy != 0:
                    nb = max(2, sb_bits(dx, dy))
                    bw.write_ub(1, 1)  # TypeFlag = 1 (edge)
                    bw.write_ub(1, 1)  # StraightFlag = 1
                    bw.write_ub(nb - 2, 4)
                    bw.write_ub(1, 1)  # GeneralLineFlag = 1
                    bw.write_sb(dx, nb)
                    bw.write_sb(dy, nb)
                    cur_x, cur_y = nx, ny
                    track(cur_x, cur_y)
                i += 1
            else:
                cx, cy = to_swf((x, y))
                if i + 1 < len(seq) and seq[i + 1][2]:
                    ax, ay = to_swf((seq[i + 1][0], seq[i + 1][1]))
                    i += 2
                else:
                    # Two consecutive off-curve points -> implied on-curve midpoint
                    nx_raw, ny_raw, _ = seq[i + 1] if (i + 1 < len(seq)) else seq[0]
                    ax, ay = to_swf(((x + nx_raw) * 0.5, (y + ny_raw) * 0.5))
                    i += 1
                cdx, cdy = cx - cur_x, cy - cur_y
                adx, ady = ax - cx, ay - cy
                nb = max(2, sb_bits(cdx, cdy, adx, ady))
                bw.write_ub(1, 1)  # TypeFlag = 1 (edge)
                bw.write_ub(0, 1)  # StraightFlag = 0 (curved)
                bw.write_ub(nb - 2, 4)
                bw.write_sb(cdx, nb)
                bw.write_sb(cdy, nb)
                bw.write_sb(adx, nb)
                bw.write_sb(ady, nb)
                cur_x, cur_y = ax, ay
                track(cx, cy)
                track(cur_x, cur_y)

    # EndShapeRecord
    bw.write_ub(0, 6)
    if xmin > xmax:
        xmin = xmax = ymin = ymax = 0
    return bw.to_bytes(), (xmin, xmax, ymin, ymax)


def parse_define_font3(tag_data: bytes):
    """Parses an existing DefineFont3 tag into a mutable dict."""
    fid = struct.unpack_from("<H", tag_data, 0)[0]
    flags = tag_data[2]
    lang = tag_data[3]
    nlen = tag_data[4]
    fname = tag_data[5:5 + nlen].decode("utf-8", "ignore").rstrip("\x00")
    p0 = 5 + nlen
    num = struct.unpack_from("<H", tag_data, p0)[0]
    p0 += 2

    wide_off = bool(flags & 0x08)
    wide_cod = bool(flags & 0x04)
    has_layout = bool(flags & 0x80)
    off_fmt = "<I" if wide_off else "<H"
    off_sz = 4 if wide_off else 2

    offsets = [struct.unpack_from(off_fmt, tag_data, p0 + i * off_sz)[0] for i in range(num)]
    code_tbl_off = struct.unpack_from(off_fmt, tag_data, p0 + num * off_sz)[0]

    shapes = []
    for i in range(num):
        s0 = p0 + offsets[i]
        s1 = p0 + (offsets[i + 1] if i + 1 < num else code_tbl_off)
        shapes.append(tag_data[s0:s1])

    cp_start = p0 + code_tbl_off
    cp_fmt = "<H" if wide_cod else "B"
    cp_sz = 2 if wide_cod else 1
    codes = [struct.unpack_from(cp_fmt, tag_data, cp_start + i * cp_sz)[0] for i in range(num)]

    lay_pos = cp_start + num * cp_sz
    ascent = descent = leading = 0
    advances = [0] * num
    bounds_raw = [b""] * num
    if has_layout:
        ascent, descent, leading = struct.unpack_from("<hhh", tag_data, lay_pos)
        lay_pos += 6
        advances = [struct.unpack_from("<h", tag_data, lay_pos + i * 2)[0] for i in range(num)]
        lay_pos += num * 2
        # Parse variable-bit-length RECTs
        for i in range(num):
            nb = tag_data[lay_pos] >> 3
            rlen = (5 + 4 * nb + 7) // 8
            bounds_raw[i] = tag_data[lay_pos:lay_pos + rlen]
            lay_pos += rlen

    glyphs = {}
    for i, cp in enumerate(codes):
        glyphs[cp] = (shapes[i], advances[i], bounds_raw[i])

    return {
        "id": fid,
        "flags": flags,
        "lang": lang,
        "name": fname,
        "ascent": ascent,
        "descent": descent,
        "leading": leading,
        "glyphs": glyphs,
    }


def serialize_define_font3(font: dict) -> bytes:
    """Serializes a DefineFont3 dict back into SWF Tag 75 payload."""
    cps = sorted(font["glyphs"].keys())
    num = len(cps)
    shapes = [font["glyphs"][cp][0] for cp in cps]
    advs = [font["glyphs"][cp][1] for cp in cps]
    bounds = [font["glyphs"][cp][2] for cp in cps]

    # Always use WideOffsets (0x08), WideCodes (0x04), HasLayout (0x80)
    flags = (font["flags"] & 0x03) | 0x80 | 0x08 | 0x04
    name_bytes = font["name"].encode("utf-8") + b"\x00"

    out = bytearray()
    out += struct.pack("<HBBB", font["id"], flags, font["lang"], len(name_bytes))
    out += name_bytes
    out += struct.pack("<H", num)

    # WideOffsets (uint32 * (num + 1)) relative to start of OffsetTable
    table_bytes = (num + 1) * 4
    cur_off = table_bytes
    for s in shapes:
        out += struct.pack("<I", cur_off)
        cur_off += len(s)
    out += struct.pack("<I", cur_off)  # CodeTableOffset

    for s in shapes:
        out += s

    # WideCodes (uint16 * num)
    for cp in cps:
        out += struct.pack("<H", cp)

    # Layout
    out += struct.pack("<hhh", font["ascent"], font["descent"], font["leading"])
    for a in advs:
        out += struct.pack("<h", max(-32768, min(32767, a)))
    for b in bounds:
        out += b
    out += struct.pack("<H", 0)  # KerningCount = 0
    return bytes(out)


def inject_cyrillic_from_ttf(font: dict, tt: TTFont, scale_mult: float = 1.0,
                             mono_advance: int = 0, uppercase_only: bool = False,
                             replace_existing_cyrillic: bool = True,
                             scale_x_mult: float = 0.0):
    cmap = tt.getBestCmap()
    hmtx = tt["hmtx"]
    upm = tt["head"].unitsPerEm
    base_scale_y = (SWF_EM / float(upm)) * scale_mult
    base_scale_x = (SWF_EM / float(upm)) * (scale_x_mult if scale_x_mult > 0.0 else scale_mult)

    injected = 0
    for cp in CYRILLIC_CPS:
        if not replace_existing_cyrillic and cp in font["glyphs"]:
            continue
        src_cp = cp
        if uppercase_only:
            ch = chr(cp).upper()
            src_cp = ord(ch)
        gname = cmap.get(src_cp)
        if not gname:
            continue
        raw_adv, _ = hmtx[gname]
        adv = int(round(raw_adv * base_scale_x))
        x_off = 0.0
        scale_x = base_scale_x
        if mono_advance > 0:
            if adv > mono_advance:
                scale_x = base_scale_x * (mono_advance / float(adv))
                adv = mono_advance
            else:
                x_off = (mono_advance - adv) * 0.5
                adv = mono_advance
        shape_bytes, (xmin, xmax, ymin, ymax) = ttf_glyph_to_swf_shape(tt, gname, scale_x, base_scale_y, x_off)
        rect_bytes = encode_swf_rect(xmin, xmax, ymin, ymax)
        font["glyphs"][cp] = (shape_bytes, adv, rect_bytes)
        injected += 1
    return injected


def make_swf_tag(tag_type: int, payload: bytes) -> bytes:
    n = len(payload)
    if n < 0x3F:
        return struct.pack("<H", (tag_type << 6) | n) + payload
    return struct.pack("<HI", (tag_type << 6) | 0x3F, n) + payload


def main():
    root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    roman_path = os.path.join(root, "fonts", "fonts_roman.gfx")
    ttf_dir = os.path.join(root, "fonts", "ttf")
    out_path = sys.argv[1] if len(sys.argv) > 1 else os.path.join(root, "cyrillic-hook", "ed_custom_fonts.gfx")

    raw = open(roman_path, "rb").read()
    body = zlib.decompress(raw[8:])
    nbits = body[0] >> 3
    hdr_end = ((5 + 4 * nbits + 7) // 8) + 4
    swf_header = body[:hdr_end]

    # Extract original DefineFont3 tags & header/AS3 tags from fonts_roman.gfx
    orig_fonts = {}
    header_tags = []
    do_abc_payload = None
    symbol_class_payload = None

    pos = hdr_end
    while pos + 2 <= len(body):
        tc = struct.unpack_from("<H", body, pos)[0]
        pos += 2
        tag = tc >> 6
        length = tc & 0x3F
        if length == 0x3F:
            length = struct.unpack_from("<I", body, pos)[0]
            pos += 4
        payload = body[pos:pos + length]
        pos += length
        if tag == 0:
            break
        if tag == 75:
            f = parse_define_font3(payload)
            orig_fonts[f["id"]] = f
        elif tag == 82:
            do_abc_payload = payload
        elif tag == 76:
            symbol_class_payload = payload
        elif tag in (1000, 69, 9, 86):
            # ExporterInfo, FileAttributes, SetBackgroundColor, DefineSceneAndFrameLabelData
            header_tags.append((tag, payload))

    # Load open-source Cyrillic TTFs
    play_reg = TTFont(os.path.join(ttf_dir, "Play-Regular.ttf"))
    play_bold = TTFont(os.path.join(ttf_dir, "Play-Bold.ttf"))
    jura_vf = TTFont(os.path.join(ttf_dir, "Jura-VF.ttf"))
    jura_tele = instantiateVariableFont(jura_vf, {"wght": 520})
    jura_euro = instantiateVariableFont(jura_vf, {"wght": 580})

    # 1. Telegrama Render (id=1): keep 100% original Latin/digits + inject Jura Medium Cyrillic (mono 13660)
    f_tele = orig_fonts[1]
    n1 = inject_cyrillic_from_ttf(f_tele, jura_tele, scale_mult=1.08, mono_advance=13660, uppercase_only=False)
    print(f"Telegrama Render: {len(f_tele['glyphs'])} glyphs (+{n1} Cyrillic from Jura wght=520)")

    # 2. Euro Caps (id=2): keep original Latin/digits + inject Jura wght=580 uppercase Cyrillic
    #    Exact cap-height match (11700), compact width (0.83) so RU tabs/headers never clip!
    f_euro = orig_fonts[2]
    n2 = inject_cyrillic_from_ttf(f_euro, jura_euro, scale_mult=0.86, scale_x_mult=0.83, mono_advance=0, uppercase_only=True)
    print(f"Euro Caps:        {len(f_euro['glyphs'])} glyphs (+{n2} Cyrillic from Jura wght=580 uppercase)")

    # 3. Sintony Bold (id=3): keep original Latin/digits + inject Play Bold Cyrillic
    f_sbold = orig_fonts[3]
    n3 = inject_cyrillic_from_ttf(f_sbold, play_bold, scale_mult=0.94, mono_advance=0, uppercase_only=False)
    print(f"Sintony Bold:     {len(f_sbold['glyphs'])} glyphs (+{n3} Cyrillic from Play Bold)")

    # 4. Sintony (id=4): keep original Latin/digits + inject Play Regular Cyrillic
    f_sint = orig_fonts[4]
    n4 = inject_cyrillic_from_ttf(f_sint, play_reg, scale_mult=0.96, mono_advance=0, uppercase_only=False)
    print(f"Sintony:          {len(f_sint['glyphs'])} glyphs (+{n4} Cyrillic from Play Regular)")

    # 5. Hypatia Sans Pro (id=5): clone of Sintony (Play Regular) as safe fallback for any movie requesting Hypatia
    f_hyp = {
        "id": 5,
        "flags": f_sint["flags"],
        "lang": f_sint["lang"],
        "name": "Hypatia Sans Pro",
        "ascent": f_sint["ascent"],
        "descent": f_sint["descent"],
        "leading": f_sint["leading"],
        "glyphs": dict(f_sint["glyphs"]),
    }

    # Build uncompressed SWF body (exact same Frame 1 layout as fonts_roman.gfx:
    # header tags -> DefineFont3 (id 1..5) -> DoABC -> SymbolClass -> ShowFrame -> End)
    out_body = bytearray(swf_header)
    for t, p in header_tags:
        out_body += make_swf_tag(t, p)

    for f in (f_tele, f_euro, f_sbold, f_sint, f_hyp):
        out_body += make_swf_tag(75, serialize_define_font3(f))

    if do_abc_payload is not None:
        out_body += make_swf_tag(82, do_abc_payload)

    # Preserve original SymbolClass (Tag 76):
    # [(4, '$ParagraphFont'), (3, '$BoldParagraphFont'), (2, '$TitleFont'), (1, '$NumeralFont')]
    if symbol_class_payload is not None:
        out_body += make_swf_tag(76, symbol_class_payload)

    # Single ShowFrame (Tag 1) + End (Tag 0)
    out_body += struct.pack("<HH", (1 << 6) | 0, 0)

    # Wrap in Scaleform CFX v27 header (8 bytes + zlib stream)
    uncomp_size = len(out_body) + 8
    comp = zlib.compress(bytes(out_body), level=6)
    cfx = b"CFX" + bytes([27]) + struct.pack("<I", uncomp_size) + comp

    with open(out_path, "wb") as fp:
        fp.write(cfx)
    print(f"Wrote {out_path} ({len(cfx):,} bytes CFX -> {uncomp_size:,} bytes SWF)")


if __name__ == "__main__":
    main()
