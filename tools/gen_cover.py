# -*- coding: utf-8 -*-
"""Generate a PNG cover image for the M5Burner firmware page (stdlib only)."""
import struct, zlib, os

W, H = 640, 360

def color565(r, g, b):
    return (r, g, b)

BG      = color565(9, 13, 20)
PANEL   = color565(22, 30, 42)
BLOW    = color565(255, 165, 55)
DRAW    = color565(55, 205, 230)
DIM     = color565(100, 115, 130)
PURPLE  = color565(190, 130, 255)
WHITE   = color565(240, 245, 250)
GREEN   = color565(90, 220, 130)

buf = bytearray(W * H * 3)

def px(x, y, c):
    if 0 <= x < W and 0 <= y < H:
        i = (y * W + x) * 3
        buf[i], buf[i + 1], buf[i + 2] = c

def rect(x, y, w, h, c):
    for yy in range(y, y + h):
        for xx in range(x, x + w):
            px(xx, yy, c)

def roundrect(x, y, w, h, r, c):
    for yy in range(y, y + h):
        for xx in range(x, x + w):
            dx = max(x + r - xx, 0, xx - (x + w - 1 - r))
            dy = max(y + r - yy, 0, yy - (y + h - 1 - r))
            if dx * dx + dy * dy <= r * r:
                px(xx, yy, c)

def outline(x, y, w, h, r, c, t=2):
    for yy in range(y, y + h):
        for xx in range(x, x + w):
            dx = max(x + r - xx, 0, xx - (x + w - 1 - r))
            dy = max(y + r - yy, 0, yy - (y + h - 1 - r))
            d = dx * dx + dy * dy
            if d <= r * r and d >= (r - t) * (r - t):
                px(xx, yy, c)

FONT = {
 'A':['01110','10001','10001','11111','10001','10001','10001'],
 'B':['11110','10001','10001','11110','10001','10001','11110'],
 'C':['01111','10000','10000','10000','10000','10000','01111'],
 'D':['11110','10001','10001','10001','10001','10001','11110'],
 'E':['11111','10000','10000','11110','10000','10000','11111'],
 'F':['11111','10000','10000','11110','10000','10000','10000'],
 'G':['01111','10000','10000','10111','10001','10001','01111'],
 'H':['10001','10001','10001','11111','10001','10001','10001'],
 'I':['11111','00100','00100','00100','00100','00100','11111'],
 'J':['00111','00010','00010','00010','00010','10010','01100'],
 'K':['10001','10010','10100','11000','10100','10010','10001'],
 'L':['10000','10000','10000','10000','10000','10000','11111'],
 'M':['10001','11011','10101','10101','10001','10001','10001'],
 'N':['10001','11001','10101','10011','10001','10001','10001'],
 'O':['01110','10001','10001','10001','10001','10001','01110'],
 'P':['11110','10001','10001','11110','10000','10000','10000'],
 'Q':['01110','10001','10001','10001','10101','10010','01101'],
 'R':['11110','10001','10001','11110','10100','10010','10001'],
 'S':['01111','10000','10000','01110','00001','00001','11110'],
 'T':['11111','00100','00100','00100','00100','00100','00100'],
 'U':['10001','10001','10001','10001','10001','10001','01110'],
 'V':['10001','10001','10001','10001','10001','01010','00100'],
 'W':['10001','10001','10001','10101','10101','10101','01010'],
 'X':['10001','10001','01010','00100','01010','10001','10001'],
 'Y':['10001','10001','01010','00100','00100','00100','00100'],
 'Z':['11111','00001','00010','00100','01000','10000','11111'],
 '0':['01110','10001','10011','10101','11001','10001','01110'],
 '1':['00100','01100','00100','00100','00100','00100','01110'],
 '2':['01110','10001','00001','00010','00100','01000','11111'],
 '.':['00000','00000','00000','00000','00000','00110','00110'],
 '-':['00000','00000','00000','11111','00000','00000','00000'],
 ' ':['00000']*7,
}

def text(s, x, y, scale, c):
    cx = x
    for ch in s.upper():
        glyph = FONT.get(ch, FONT[' '])
        for gy, row in enumerate(glyph):
            for gx, bit in enumerate(row):
                if bit == '1':
                    rect(cx + gx * scale, y + gy * scale, scale, scale, c)
        cx += (len(glyph[0]) + 1) * scale

rect(0, 0, W, H, BG)
rect(0, 0, W, 58, PANEL)
text('HARMONICA', 24, 12, 5, BLOW)
text('CARDPUTER ADV', 24, 244, 3, WHITE)
text('10 HOLE  /  PADDY TUNING', 300, 250, 2, DIM)
roundrect(530, 12, 88, 34, 7, PURPLE)
text('V2', 553, 20, 3, BG)

for i in range(10):
    x = 24 + i * 60
    r = 255 - i * 20
    g = 165 + i * 4
    b = 55 + i * 17
    rect(x, 58, 60, 5, (r, g, b))
    rect(x, 233, 60, 5, (r, g, b))

for i in range(10):
    x = 30 + i * 60
    y = 80
    if i == 2:
        roundrect(x, y, 44, 38, 7, BLOW)
        text(str(i + 1) if i < 9 else '0', x + 17, y + 10, 3, BG)
    else:
        roundrect(x, y, 44, 38, 7, PANEL)
        outline(x, y, 44, 38, 7, BLOW)
        text(str(i + 1) if i < 9 else '0', x + 17, y + 10, 3, BLOW)
    text(['C','E','A','C','E','G','C','E','G','C'][i], x + 16, y + 52, 2, DIM)

for i in range(10):
    x = 30 + i * 60
    y = 158
    roundrect(x, y, 44, 38, 7, PANEL)
    outline(x, y, 44, 38, 7, DRAW)
    text('QWERTYUIOP'[i], x + 17, y + 10, 3, DRAW)
    text(['D','G','B','D','F','A','B','D','F','A'][i], x + 16, y + 52, 2, DIM)

text('PLAY  A4', 30, 288, 3, GREEN)

out = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'build', 'cover.png')
out = os.path.abspath(out)

def chunk(tag, data):
    return struct.pack('>I', len(data)) + tag + data + struct.pack('>I', zlib.crc32(tag + data) & 0xffffffff)

raw = bytearray()
for y in range(H):
    raw.append(0)
    raw.extend(buf[y * W * 3:(y + 1) * W * 3])

png = b'\x89PNG\r\n\x1a\n'
png += chunk(b'IHDR', struct.pack('>IIBBBBB', W, H, 8, 2, 0, 0, 0))
png += chunk(b'IDAT', zlib.compress(bytes(raw), 9))
png += chunk(b'IEND', b'')
open(out, 'wb').write(png)
print('cover written:', out, os.path.getsize(out), 'bytes')
