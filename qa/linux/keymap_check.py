#!/usr/bin/env python3
"""Every CareOS keymap through the real libxkbcommon: it compiles, and keys give the right characters."""
import ctypes, subprocess, sys
exe = sys.argv[1]                       # prints the keymap of layout argv[1]
x = ctypes.CDLL('libxkbcommon.so.0')
for f in ('xkb_context_new', 'xkb_keymap_new_from_string', 'xkb_state_new'): getattr(x, f).restype = ctypes.c_void_p
ctx = ctypes.c_void_p(x.xkb_context_new(0)); bad = 0
SH, LK, CT, AL, NU, SU, GR = 1, 2, 4, 8, 16, 64, 128
want = {0: [(30, 0, 'a'), (30, SH, 'A'), (30, LK, 'A'), (30, LK | SH, 'a'), (2, SH, '!'), (2, LK, '1'), (3, SH, '@'), (43, SH, '|'), (53, SH, '?'), (57, 0, ' '), (28, 0, '\r'), (71, NU, '7'), (71, 0, ''), (46, CT, '\x03'), (14, 0, '\b')],
        1: [(3, SH, '"'), (4, SH, '£'), (43, 0, '#'), (86, 0, '\\'), (5, GR, '€'), (40, SH, '@'), (18, GR, 'é')],
        2: [(21, 0, 'z'), (44, 0, 'y'), (39, 0, 'ö'), (39, SH, 'Ö'), (39, LK, 'Ö'), (12, 0, 'ß'), (16, GR, '@'), (18, GR, '€'), (8, GR, '{'), (86, GR, '|'), (12, GR, '\\'), (27, GR, '~'), (53, SH, '_')],
        3: [(30, 0, 'a'), (31, 0, 'o'), (16, 0, "'"), (45, 0, 'q'), (44, 0, ';'), (53, 0, 'z'), (13, SH, '}')]}
for l, keys in want.items():
    text = subprocess.run([exe, str(l)], capture_output=True).stdout
    km = x.xkb_keymap_new_from_string(ctx, text, 1, 0)
    if not km: print('FAIL layout', l, 'does not compile'); bad += 1; continue
    for name, bit in ((b'Shift', 0), (b'Lock', 1), (b'Control', 2), (b'Mod1', 3), (b'Mod4', 6)):
        if x.xkb_keymap_mod_get_index(ctypes.c_void_p(km), name) != bit: print('FAIL modifier', name); bad += 1
    for code, mods, ch in keys:
        st = ctypes.c_void_p(x.xkb_state_new(ctypes.c_void_p(km)))
        x.xkb_state_update_mask(st, mods & ~(LK | NU), 0, mods & (LK | NU), 0, 0, 0)
        b = ctypes.create_string_buffer(16); x.xkb_state_key_get_utf8(st, code + 8, b, 16)
        if b.value.decode() != ch: print('FAIL layout', l, 'key', code, 'mods', mods, 'gives', repr(b.value.decode()), 'not', repr(ch)); bad += 1
print('keymaps: %d failed' % bad if bad else 'keymaps: ok'); sys.exit(bad != 0)
