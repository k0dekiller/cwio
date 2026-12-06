from . import calc
from . import screen
from .const import *
from time import sleep_ms

def init() -> None:
    calc.write(KB.IN_MASK, 0xFF)
    calc.write(KB.OUT_MASK, 0x80)

def pressed_any() -> bool:
    calc.write(KB.OUT, 0b111_1111)
    return calc.read(KB.IN) != 0xFF

def _col_state(x: int) -> int:
    calc.write(KB.OUT, 1 << x)
    return calc.read(KB.IN)

def cols(group) -> tuple:
    return tuple([_col_state(x) for x in group])

def pressed(code: int) -> bool:
    x = (code & 0b11_1000) >> 3
    y = code & 0b00_0111
    return not (_col_state(x) & (0b000_0001 << y))

def wait_for(code: int, show_icon: bool = True) -> None:
    if pressed(code): return
    if show_icon:
        screen.set_icon(SCR.ICON.PAUSE, SCR.COLOR.BLACK)
        screen.apply_icons()
    while not pressed(code): sleep_ms(2)
    if show_icon:
        screen.set_icon(SCR.ICON.PAUSE, SCR.COLOR.WHITE)
        screen.apply_icons()

def wait(show_icon: bool = True) -> None:
    if show_icon:
        screen.set_icon(SCR.ICON.PAUSE, SCR.COLOR.BLACK)
        screen.apply_icons()
    while not pressed_any(): sleep_ms(2)
    if show_icon:
        screen.set_icon(SCR.ICON.PAUSE, SCR.COLOR.WHITE)
        screen.apply_icons()

def wait_release(poll_ms: int = 10) -> None:
    while pressed_any():
        sleep_ms(poll_ms)

def get() -> int:
    for x in range(0, 8):
        row = _col_state(x)
        if row == 0xFF: continue
        for y in range(0, 8):
            if not (row & (1 << y)): return (x << 3) | y
    return -1

def get_next(show_icon: bool = True) -> int:
    if pressed_any():
        k = get()
        if k != -1: return k
    if show_icon:
        screen.set_icon(SCR.ICON.PAUSE, SCR.COLOR.BLACK)
        screen.apply_icons()
    wait(show_icon=False)
    k = get()
    if show_icon:
        screen.set_icon(SCR.ICON.PAUSE, SCR.COLOR.WHITE)
        screen.apply_icons()
    return k