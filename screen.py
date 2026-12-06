from . import calc
from .const import *
from .font import Font
import utime
from . import raw_screen as raw

def on() -> None:
    calc.write(SCR.POWER, SCR.ENUM.POWER.RESET)
    utime.sleep_ms(2)
    calc.write(SCR.POWER, SCR.ENUM.POWER.ON)
    utime.sleep_ms(2)

def off() -> None:
    calc.write(SCR.POWER, SCR.ENUM.POWER.OFF)
    utime.sleep_ms(2)

def init() -> None:
    calc.write(SCR.MODE, SCR.ENUM.MODE.BUFFER | SCR.ENUM.MODE.ALL | SCR.ENUM.MODE.FLIP_X | SCR.ENUM.MODE.COLOR)
    calc.write(SCR.CONTRAST, 0x12)
    utime.sleep_ms(2)

empty = [
    bytearray(b"\x00" * SCR.SIZE),
    bytearray(b"\x00" * SCR.SIZE)
]
oldbuf = None
buf = [empty[0][0:], empty[1][0:]]
_font_cache = {}

def _font_instance(font):
    if not callable(font):
        return font
    instance = _font_cache.get(font)
    if instance is None:
        instance = font()
        _font_cache[font] = instance
    return instance

def in_rect(x: int, y: int, w: int, h: int) -> bool:
    return raw.in_bounds(x, y, w, h)

def in_bounds(x: int, y: int) -> bool:
    return raw.in_bounds(x, y, SCR.WIDTH, SCR.HEIGHT)

def clear() -> None:
    for plane in buf:
        raw.clear(plane, 0, SCR.SIZE)

def clear_screen() -> None:
    for plane in buf:
        raw.clear(plane, 0, SCR.SIZE-SCR.HEADER*SCR.WIDTH_B)

def clear_icons() -> None:
    for plane in buf:
        raw.clear(plane, SCR.TRUE_HEIGHT-SCR.HEADER*SCR.WIDTH_B, SCR.HEADER*SCR.WIDTH_B)

def get_group(x: int, y: int, pl: int) -> int:
    if not in_bounds(x, y): return 0x00
    return buf[pl][y * SCR.WIDTH_B + x // 8]

def set_group(x: int, y: int, pl: int, v: int) -> None:
    if not in_bounds(x, y): return
    buf[pl][y * SCR.WIDTH_B + x // 8] = v

def paint_group(x: int, y: int, pl: int, b: int, m: bool) -> None:
    if not in_bounds(x, y): return
    i = y * SCR.WIDTH_B + x // 8
    if m:  buf[pl][i] |= b
    else:  buf[pl][i] &=~b

def set_raw(x: int, y: int, pl: int, v: bool) -> None:
    if not in_bounds(x, y): return
    i = y * SCR.WIDTH_B + (x >> 3)
    bit = 1 << (7 - (x & 7))
    if v: buf[pl][i] |= bit
    else:  buf[pl][i] &= ~bit

def set(x: int, y: int, v: int) -> None:
    if not in_bounds(x, y): return
    i = y * SCR.WIDTH_B + (x >> 3)
    bit = 1 << (7 - (x & 7))
    if v & SCR.COLOR.BRIGHT: buf[0][i] |= bit
    else:                    buf[0][i] &= ~bit
    if v & SCR.COLOR.DARK:   buf[1][i] |= bit
    else:                    buf[1][i] &= ~bit

def set_byte(x: int, y: int, v: int) -> None:
    if not in_bounds(x, y): return
    i = y * SCR.WIDTH_B + (x >> 3)
    buf[0][i] = 0xFF if v & SCR.COLOR.BRIGHT else 0
    buf[1][i] = 0xFF if v & SCR.COLOR.DARK else 0

def set_icon(icon: int, v: int) -> None:
    if not 0x00 <= icon <= 0x17: return
    buf[0][SCR.SIZE-SCR.HEADER*SCR.WIDTH_B+icon] = (v & SCR.COLOR.BRIGHT) * 0xFF
    buf[1][SCR.SIZE-SCR.HEADER*SCR.WIDTH_B+icon] = ((v & SCR.COLOR.DARK) >> 1) * 0xFF

def apply() -> None:
    global oldbuf
    global buf
    for i, plane in enumerate([SCR.ENUM.SELECT.PLANE0, SCR.ENUM.SELECT.PLANE1]):
        raw.apply(calc.write, SCR.SELECT, SCR.BUFFER, SCR.WIDTH_B, SCR.TRUE_WIDTH_B, SCR.HEIGHT, SCR.HEADER, buf[i], (oldbuf[i] if oldbuf else None), plane, 0, 0, SCR.WIDTH_B, SCR.HEIGHT)
    if oldbuf is None:
        oldbuf = [buf[0][0:], buf[1][0:]]
    else:
        oldbuf[0][:] = buf[0]
        oldbuf[1][:] = buf[1]

def apply_icons() -> None:
    global buf
    for p, rp in enumerate([SCR.ENUM.SELECT.PLANE0, SCR.ENUM.SELECT.PLANE1]):
        calc.write(SCR.SELECT, rp)
        for y in range(0, SCR.HEADER):
            for x in range(0, SCR.WIDTH_B):
                i = (SCR.HEIGHT+y) * SCR.WIDTH_B + x
                calc.write(
                    SCR.BUFFER + y * SCR.TRUE_WIDTH_B + x,
                    buf[p][i]
                )

def line_h(x: int, y: int, l: int, v: int) -> None:
    if y < 0 or y >= SCR.HEIGHT: return
    x1 = max(0, x)
    x2 = min(SCR.WIDTH, x+l)
    if x1 >= x2: return
    s = 0
    rx = x1
    while rx < x2:
        if s == 0:
            if rx % 8:
                set(rx, y, v)
                rx += 1
            else:
                s = 1
        elif s == 1:
            if x2-rx >= 8:
                set_byte(rx, y, v)
                rx += 8
            else:
                s = 2
        else:
            set(rx, y, v)
            rx += 1

def line_v(x: int, y: int, l: int, v: int) -> None:
    if x < 0 or x >= SCR.WIDTH: return
    y1 = max(0, y)
    y2 = min(SCR.HEIGHT, y+l)
    for cy in range(y1, y2):
        set(x, cy, v)

def box(x: int, y: int, w: int, h: int, v: int) -> None:
    line_h(x, y, w, v)
    line_h(x, y+h-1, w, v)
    line_v(x, y+1, h-2, v)
    line_v(x+w-1, y+1, h-2, v)

def rect(x: int, y: int, w: int, h: int, v: int) -> None:
    y1 = max(0, y)
    y2 = min(SCR.HEIGHT, y+h)
    for cy in range(y1, y2):
        line_h(x, cy, w, v)

class Image:
    def __init__(self, w: int, h: int, data: bytes) -> None:
        self.w = w
        self.h = h
        self.data = data

class MonoImage(Image): pass

def image(img: MonoImage, x: int, y: int, v: int) -> None:
    raw.image(x, y, img.w, img.h, v, SCR.COLOR.BRIGHT, SCR.COLOR.DARK, SCR.WIDTH, SCR.HEIGHT, paint_group, img.data)

def write_char(c: str, x: int, y: int, v: int, font: Font) -> None:
    f = _font_instance(font)
    char = getattr(f, "c"+(str(hex(ord(c))))[2:].upper(), None)
    if not char: return
    image(MonoImage(f.w, f.h, char), x, y, v)

def write(s: str, x: int, y: int, v: int, font: Font) -> None:
    f = _font_instance(font)
    ox = 0
    oy = 0
    for c in s:
        if c == "\n":
            ox = 0
            oy += 1
        elif c == "\r":
            ox = 0
        elif c == "\b":
            ox -= (1 if ox > 0 else 0)
        else:
            write_char(c, x + ox * f.w, y + oy * f.h, v, f)
            ox += 1