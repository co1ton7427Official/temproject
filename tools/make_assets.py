"""Generate the runtime UI assets the plugin expects but the repo ships without.

Creates:
  resource/bg.png   - menu background image (Plugin loads <dir>/bg.png)
  resource/font.ttf - CJK-capable UI font (Plugin loads <dir>/font.ttf)
  resource/nickname.txt - bot nickname pool
  resource/proxy.txt    - empty proxy list
"""
import os
import shutil

from PIL import Image, ImageDraw

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
RES = os.path.join(ROOT, "resource")


def make_background(path: str, size=(1280, 800), palette=None) -> None:
    """Smooth vertical gradient with a soft corner glow, as a menu backdrop.

    Deliberately has no grid or hard edges: a tiled grid reads as a visible
    rectangular artifact once the image is scaled/offset inside the menu window.
    """
    w, h = size
    pal = palette or ((55, 30, 95), (18, 38, 48), (120, 190, 255))
    warm, cool, accent = pal

    img = Image.new("RGB", (w, h), cool)
    px = img.load()
    for y in range(h):
        # smooth vertical ramp, no banding
        t = y / max(1, h - 1)
        base = 16 + 34 * t
        for x in range(w):
            d = (x / w) * 0.5 + t * 0.5
            r = base * 0.7 + warm[0] * d
            g = base * 0.85 + warm[1] * d
            b = base * 1.3 + warm[2] * d
            px[x, y] = (min(int(r), 255), min(int(g), 255), min(int(b), 255))

    # one soft radial glow, blended additively so there is no visible ellipse edge
    glow = Image.new("RGBA", (w, h), (0, 0, 0, 0))
    gd = ImageDraw.Draw(glow)
    cx, cy = int(w * 0.28), int(h * 0.22)
    max_r = int(min(w, h) * 0.85)
    steps = 96
    for i in range(steps, 0, -1):
        radius = int(max_r * i / steps)
        # quadratic falloff -> no hard ring
        falloff = (1.0 - i / steps) ** 2
        alpha = int(16 * falloff)
        if alpha <= 0:
            continue
        gd.ellipse([cx - radius, cy - radius, cx + radius, cy + radius],
                   fill=(accent[0], accent[1], accent[2], alpha))

    img = Image.alpha_composite(img.convert("RGBA"), glow).convert("RGB")

    # blur away any residual banding so the backdrop is perfectly smooth
    from PIL import ImageFilter
    img = img.filter(ImageFilter.GaussianBlur(radius=8))

    img.save(path, "PNG", optimize=True)
    print(f"wrote {path} ({w}x{h})")


def find_cjk_font() -> str | None:
    # Only real TrueType (.ttf) files: ImGui's stb_truetype cannot parse .ttc
    # font collections, so the default font would silently be used instead.
    candidates = [
        r"C:\Windows\Fonts\Deng.ttf",
        r"C:\Windows\Fonts\simhei.ttf",
        r"C:\Windows\Fonts\simkai.ttf",
        r"C:\Windows\Fonts\NotoSansSC-VF.ttf",
        r"C:\Windows\Fonts\SIMYOU.TTF",
    ]
    for c in candidates:
        if os.path.exists(c):
            return c
    return None


def make_font(path: str) -> None:
    src = find_cjk_font()
    if not src:
        print("no CJK .ttf font found on this machine; skipping font.ttf")
        return
    shutil.copyfile(src, path)
    print(f"wrote {path} (copied from {src}, {os.path.getsize(path)} bytes)")


def make_text_files() -> None:
    nick = os.path.join(RES, "nickname.txt")
    names = [
        "ChenWei", "LiNa", "WangFang", "ZhaoLei", "SunJie",
        "ZhouTao", "WuMing", "ZhengHao", "FengYu", "XuKai",
        "LinXiao", "HeJun", "GuoRui", "MaLin", "GaoYang",
    ]
    with open(nick, "w", encoding="utf-8", newline="\n") as fh:
        fh.write("\n".join(names) + "\n")
    print(f"wrote {nick} ({len(names)} entries)")

    proxy = os.path.join(RES, "proxy.txt")
    with open(proxy, "w", encoding="utf-8", newline="\n") as fh:
        fh.write("")
    print(f"wrote {proxy} (empty proxy list)")


if __name__ == "__main__":
    os.makedirs(RES, exist_ok=True)
    make_background(os.path.join(RES, "bg.png"))
    make_background(os.path.join(RES, "bg2.png"),
                    palette=((20, 70, 70), (16, 40, 30), (120, 255, 200)))
    make_background(os.path.join(RES, "bg3.png"),
                    palette=((95, 30, 55), (40, 16, 26), (255, 150, 190)))
    make_font(os.path.join(RES, "font.ttf"))
    make_text_files()
