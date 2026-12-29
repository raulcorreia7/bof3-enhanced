# /// script
# requires-python = ">=3.11"
# dependencies = ["fonttools==4.69.1", "freetype-py==2.5.1", "skia-pathops==0.9.2"]
# ///
"""Build both BOF3 Modern weights and, optionally, a private 4x dialogue pack.

uv run tools/modern_font.py OUTPUT_DIR [--sheet font.png]
Regenerate the embedded faces with uv run tools/modern_font.py third_party/fonts.
Only pass --sheet with a private output directory outside the repository.
For Enhanced builds that scan PK4, copy modern-font.zip to mods/modern-font.pk4.
"""

import argparse
import io
import struct
import sys
import unicodedata
import zipfile
import zlib
from pathlib import Path

import freetype
import pathops
from fontTools.fontBuilder import FontBuilder
from fontTools.pens.cu2quPen import Cu2QuPen
from fontTools.pens.ttGlyphPen import TTGlyphPen
from fontTools.svgLib.path import parse_path
from fontTools.ttLib import newTable
from fontTools.ttLib.tables._k_e_r_n import KernTable_format_0

sys.path.insert(0, str(Path(__file__).resolve().parent))
from media import parse_png  # noqa: E402

# Hand-drawn stroke masters in tenths of a dialogue texel, y down. The narrow
# shoulders, barred I, high M vertex, upright W and double-loop g follow the
# 8x12 alphabet. Keeping the center lines avoids tracing the baked shadow.
STROKES = {
    "A": "M5 110L33 6H37L65 110M13 78H57",
    "B": "M6 110V6H35Q61 6 61 30Q61 55 35 55H6M35 55Q65 55 65 80Q65 104 36 104H6",
    "C": "M64 34Q61 5 36 5Q6 5 6 43V67Q6 105 36 105Q61 105 64 76",
    "D": "M6 110V6H30Q64 6 64 45V65Q64 104 30 104H6",
    "E": "M68 6H6V104H68M6 55H57",
    "F": "M6 110V6H68M6 55H55",
    "G": "M64 33Q61 5 36 5Q6 5 6 43V67Q6 105 36 105Q64 105 64 74V63H35",
    "H": "M6 0V110M64 0V110M6 55H64",
    "I": "M0 6H34M17 6V104M0 104H34",
    "J": "M59 0V78Q59 105 33 105Q6 105 6 76",
    "K": "M6 0V110M65 3L6 62M25 43L65 107",
    "L": "M6 0V104H67",
    "M": "M6 110V6H8L39 66L70 6H72V110",
    "N": "M6 110V6H8L62 104H64V0",
    "O": "M35 5Q6 5 6 43V67Q6 105 35 105Q64 105 64 67V43Q64 5 35 5Z",
    "P": "M6 110V6H36Q64 6 64 32Q64 58 36 58H6",
    "Q": "M35 5Q6 5 6 43V67Q6 105 35 105Q64 105 64 67V43Q64 5 35 5ZM36 76L69 113",
    "R": "M6 110V6H36Q64 6 64 32Q64 57 36 57H6M36 57L66 107",
    "S": "M62 31Q60 5 35 5Q8 5 8 29Q8 46 35 54Q64 62 64 81Q64 105 35 105Q7 105 5 78",
    "T": "M0 6H70M35 6V110",
    "U": "M6 0V71Q6 105 35 105Q64 105 64 71V0",
    "V": "M5 1L33 104H37L65 1",
    "W": "M6 0V104H8L40 42L72 104H74V0",
    "X": "M5 3L65 107M65 3L5 107",
    "Y": "M5 3L35 54L65 3M35 54V110",
    "Z": "M2 6H62V8L5 102V104H68",
    "a": "M8 53Q11 35 32 35Q54 35 54 57V110M54 66H30Q6 66 6 86Q6 105 27 105Q43 105 54 89",
    "b": "M6 0V110M6 50Q17 35 32 35Q57 35 57 70Q57 105 32 105Q17 105 6 91",
    "c": "M56 56Q51 35 31 35Q6 35 6 70Q6 105 31 105Q51 105 56 85",
    "d": "M57 0V110M57 50Q46 35 31 35Q6 35 6 70Q6 105 31 105Q46 105 57 91",
    "e": "M6 69H58Q58 35 32 35Q6 35 6 70Q6 105 33 105Q50 105 57 89",
    "f": "M20 110V26Q20 5 38 5H48M0 39H45",
    "g": "M30 35Q8 35 8 56Q8 76 30 76Q52 76 52 56Q52 35 30 35ZM42 38L62 33M18 73Q6 78 6 86Q6 94 22 94H41Q59 94 59 108Q59 124 31 124Q4 124 4 109Q4 101 15 94",
    "h": "M6 0V110M6 55Q17 35 35 35Q55 35 55 58V110",
    "i": "M6 31V110M6 2V16",
    "j": "M38 31V104Q38 124 20 124Q5 124 4 108M38 2V16",
    "k": "M6 0V110M54 32L6 79M25 60L57 107",
    "l": "M6 0V110",
    "m": "M6 30V110M6 51Q13 35 24 35Q40 35 40 56V110M40 51Q46 35 59 35Q74 35 74 56V110",
    "n": "M6 30V110M6 55Q17 35 35 35Q55 35 55 58V110",
    "o": "M33 35Q6 35 6 70Q6 105 33 105Q60 105 60 70Q60 35 33 35Z",
    "p": "M6 30V130M6 50Q17 35 32 35Q57 35 57 70Q57 105 32 105Q17 105 6 91",
    "q": "M57 30V130M57 50Q46 35 31 35Q6 35 6 70Q6 105 31 105Q46 105 57 91",
    "r": "M6 30V110M6 66Q19 35 43 35",
    "s": "M52 54Q50 35 29 35Q8 35 8 52Q8 64 29 69Q53 74 53 88Q53 105 30 105Q8 105 6 86",
    "t": "M0 36H50M22 9V87Q22 104 37 104H47",
    "u": "M6 30V82Q6 105 26 105Q44 105 55 85M55 30V110",
    "v": "M5 32L30 104H33L58 32",
    "w": "M5 31L17 104H19L40 48L61 104H63L75 31",
    "x": "M5 33L57 107M57 33L5 107",
    "y": "M6 30V68Q6 90 28 90Q44 90 55 73M55 30V91Q55 124 28 124H10",
    "z": "M1 36H53V38L5 102V104H58",
    "0": "M31 5Q6 5 6 35V75Q6 105 31 105Q56 105 56 75V35Q56 5 31 5Z",
    "1": "M3 26L26 6H28V110",
    "2": "M6 33Q8 5 32 5Q58 5 58 30Q58 43 44 58L6 102V104H64",
    "3": "M5 30Q7 5 31 5Q57 5 57 30Q57 54 31 54H25M31 54Q59 54 59 80Q59 105 31 105Q6 105 5 78",
    "4": "M48 110V6H46L5 73V75H65",
    "5": "M59 6H11L9 51Q19 44 32 44Q59 44 59 74Q59 105 32 105Q8 105 5 82",
    "6": "M55 26Q51 5 32 5Q6 5 6 42V74Q6 105 32 105Q58 105 58 75Q58 47 33 47Q17 47 6 65",
    "7": "M0 6H59V8L18 108",
    "8": "M32 54Q8 54 8 29Q8 5 32 5Q56 5 56 29Q56 54 32 54Q6 54 6 80Q6 105 32 105Q58 105 58 80Q58 54 32 54Z",
    "9": "M32 5Q6 5 6 34Q6 63 32 63Q58 63 58 34Q58 5 32 5ZM58 34Q58 67 21 107",
    "!": "M7 0V77M7 95V110",
    '"': "M6 0V30M30 0V30",
    "#": "M26 4L12 106M58 4L44 106M4 35H70M0 75H66",
    "$": "M60 34Q57 14 33 14Q8 14 8 34Q8 48 33 54Q60 60 60 76Q60 96 33 96Q8 96 6 76M33 -4V114",
    "%": "M5 108L70 2M17 6Q5 6 5 24Q5 42 17 42Q29 42 29 24Q29 6 17 6ZM58 68Q46 68 46 86Q46 104 58 104Q70 104 70 86Q70 68 58 68Z",
    "&": "M76 107L24 48Q13 35 13 24Q13 5 32 5Q50 5 50 23Q50 38 27 52Q6 65 6 82Q6 105 29 105Q60 105 68 55",
    "'": "M6 0V30",
    "(": "M32 -3Q6 18 6 55Q6 92 32 113",
    ")": "M4 -3Q30 18 30 55Q30 92 4 113",
    "*": "M30 3V60M5 17L55 46M5 46L55 17",
    "+": "M0 60H66M33 27V93",
    ",": "M14 92Q14 111 4 121",
    "-": "M0 65H55",
    ".": "M7 95V110",
    "/": "M4 112L54 -2",
    ":": "M7 36V51M7 95V110",
    ";": "M14 36V51M14 92Q14 111 4 121",
    "<": "M55 23L6 60L55 97",
    "=": "M0 43H60M0 77H60",
    ">": "M3 23L52 60L3 97",
    "?": "M6 31Q6 5 32 5Q56 5 56 28Q56 41 43 51Q29 61 29 77M29 95V110",
    "@": "M63 36V78Q63 86 72 86Q88 86 88 55Q88 6 48 6Q5 6 5 57Q5 110 50 110H68M63 49Q57 37 46 37Q28 37 28 62Q28 86 44 86Q55 86 63 72",
    "[": "M30 0H6V110H30",
    "\\": "M4 -2L54 112",
    "]": "M0 0H24V110H0",
    "^": "M5 38L32 5L59 38",
    "_": "M0 122H70",
    "`": "M4 1L24 20",
    "{": "M38 -2Q17 -2 17 21V36Q17 55 0 55Q17 55 17 74V89Q17 112 38 112",
    "|": "M6 -5V120",
    "}": "M0 -2Q21 -2 21 21V36Q21 55 38 55Q21 55 21 74V89Q21 112 0 112",
    "~": "M4 67Q14 47 33 60Q52 73 62 53",
    "¡": "M7 31V46M7 64V130",
    "¢": "M56 42Q50 22 32 22Q6 22 6 56Q6 90 32 90Q50 90 56 70M38 5L27 107",
    "£": "M63 28Q61 5 39 5Q15 5 15 29L19 74Q19 96 5 104H66M1 57H50",
    "¤": "M35 31Q10 31 10 56Q10 81 35 81Q60 81 60 56Q60 31 35 31ZM3 24L16 37M54 75L67 88M67 24L54 37M16 75L3 88",
    "¥": "M5 3L35 53L65 3M35 53V110M4 53H66M4 78H66",
    "¦": "M6 -5V44M6 69V120",
    "§": "M55 25Q52 5 30 5Q8 5 8 23Q8 36 30 44Q56 54 56 69Q56 81 42 88M19 39Q5 45 5 58Q5 72 30 82Q53 91 53 104Q53 122 30 122Q8 122 6 102",
    "¨": "M6 0V14M32 0V14",
    "©": "M52 5Q5 5 5 55Q5 105 52 105Q99 105 99 55Q99 5 52 5ZM72 44Q69 28 53 28Q33 28 33 55Q33 82 53 82Q69 82 72 66",
    "ª": "M7 18Q10 6 23 6Q39 6 39 21V56M39 28H23Q6 28 6 42Q6 55 20 55Q31 55 39 45M0 74H46",
    "«": "M30 32L6 62L30 92M61 32L37 62L61 92",
    "¬": "M0 48H58V81",
    "®": "M52 5Q5 5 5 55Q5 105 52 105Q99 105 99 55Q99 5 52 5ZM36 84V29H54Q70 29 70 43Q70 57 54 57H36M54 57L73 83",
    "¯": "M0 7H44",
    "°": "M21 5Q5 5 5 22Q5 39 21 39Q37 39 37 22Q37 5 21 5Z",
    "±": "M0 47H62M31 16V78M0 103H62",
    "´": "M4 20L24 1",
    "µ": "M6 30V130M6 79Q6 105 26 105Q44 105 55 85M55 30V110",
    "¶": "M41 110V6H29Q6 6 6 31Q6 57 41 57M41 6H78M64 6V110",
    "·": "M7 53V68",
    "¸": "M17 107L12 115Q26 115 22 124Q17 130 3 126",
    "º": "M24 6Q6 6 6 30Q6 55 24 55Q42 55 42 30Q42 6 24 6ZM0 74H48",
    "»": "M4 32L28 62L4 92M35 32L59 62L35 92",
    "¿": "M28 30V45M28 62Q28 76 16 84Q4 92 4 106Q4 125 29 125Q52 125 54 103",
    "Æ": "M5 108L46 6H99M46 6V104H99M46 55H90M17 77H46",
    "Ð": "M15 110V6H39Q73 6 73 45V65Q73 104 39 104H15M0 55H45",
    "×": "M5 32L59 86M59 32L5 86",
    "Þ": "M6 0V110M6 25H34Q60 25 60 51Q60 77 34 77H6",
    "ß": "M6 110V34Q6 5 31 5Q54 5 54 28Q54 44 35 53Q59 60 59 82Q59 106 36 106H26",
    "æ": "M7 53Q11 35 28 35Q49 35 49 59V78Q49 105 25 105Q6 105 6 87Q6 68 30 68H94Q94 35 72 35Q49 35 49 70Q49 105 73 105Q89 105 94 88",
    "ð": "M11 5Q59 28 59 69Q59 105 32 105Q6 105 6 73Q6 42 32 42Q46 42 58 57M13 29L53 5",
    "÷": "M0 61H62M31 20V35M31 87V102",
    "þ": "M6 0V130M6 50Q17 35 32 35Q57 35 57 70Q57 105 32 105Q17 105 6 91",
    "€": "M73 25Q65 5 44 5Q15 5 15 55Q15 105 44 105Q65 105 73 85M0 43H58M0 67H54",
    "…": "M6 95V110M32 95V110M58 95V110",
    "–": "M0 65H75",
    "—": "M0 65H110",
    "‘": "M4 26Q4 10 15 0",
    "’": "M15 0Q15 16 4 26",
    "“": "M4 26Q4 10 15 0M30 26Q30 10 41 0",
    "”": "M15 0Q15 16 4 26M41 0Q41 16 30 26",
    "‥": "M6 54V66M42 54V66",
    "↖": "M67 89L6 25H55M6 25V74",
    "↘": "M4 23L65 87H16M65 87V38",
    "↗": "M4 89L65 25H16M65 25V74",
    "↙": "M67 23L6 87H55M6 87V38",
    "↑": "M35 110V4M4 37L35 6L66 37",
    "↓": "M35 0V106M4 73L35 104L66 73",
    "←": "M80 55H6M36 25L6 55L36 85",
    "→": "M0 55H74M44 25L74 55L44 85",
    "○": "M42 13Q5 13 5 55Q5 97 42 97Q79 97 79 55Q79 13 42 13Z",
    "△": "M6 94L43 14L80 94Z",
    "□": "M6 17H82V93H6Z",
    "\ue000": "M6 31V6H63L7 104H65V78M15 55H55",
    "�": "M5 5H65V105H5ZM5 5L65 105M65 5L5 105",
}

FILLS = {
    "♥": "M40 104Q0 62 0 35Q0 12 20 12Q33 12 40 27Q47 12 60 12Q80 12 80 35Q80 62 40 104Z",
    "♪": "M33 78V4H45Q47 22 61 32Q76 45 63 66Q62 47 45 40V86Q45 106 18 106Q0 106 0 93Q0 76 33 78Z",
    "★": "M43 7L55 39L90 41L63 63L71 98L43 78L13 98L22 63L-5 41L30 39Z",
    "▶": "M0 10L75 55L0 100Z",
    "•": "M12 46Q25 46 25 59Q25 72 12 72Q0 72 0 59Q0 46 12 46Z",
}

MARKS = {
    "\u0300": "M-12 -22L7 -9",
    "\u0301": "M12 -22L-7 -9",
    "\u0302": "M-18 -9L0 -22L18 -9",
    "\u0303": "M-20 -9Q-14 -24 0 -16Q14 -8 20 -23",
    "\u0308": "M-13 -23V-10M13 -23V-10",
    "\u030a": "M0 -26Q-10 -26 -10 -16Q-10 -6 0 -6Q10 -6 10 -16Q10 -26 0 -26Z",
    "\u0327": "M2 107L-4 115Q12 115 9 124Q5 129 -11 126",
}


def outline(data, weight):
    path = pathops.Path()
    parse_path(data, path.getPen())
    if weight:
        path.stroke(weight, pathops.LineCap.BUTT_CAP, pathops.LineJoin.MITER_JOIN, 3)
    return path


def master(char, weight):
    # Compact counters and diacritics need lighter strokes at display weight.
    detail = 9 if weight == 12 else 10
    if char in FILLS:
        return outline(FILLS[char], 0)
    if char in STROKES:
        if char == "¸":
            return outline(STROKES[char], 10)
        return outline(STROKES[char], round(weight * 5 / 6) if char in "%@©®ªº°" else weight)
    if char in "Øø":
        path = master("O" if char == "Ø" else "o", weight)
        path.addPath(outline("M3 109L67 1" if char == "Ø" else "M1 110L65 30", detail))
        return path
    if char in "¹²³":
        return master(unicodedata.normalize("NFKC", char), weight).transform(0.62, 0, 0, 0.54, 0, 0)
    if char in "¼½¾":
        a, _, b = unicodedata.normalize("NFKC", char)
        path = master(a, weight).transform(0.56, 0, 0, 0.52, 0, 0)
        path.addPath(master(b, weight).transform(0.56, 0, 0, 0.52, 49, 53))
        path.addPath(outline("M12 109L76 1", detail))
        return path
    base, mark = unicodedata.normalize("NFD", char)
    path = outline("M6 31V110", weight) if base == "i" else master(base, weight)
    x0, _, x1, _ = path.bounds
    path.addPath(
        outline(MARKS[mark], detail).transform(
            0.72 if base == "i" else 1,
            0,
            0,
            1,
            (x0 + x1) / 2,
            30 if base.islower() and mark != "\u0327" else 0,
        )
    )
    return path


def glyph(char, weight):
    pen = TTGlyphPen(None)
    if char == " ":
        return pen.glyph(), (400, 0)
    path = master(char, weight)
    path.simplify()
    left, _, right, _ = path.controlPointBounds
    width = round((right - left) * 10)
    bearing = 90 if char in "ilI!.,:;'|\"" else 65
    advance = width + 2 * bearing
    if char in "ìíîï":
        advance = 360
        bearing = (advance - width) // 2
    if char in "0123456789":
        advance = 800
        bearing = (advance - width) // 2
    path = path.transform(10, 0, 0, -10, bearing - 10 * left, 1100)
    path.draw(Cu2QuPen(pen, 1))
    return pen.glyph(), (advance, bearing)


def setup_kerning(font, cmap):
    groups = {}
    for cp, name in cmap.items():
        base = unicodedata.normalize("NFD", chr(cp))[0]
        groups.setdefault(base, []).append(name)
    pairs = {}
    for left, right, amount in [
        ("A", "TVY", -70),
        ("A", "OQCG", -25),
        ("VY", "A", -70),
        ("VY", "aoeu.,", -60),
        ("T", "Aaoeruy.,", -75),
        ("L", "TVY", -75),
        ("F", "Aoae.,", -50),
        ("P", "A.,", -65),
        ("K", "Ooe", -30),
        ("rvy", ".,", -50),
        ("R", "TV", -25),
    ]:
        first = [name for char in left for name in groups[char]]
        second = [name for char in right for name in groups[char]]
        pairs.update({(a, b): amount for a in first for b in second})
    table = newTable("kern")
    table.version = 0
    subtable = KernTable_format_0()
    subtable.version = 0
    subtable.coverage = 1
    subtable.kernTable = pairs
    table.kernTables = [subtable]
    font["kern"] = table


def make_font(*, bold=False):
    style = "Bold" if bold else "Regular"
    builder = FontBuilder(1500, isTTF=True)
    builder.font.recalcTimestamp = False
    # Fixed OpenType timestamps keep font and archive bytes reproducible.
    builder.font["head"].created = builder.font["head"].modified = 3850070400
    cmap = {}
    glyphs = {}
    metrics = {}
    chars = (
        set(map(chr, range(32, 127)))
        | set(map(chr, range(160, 256)))
        | STROKES.keys()
        | FILLS.keys()
    )
    aliases = {"\xa0": " ", "\xad": "-"}
    for char in ["", *sorted(chars)]:
        name = f"uni{ord(char):04X}" if char else ".notdef"
        if char:
            cmap[ord(char)] = name
        glyphs[name], metrics[name] = glyph(aliases.get(char, char) or "�", 16 if bold else 12)
    builder.setupGlyphOrder(list(glyphs))
    builder.setupCharacterMap(cmap)
    builder.setupGlyf(glyphs)
    builder.setupHorizontalMetrics(metrics)
    builder.setupHorizontalHeader(ascent=1410, descent=-270)
    builder.setupNameTable(
        {
            "familyName": "BOF3 Modern",
            "styleName": style,
            "uniqueFontIdentifier": f"BOF3Modern-{style} 1.000",
            "fullName": f"BOF3 Modern {style}",
            "psName": f"BOF3Modern-{style}",
            "version": "Version 1.000",
        }
    )
    builder.setupOS2(
        sTypoAscender=1410,
        sTypoDescender=-270,
        usWinAscent=1410,
        usWinDescent=270,
        sxHeight=800,
        sCapHeight=1100,
        usWeightClass=700 if bold else 400,
        fsSelection=32 if bold else 64,
        fsType=0,
    )
    builder.font["head"].macStyle = 1 if bold else 0
    builder.setupPost()
    setup_kerning(builder.font, cmap)
    out = io.BytesIO()
    builder.save(out)
    return out.getvalue()


# Each draw is keyed by its unmodulated RGBA, including a zero blend byte.
# Entries correspond to the sheet's greys in increasing order for normal,
# highlighted, warning and inactive dialogue on SLUS-00422.
LEVELS = (0, 32, 64, 104, 136, 160, 184, 200)
PALETTES = [
    dict(zip(LEVELS, (bytes.fromhex(color) for color in colors.split()), strict=True))
    for colors in (
        "000000 212121 424242 6b6b6b 8c8c8c a5a5a5 bdbdbd cecece",
        "000000 102118 4a4a18 737339 94944a adad21 cece42 e7e75a",
        "000000 212921 6b3129 7b3931 8c4a42 a55252 b56363 ce7373",
        "000000 181010 211818 393131 524a4a 635a5a 6b6363 736b6b",
    )
]
DIALOGUE = (
    "0123456789(),-./=ABCDEFGHIJKLMNOPQRSTUVWXYZ‥?!♥♪\ue000"
    "abcdefghijklmnopqrstuvwxyz↑↓←→~○×△□★▶↖↘↗↙®+~&':\";•%"
)
SCALE = 4


def encode_png(width: int, height: int, color_type: int, raw: bytes) -> bytes:
    stride = width * (3 if color_type == 2 else 1)
    scanlines = b"".join(b"\x00" + raw[y * stride : (y + 1) * stride] for y in range(height))

    def chunk(tag: bytes, payload: bytes) -> bytes:
        crc = zlib.crc32(tag + payload) & 0xFFFFFFFF
        return struct.pack(">I4s", len(payload), tag) + payload + struct.pack(">I", crc)

    ihdr = struct.pack(">IIBBBBB", width, height, 8, color_type, 0, 0, 0)
    return (
        b"\x89PNG\r\n\x1a\n"
        + chunk(b"IHDR", ihdr)
        + chunk(b"IDAT", zlib.compress(scanlines, level=9))
        + chunk(b"IEND", b"")
    )


def crop_gray(buf: bytes, stride: int, x: int, y: int, w: int, h: int) -> bytes:
    return b"".join(buf[(y + row) * stride + x : (y + row) * stride + x + w] for row in range(h))


def bbox_gray(
    buf: bytes, width: int, height: int, threshold: int = 1
) -> tuple[int, int, int, int] | None:
    min_x, min_y = width, height
    max_x, max_y = -1, -1
    for py in range(height):
        row = buf[py * width : (py + 1) * width]
        for px, val in enumerate(row):
            if val >= threshold:
                if px < min_x:
                    min_x = px
                if px > max_x:
                    max_x = px
                if py < min_y:
                    min_y = py
                if py > max_y:
                    max_y = py
    if max_x < min_x:
        return None
    return (min_x, min_y, max_x + 1, max_y + 1)


def resample_gray(src: bytes, sw: int, sh: int, dw: int, dh: int) -> bytes:
    out = bytearray(dw * dh)
    for dy in range(dh):
        sy0 = dy * sh / dh
        sy1 = (dy + 1) * sh / dh
        iy0 = int(sy0)
        iy1 = min(sh - 1, int(sy1))
        for dx in range(dw):
            sx0 = dx * sw / dw
            sx1 = (dx + 1) * sw / dw
            ix0 = int(sx0)
            ix1 = min(sw - 1, int(sx1))
            total = 0.0
            weight = 0.0
            for sy in range(iy0, iy1 + 1):
                wy = min(sy + 1.0, sy1) - max(float(sy), sy0)
                if wy <= 0.0:
                    continue
                row_off = sy * sw
                for sx in range(ix0, ix1 + 1):
                    wx = min(sx + 1.0, sx1) - max(float(sx), sx0)
                    if wx <= 0.0:
                        continue
                    w = wx * wy
                    total += src[row_off + sx] * w
                    weight += w
            out[dy * dw + dx] = min(255, max(0, round(total / weight))) if weight > 0.0 else 0
    return bytes(out)


def texture_name(width: int, height: int, cell: bytes, palette):
    value = 14695981039346656037
    for level in cell:
        for byte in palette[level] + b"\0":
            value = ((value ^ byte) * 1099511628211) & 0xFFFFFFFFFFFFFFFF
    return f"{width}x{height}-{value:016x}.png"


def raster_cell(width: int, height: int, cell: bytes, char: str, face):
    # The disc positions cells, so each outline must preserve the ink anchor,
    # including punctuation above or below the normal alphabet.
    bounds = bbox_gray(cell, width, height, threshold=104)
    if not bounds:
        raise ValueError(f"No ink for {char!r}")
    x, y, r, b = bounds
    face.load_char(char, freetype.FT_LOAD_RENDER)
    bm = face.glyph.bitmap
    bm_w, bm_h = bm.width, bm.rows
    bm_buf = bytes(bm.buffer)
    bm_box = bbox_gray(bm_buf, bm_w, bm_h, threshold=1)
    if not bm_box:
        raise ValueError(f"Empty raster for {char!r}")
    bx0, by0, bx1, by1 = bm_box
    cropped = crop_gray(bm_buf, bm_w, bx0, by0, bx1 - bx0, by1 - by0)
    dst_w, dst_h = (r - x) * SCALE, (b - y) * SCALE
    stamp = resample_gray(cropped, bx1 - bx0, by1 - by0, dst_w, dst_h)

    out_w, out_h = width * SCALE, height * SCALE
    ink = bytearray(out_w * out_h)
    ox, oy = x * SCALE, y * SCALE
    for sy in range(dst_h):
        dy = oy + sy
        if 0 <= dy < out_h:
            ink[dy * out_w + ox : dy * out_w + ox + dst_w] = stamp[sy * dst_w : (sy + 1) * dst_w]

    coverage = bytearray(ink)
    for sy in range(out_h - 3):
        src_off = sy * out_w
        dst_off = (sy + 3) * out_w + 3
        for sx in range(out_w - 3):
            a = coverage[dst_off + sx]
            s = ink[src_off + sx]
            coverage[dst_off + sx] = 255 - ((255 - a) * (255 - s)) // 255
    return bytes(ink), bytes(coverage)


def add_entry(archive, name, data):
    entry = zipfile.ZipInfo(name)
    entry.create_system = 3
    entry.external_attr = 0o100644 << 16
    archive.writestr(entry, data, compress_type=zipfile.ZIP_DEFLATED)


def add_alphabet(archive, sheet: bytes, face, *, height, top, alphabet, palettes, left=0):
    out_w, out_h = 8 * SCALE, height * SCALE
    for i, char in enumerate(alphabet):
        if char == " ":
            continue
        x, y = left + i % 31 * 8, top + i // 31 * height
        cell = crop_gray(sheet, 256, x, y, 8, height)
        ink, coverage = raster_cell(8, height, cell, char, face)
        cov_png = encode_png(out_w, out_h, 0, coverage)
        for palette in palettes:
            name = texture_name(8, height, cell, palette)
            bg_r, bg_g, bg_b = palette[32]
            fg_r, fg_g, fg_b = palette[200]
            rgb = bytearray(out_w * out_h * 3)
            for idx, a in enumerate(ink):
                inv = 255 - a
                base = idx * 3
                rgb[base] = (bg_r * inv + fg_r * a + 127) // 255
                rgb[base + 1] = (bg_g * inv + fg_g * a + 127) // 255
                rgb[base + 2] = (bg_b * inv + fg_b * a + 127) // 255
            add_entry(archive, "media/render/" + name, encode_png(out_w, out_h, 2, bytes(rgb)))
            add_entry(archive, "media/coverage/" + name, cov_png)


def make_pack(output, font, bold, sheet_path):
    source = parse_png(sheet_path)
    if (source.width, source.height) != (256, 256):
        raise ValueError("Expected the 256x256 US VRAM font sheet")
    px = source.pixels
    sheet = bytes(
        (px[i] * 77 + px[i + 1] * 150 + px[i + 2] * 29) >> 8 for i in range(0, len(px), 3)
    )
    face = freetype.Face(io.BytesIO(font))
    face.set_pixel_sizes(0, 240)
    with zipfile.ZipFile(output, "w") as archive:
        add_entry(
            archive,
            "mod.toml",
            """schema = 1
id = "modern-font"
name = "BOF3 Modern"
description = "BOF3 Modern menus and 4x English dialogue"
version = "1.0.0"
textures = true
profile = "profile.toml"
""",
        )
        add_entry(
            archive,
            "profile.toml",
            """schema = 1
[display.hud]
ui_font = "modern"
[display.rendering]
texture_scale = "4x"
texture_policy = "all"
""",
        )
        add_entry(archive, "fonts/ui.ttf", font)
        add_entry(archive, "fonts/ui_bold.ttf", bold)
        add_alphabet(archive, sheet, face, height=12, top=72, alphabet=DIALOGUE, palettes=PALETTES)
        compact = DIALOGUE.split("♥")[0] + "   abcdefghijklmnopqrstuvwxyz"
        add_alphabet(
            archive, sheet, face, height=8, top=120, alphabet=compact, palettes=PALETTES[:1]
        )
        # HP/AP and battle counters occupy separate strips of compact numerals.
        for left, top, labels in [(120, 0, "/0123456789"), (176, 208, "0123456789")]:
            add_alphabet(
                archive,
                sheet,
                face,
                height=8,
                top=top,
                left=left,
                alphabet=labels,
                palettes=PALETTES[:1],
            )


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path)
    parser.add_argument("--sheet", type=Path)
    args = parser.parse_args()
    args.output.mkdir(parents=True, exist_ok=True)
    font = make_font()
    bold = make_font(bold=True)
    (args.output / "BOF3-Modern.ttf").write_bytes(font)
    (args.output / "BOF3-Modern-Bold.ttf").write_bytes(bold)
    if args.sheet:
        make_pack(args.output / "modern-font.zip", font, bold, args.sheet)


if __name__ == "__main__":
    main()
