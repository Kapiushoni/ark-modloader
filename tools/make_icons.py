"""Draws the PNG icons of the MODS panel (mods/arkml_modmenu/icons) and of the bundled mods (<mod>/icon.png).

usage: python -I tools/make_icons.py        (needs Pillow)
Shapes are drawn at 4x and scaled down for smooth edges.
"""
import math
import os

from PIL import Image, ImageDraw, ImageFont

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "mods")
S = 4  # supersampling
WHITE = (240, 248, 252, 255)
CYAN = (110, 215, 245, 255)


def canvas(size):
    img = Image.new("RGBA", (size * S, size * S), (0, 0, 0, 0))
    return img, ImageDraw.Draw(img)


def save(img, size, path):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    img.resize((size, size), Image.LANCZOS).save(path)
    print(os.path.relpath(path, ROOT))


def font(px):
    for name in ("arialbd.ttf", "DejaVuSans-Bold.ttf", "arial.ttf"):
        try:
            return ImageFont.truetype(name, px)
        except OSError:
            pass
    return ImageFont.load_default()


# ------------------------------------------------------------------ panel icons
def checkbox(on):
    n = 64
    img, d = canvas(n)
    m, w = 6 * S, 4 * S
    d.rounded_rectangle([m, m, n * S - m, n * S - m], radius=6 * S, fill=(8, 28, 38, 220), outline=CYAN, width=w)
    if on:
        pts = [(16 * S, 33 * S), (27 * S, 45 * S), (49 * S, 18 * S)]
        d.line(pts, fill=CYAN, width=7 * S, joint="curve")
        for p in (pts[0], pts[2]):
            d.ellipse([p[0] - 3.5 * S, p[1] - 3.5 * S, p[0] + 3.5 * S, p[1] + 3.5 * S], fill=CYAN)
    return img, n


def trash():
    n = 64
    img, d = canvas(n)
    c = WHITE
    d.rounded_rectangle([14 * S, 12 * S, 50 * S, 18 * S], radius=2 * S, fill=c)          # lid
    d.rounded_rectangle([26 * S, 7 * S, 38 * S, 13 * S], radius=2 * S, fill=c)           # handle
    d.polygon([(17 * S, 21 * S), (47 * S, 21 * S), (44 * S, 57 * S), (20 * S, 57 * S)], fill=c)  # bin
    for x in (25, 32, 39):                                                                # slots
        d.rounded_rectangle([(x - 1.5) * S, 26 * S, (x + 1.5) * S, 52 * S], radius=1.5 * S, fill=(0, 0, 0, 0))
    return img, n


def info():
    n = 64
    img, d = canvas(n)
    d.ellipse([5 * S, 5 * S, 59 * S, 59 * S], outline=CYAN, width=4 * S)
    d.ellipse([28.5 * S, 15 * S, 35.5 * S, 22 * S], fill=CYAN)
    d.rounded_rectangle([28.5 * S, 27 * S, 35.5 * S, 48 * S], radius=2 * S, fill=CYAN)
    return img, n


# ------------------------------------------------------------------ mod icons
def tile(top, bottom):
    n = 128
    img = Image.new("RGBA", (n * S, n * S), (0, 0, 0, 0))
    grad = Image.new("RGBA", (1, n * S))
    for y in range(n * S):
        t = y / (n * S - 1)
        grad.putpixel((0, y), tuple(int(top[i] + (bottom[i] - top[i]) * t) for i in range(3)) + (255,))
    grad = grad.resize((n * S, n * S))
    mask = Image.new("L", (n * S, n * S), 0)
    ImageDraw.Draw(mask).rounded_rectangle([0, 0, n * S - 1, n * S - 1], radius=14 * S, fill=255)
    img.paste(grad, (0, 0), mask)
    return img, ImageDraw.Draw(img), n


def P(*xy):  # 128-grid coordinates -> supersampled
    return [v * S for v in xy]


def icon_ui():
    img, d, n = tile((40, 120, 150), (14, 52, 70))
    for (x, y) in ((24, 24), (68, 24), (24, 68), (68, 68)):
        d.rounded_rectangle(P(x, y, x + 36, y + 36), radius=6 * S, fill=WHITE if (x, y) != (68, 68) else CYAN)
    return img, n


def icon_uilib():  # a window with a title bar and two controls
    img, d, n = tile((60, 100, 130), (20, 40, 56))
    d.rounded_rectangle(P(18, 24, 110, 104), radius=8 * S, fill=(14, 34, 44, 255), outline=WHITE, width=4 * S)
    d.rectangle(P(20, 26, 108, 42), fill=WHITE)
    d.rounded_rectangle(P(30, 54, 98, 66), radius=4 * S, fill=CYAN)
    d.rounded_rectangle(P(30, 76, 70, 90), radius=4 * S, outline=WHITE, width=3 * S)
    return img, n


def icon_cheat():
    img, d, n = tile((150, 70, 40), (70, 24, 14))
    pts = []
    for i in range(10):
        r = 46 if i % 2 == 0 else 19
        a = -math.pi / 2 + i * math.pi / 5
        pts.append((64 * S + r * S * math.cos(a), 66 * S + r * S * math.sin(a)))
    d.polygon(pts, fill=(255, 215, 90, 255))
    return img, n


def icon_hello():
    img, d, n = tile((70, 110, 160), (28, 44, 80))
    d.rounded_rectangle(P(18, 22, 110, 86), radius=16 * S, fill=WHITE)
    d.polygon(P(36, 84, 36, 108, 60, 84), fill=WHITE)
    f = font(40 * S)
    d.text((64 * S, 54 * S), "Hi!", font=f, fill=(28, 44, 80, 255), anchor="mm")
    return img, n


def icon_example():
    img, d, n = tile((60, 60, 70), (20, 22, 28))
    f = font(52 * S)
    d.text((64 * S, 66 * S), "</>", font=f, fill=CYAN, anchor="mm")
    return img, n


def icon_spawner():
    img, d, n = tile((100, 140, 60), (36, 62, 20))
    d.ellipse(P(36, 18, 92, 108), fill=(245, 236, 210, 255))  # egg
    for (x, y, r) in ((52, 46, 6), (74, 62, 8), (56, 82, 5), (78, 92, 4)):
        d.ellipse(P(x - r, y - r, x + r, y + r), fill=(120, 150, 70, 255))
    return img, n


def icon_teleport():
    img, d, n = tile((90, 60, 160), (30, 16, 70))
    for r, a in ((48, 90), (36, 150), (24, 210), (12, 255)):
        d.ellipse(P(64 - r, 64 - r * 0.8, 64 + r, 64 + r * 0.8), outline=(170, 230, 255, a), width=5 * S)
    return img, n


def icon_rates():
    img, d, n = tile((40, 130, 110), (12, 56, 46))
    for i, h in enumerate((30, 52, 74)):
        x = 26 + i * 28
        d.rounded_rectangle(P(x, 100 - h, x + 20, 100), radius=3 * S, fill=WHITE)
    d.line(P(22, 72, 50, 52, 74, 58, 106, 26), fill=(255, 215, 90, 255), width=6 * S, joint="curve")
    return img, n


def icon_i18n():  # a globe: outline, equator, two parallels, a meridian ellipse
    img, d, n = tile((190, 120, 60), (96, 46, 16))
    d.ellipse(P(18, 18, 110, 110), outline=WHITE, width=6 * S)
    d.ellipse(P(44, 18, 84, 110), outline=WHITE, width=5 * S)
    d.line(P(64, 18, 64, 110), fill=WHITE, width=5 * S)
    d.line(P(20, 64, 108, 64), fill=WHITE, width=5 * S)
    for y in (40, 88):
        half = math.sqrt(46 ** 2 - (y - 64) ** 2)
        d.line(P(64 - half + 3, y, 64 + half - 3, y), fill=WHITE, width=4 * S)
    return img, n


def icon_turbo():
    img, d, n = tile((200, 120, 40), (110, 50, 12))
    for i, y in enumerate((44, 64, 84)):
        d.rounded_rectangle(P(18 + i * 6, y - 4, 60 + i * 6, y + 4), radius=4 * S, fill=(255, 240, 200, 200))
    d.polygon(P(62, 30, 110, 64, 62, 98), fill=WHITE)
    return img, n


def icon_devtools():  # a magnifier over a bracket pair: inspect the game
    img, d, n = tile((70, 90, 110), (24, 32, 44))
    d.line(P(30, 34, 18, 64), fill=WHITE, width=6 * S)
    d.line(P(18, 64, 30, 94), fill=WHITE, width=6 * S)
    d.ellipse(P(42, 30, 92, 80), outline=WHITE, width=7 * S)
    d.line(P(84, 72, 110, 98), fill=WHITE, width=9 * S)
    return img, n


def icon_graphics():  # a mountain under a sun: the picture
    img, d, n = tile((60, 140, 190), (20, 50, 90))
    d.ellipse(P(78, 22, 104, 48), fill=(255, 220, 120))
    d.polygon(P(10, 100, 46, 46, 70, 78, 84, 62, 118, 100), fill=WHITE)
    return img, n


def main():
    ui = os.path.join(ROOT, "arkml_modmenu", "icons")
    for name, fn in (("check_on", lambda: checkbox(True)), ("check_off", lambda: checkbox(False)),
                     ("trash", trash), ("info", info)):
        img, n = fn()
        save(img, n, os.path.join(ui, name + ".png"))
    for folder, fn in (("arkml_modmenu", icon_ui), ("arkml_ui", icon_uilib), ("cheat_menu", icon_cheat), ("hello_menu", icon_hello),
                       ("example", icon_example), ("spawner", icon_spawner), ("teleport", icon_teleport),
                       ("rates", icon_rates), ("turbo_dodo", icon_turbo), ("arkml_i18n", icon_i18n), ("devtools", icon_devtools),
                       ("graphics", icon_graphics)):
        img, n = fn()
        save(img, n, os.path.join(ROOT, folder, "icon.png"))


if __name__ == "__main__":
    import sys
    if len(sys.argv) > 1:  # only these mods' icons: python -I tools/make_icons.py arkml_i18n
        for folder in sys.argv[1:]:
            img, n = globals()["icon_" + folder.replace("arkml_", "")]()
            save(img, n, os.path.join(ROOT, folder, "icon.png"))
    else:
        main()
