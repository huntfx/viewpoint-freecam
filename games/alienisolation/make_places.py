"""Writes places.h: how freecam.cpp finds its places in the game's code, whichever store's AI.exe it is.

    python make_places.py "<AI.exe of the Epic Games Store version>"

Each pattern is a stretch of that exe's code around one place, with ?? for what changes when the same code is built or
placed differently: addresses (from the exe's relocation table) and call / jump distances. A pattern is made longer
until it is found once in the whole exe. The other places come from the patterns: at a fixed distance inside one, or read
from a call, jump or address in it (REFS). Only needed when freecam.cpp uses another place.
"""
import re, struct, sys
from pathlib import Path

# name: (address offset in the Epic exe, what it is). A function starts at its place; "at" can have code before it too.
FUNCTIONS = {
    'F_HANDOFF': (0x41CC0, 'view hand-off'), 'F_UPDATE': (0x44E50, 'camera update'),
    'F_PAUSE': (0x385380, 'pause'), 'F_RESUME': (0x385450, 'resume'),
    'F_ROOMS': (0x64DBE0, 'rooms to draw'), 'F_VIEWPOINT': (0x64DA90, 'room viewpoint'),
    'F_RUN_JOBS': (0x53B900, 'drawing jobs, run'), 'F_EMPTY': (0x50D3D0, 'drawing jobs, empty'),
    'F_TAKE': (0x50D3E0, 'drawing jobs, take'), 'F_BUFFER': (0x577250, 'new buffer'),
    'F_CHANGED': (0x5022E0, 'object changed'), 'F_RECORD': (0x53C170, 'object record'), 'F_WRITE': (0x574110, 'buffer write'),
}
CODE = {
    'CALL_HANDOFF': (0x3C4FBE, 'view hand-off, call'), 'CALL_ROOMS': (0x50254A, 'rooms to draw, call'),
    'GATE_ZONES': (0x39416D, 'pause check, rooms'), 'GATE_RAYS': (0x39409C, 'pause check, rays'),
    'GATE_VIEW': (0x35D828, 'pause check, view room'), 'GATE_PHYSICS': (0x385D87, 'pause check, physics queue'),
    'SIZE_MODELS': (0x5491F7, 'heap size, models'), 'SIZE_TEXTURES': (0x549357, 'heap size, textures'),
    'BLOCKS_MODELS': (0x549230, 'heap blocks, models'), 'BLOCKS_TEXTURES': (0x54939B, 'heap blocks, textures'),
    'HUD_CHECK': (0x433528, 'movie hidden check'), 'HUD_DRAW': (0x43352E, ''), 'HUD_SKIP': (0x433585, ''),
    'JOBS_FULL': (0x5430A8, 'drawing jobs full'), 'JOBS_NEXT': (0x5430B4, ''), 'JOBS_STOP': (0x54317B, 'drawing jobs, stop'),
    'HIDDEN_GET': (0x542E57, 'behind walls check'),
    'PLACE_A': (0x504586, 'object position, draw'), 'PLACE_A_WRITE': (0x504591, ''), 'PLACE_A_SKIP': (0x50468E, ''),
    'PLACE_B': (0x504725, 'object position, draw 2'), 'PLACE_B_WRITE': (0x504730, ''), 'PLACE_B_SKIP': (0x50480F, ''),
    'CALL_BUFFER': (0x53E0EF, 'object position, new buffer'),
    'LIGHT_A': (0x55F391, 'baked lighting changed'), 'LIGHT_B': (0x5677ED, 'baked lighting changed 2'),
}
DATA = {
    'G_GAME': 0x130D1A8, 'G_PAUSE': 0x130DE6C, 'G_HWND': 0x12614B8, 'G_ZONE_ON': 0x13682F4, 'G_ZONE': 0x13682F0,
    'G_ROOMS': 0x17F87D0, 'G_VIEWS': 0x1376BB0, 'G_MODELS': 0x15E3E38, 'G_TEXTURES': 0x15E5EC0,
    'G_QUEUE_IN': 0x1323F54, 'G_QUEUE_OUT': 0x1323F58, 'G_QUEUE_SIZE': 0x125DF60,
    'G_JOBS': 0x15DBA10, 'G_JOBS_AFTER': 0x15DC620, 'G_RESULTS': 0x15CA1C0, 'G_GROUPS': 0x15DA1C0, 'G_DEVICE': 0x17EF77C,
    'G_PICTURE': 0x15E0B20,
}
# Code that uses the same offsets inside the game's objects as freecam.cpp: found = they are still the same.
LAYOUT = [
    (0x41CDD, 'free camera, moves'), (0x41CEF, 'free camera, in use'), (0x41D16, 'camera, position and rotation'), (0x41E7D, 'camera, field of view'),
    (0x41ED8, 'camera, its character and room'), (0x41F16, "character's room"), (0x42067, 'camera, no-room flag'),
    (0x506767, 'view, no-room flag'), (0x5067A3, "view's room"),
    (0x503866, 'picture, motion blur'), (0x50387C, 'picture, depth of field'), (0x55B8F3, 'picture switches'),
    (0x4BC790, 'heap, free bytes'), (0x3FD350, 'physics queue full'), (0x543093, 'drawing jobs, first'),
    (0x504525, 'object position, buffer number'), (0x5046C4, 'object position, buffer number 2'),
]
SOLID, SOLID_SMALL = 28, 18   # bytes that must be the same, at least; in a function too small for that

d = Path(sys.argv[1]).read_bytes()
pe = struct.unpack_from('<I', d, 60)[0]
base, sections = struct.unpack_from('<I', d, pe + 52)[0], []
for i in range(struct.unpack_from('<H', d, pe + 6)[0]):
    o = pe + 24 + struct.unpack_from('<H', d, pe + 20)[0] + 40 * i
    sections.append((d[o:o + 8].rstrip(b'\0').decode(), *struct.unpack_from('<4I', d, o + 8)))   # size, rva, raw size, raw
_, size, TEXT, raw_size, raw = sections[0]
text = d[raw:raw + min(size, raw_size)]
byte = lambda rva: text[rva - TEXT]
u32 = lambda rva: struct.unpack_from('<I', text, rva - TEXT)[0]
s32 = lambda rva: struct.unpack_from('<i', text, rva - TEXT)[0]

relocs = {}   # rva in the code -> the address offset there
_, _, _, rsize, rraw = next(s for s in sections if s[0] == '.reloc')
i = rraw
while i < rraw + rsize:
    page, n = struct.unpack_from('<2I', d, i)
    if not n: break
    for e in struct.unpack_from('<%dH' % ((n - 8) // 2), d, i + 8):
        r = page + (e & 0xFFF)
        if e >> 12 == 3 and TEXT <= r < TEXT + len(text) - 4: relocs[r] = u32(r) - base
    i += n


def distance(r):   # a call's / jump's distance starts at r?
    near = byte(r - 1) in (0xE8, 0xE9) or (byte(r - 2) == 0x0F and byte(r - 1) & 0xF0 == 0x80)
    return near and TEXT <= r + 4 + s32(r) < TEXT + len(text)


def solid(a, b):   # per byte of a..b: does it stay the same
    keep = [True] * (b - a)
    for r in range(a - 3, b):
        if r in relocs or distance(r):
            for k in range(max(r, a), min(r + 4, b)): keep[k - a] = False
    return keep


def count(a, b):
    k = solid(a, b)
    rx = b''.join(re.escape(bytes([byte(a + i)])) if s else b'.' for i, s in enumerate(k))
    found, at = 0, 0
    rx = re.compile(rx, re.S)
    while found < 2 and (m := rx.search(text, at)): found, at = found + 1, m.start() + 1
    return found


def gap(r): return byte(r) == 0xCC and byte(r + 1) == 0xCC   # filler between functions


def window(at, before):   # the shortest stretch around a place that is found once; None if there is none
    a, b = at, at + 8
    for _ in range(80):
        if sum(solid(a, b)) >= SOLID and count(a, b) == 1: return a, b
        grown = False
        if not gap(b) and b - at < 240: b += 4 if not any(gap(b + k) for k in range(4)) else 1; grown = True
        if before and at - a < 120 and not (byte(a - 1) == 0xCC): a -= 2 if byte(a - 2) != 0xCC else 1; grown = True
        if not grown: break
    return (a, b) if sum(solid(a, b)) >= SOLID_SMALL and count(a, b) == 1 else None


patterns, refs, failed = [], [], []   # patterns: a, b, name; refs: name, pattern, offset in it, kind


def covers(a, b): return next((i for i, (x, y, _) in enumerate(patterns) if x <= a and b <= y), None)
def add(at, name, before):
    w = window(at, before)
    if w: patterns.append((*w, name))
    return w
def ref(name, value):   # from what is there already
    for i, (a, b, _) in enumerate(patterns):
        if a <= value < b: refs.append((name, i, value - a, 'AT')); return True
    for i, (a, b, _) in enumerate(patterns):
        for r in range(a + 2, b - 3):
            if r not in relocs and distance(r) and r + 4 + s32(r) == value: refs.append((name, i, r - a, 'DISTANCE')); return True
            if relocs.get(r) == value: refs.append((name, i, r - a, 'ADDRESS')); return True
            if r not in relocs and byte(r - 1) == 0xE8 and distance(r):   # a function that only gives the address
                f = r + 4 + s32(r)
                if byte(f) == 0xB8 and byte(f + 5) == 0xC3 and relocs.get(f + 1) == value:
                    refs.append((name, i, r - a, 'GIVEN')); return True
        for r, same in zip(range(a, b - 1), solid(a, b)):   # a short jump, itself part of the pattern
            if same and byte(r) & 0xF0 == 0x70 and 0 <= byte(r + 1) < 0x80 and r + 2 + byte(r + 1) == value:
                refs.append((name, i, value - a, 'AT')); return True
    return False


for name, (at, what) in FUNCTIONS.items(): add(at, what, False)
for name, (at, what) in CODE.items():
    if what and covers(at, at + 12) is None: add(at, what, True)
for at, what in LAYOUT:
    if covers(at, at + 6) is None and not add(at, what, True): failed.append(what)
for table in (FUNCTIONS, CODE, DATA):
    for name, v in table.items():
        v = v[0] if isinstance(v, tuple) else v
        if ref(name, v): continue
        # code that calls it / uses it
        near = [r for r, t in relocs.items() if t == v] if table is DATA else \
               [r for r in range(TEXT + 2, TEXT + len(text) - 4) if byte(r - 1) == 0xE8 and r + 4 + s32(r) == v]
        if table is DATA:
            givers = {r - 1 for r in near if byte(r - 1) == 0xB8 and byte(r + 4) == 0xC3}
            near += [r for r in range(TEXT + 2, TEXT + len(text) - 4) if givers and byte(r - 1) == 0xE8 and r + 4 + s32(r) in givers]
        for r in near[:40]:
            if add(r - 2, name + (', used' if table is DATA else ', called'), True) and ref(name, v): break
        else: failed.append(name)
if failed: sys.exit('no pattern for: ' + ', '.join(failed))

names = list(FUNCTIONS) + list(CODE) + list(DATA)
out = ['// Written by make_places.py: not to be edited by hand.', '#pragma once', '',
       '// Offsets from the exe\'s base, here those of the Epic Games Store version; find_code() sets them for another.']
value = {n: (v[0] if isinstance(v, tuple) else v) for t in (FUNCTIONS, CODE, DATA) for n, v in t.items()}
line = 'static u32'
for n in names:
    item = f' {n} = 0x{value[n]:X},'
    if len(line) + len(item) > 118: out.append(line); line = '          '
    line += item
out += [line[:-1] + ';', '', 'struct Pattern { const char* name; u32 epic; const char* bytes; };   // epic: where it starts there',
        'static const Pattern kPatterns[] = {']
for a, b, name in patterns:
    k = solid(a, b)
    hexed = ''.join(f'{byte(a + i):02X}' if s else '??' for i, s in enumerate(k))
    lines = [hexed[i:i + 96] for i in range(0, len(hexed), 96)]
    out.append(f'    {{"{name}", 0x{a:X},\n     ' + '\n     '.join(f'"{x}"' for x in lines) + '},')
out += ['};', '', '// the place itself; what a call or jump there leads to; the address there; the address given by the function called there\nenum RefKind { AT, DISTANCE, ADDRESS, GIVEN };',
        'struct Ref { u32* place; u16 pattern, offset; RefKind kind; };', 'static const Ref kRefs[] = {']
out += [f'    {{&{n}, {i}, {o}, {k}}},' for n, i, o, k in refs]
out += ['};', '']
Path(__file__).with_name('places.h').write_text('\n'.join(out), encoding='utf-8', newline='\n')
print(len(patterns), 'patterns,', len(refs), 'places; lengths', sorted(b - a for a, b, _ in patterns))
