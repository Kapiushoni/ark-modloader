"""Launcher icon of AmberInstaller: an amber gem with a down arrow (install). Needs Pillow."""
import os
from PIL import Image, ImageDraw

HERE = os.path.dirname(os.path.abspath(__file__))
SIZES = {"mdpi": 48, "hdpi": 72, "xhdpi": 96, "xxhdpi": 144, "xxxhdpi": 192}
S = 8  # supersampling


def icon(n):
    big = n * S
    img = Image.new("RGBA", (big, big), (0, 0, 0, 0))
    d = ImageDraw.Draw(img)
    u = big / 100
    d.ellipse((2 * u, 2 * u, 98 * u, 98 * u), fill=(24, 30, 38))
    gem = [(50, 12), (80, 32), (80, 68), (50, 88), (20, 68), (20, 32)]
    d.polygon([(x * u, y * u) for x, y in gem], fill=(255, 176, 32))
    d.polygon([(x * u, y * u) for x, y in [(50, 12), (80, 32), (50, 44), (20, 32)]], fill=(255, 210, 110))
    d.polygon([(x * u, y * u) for x, y in [(50, 44), (80, 32), (80, 68), (50, 88)]], fill=(220, 132, 10))
    w = 7 * u
    d.line((50 * u, 34 * u, 50 * u, 66 * u), fill=(26, 18, 5), width=int(w))
    d.polygon([(x * u, y * u) for x, y in [(37, 56), (63, 56), (50, 72)]], fill=(26, 18, 5))
    return img.resize((n, n), Image.LANCZOS)


for name, n in SIZES.items():
    out = os.path.join(HERE, "res", "mipmap-" + name, "ic_launcher.png")
    os.makedirs(os.path.dirname(out), exist_ok=True)
    icon(n).save(out)
    print(out)
