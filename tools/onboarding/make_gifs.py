"""Builds the first-launch presentation's animations (src/resources/onboarding/*.gif).

Each animation is made of real screenshots (tools/onboarding/src/: the app,
captured by CI; the inside of a Windows VM, provided by hand) with a drawn
mouse pointer that moves between the places to click and a small ripple on
each click. Run:  python3 tools/onboarding/make_gifs.py   (needs Pillow).
"""
import json, math, os
from PIL import Image, ImageDraw

HERE = os.path.dirname(os.path.abspath(__file__))
SRC = os.path.join(HERE, 'src')
OUT = os.path.join(HERE, '..', '..', 'src', 'resources', 'onboarding')
FPS = 15
FRAME_MS = 1000 // FPS

# Pointer: a plain arrow (white, dark outline), drawn here, tip at (0, 0).
ARROW = [(0, 0), (0, 17), (4, 13), (7, 20), (10, 19), (7, 12), (12, 12)]

def draw_pointer(im, x, y, scale=1.0):
    pts = [(x + px * scale, y + py * scale) for px, py in ARROW]
    d = ImageDraw.Draw(im)
    d.polygon(pts, fill=(255, 255, 255), outline=(20, 20, 20))
    d.line(pts + [pts[0]], fill=(20, 20, 20), width=max(1, round(scale)))

def draw_ripple(im, x, y, t):
    """t in 0..1: a ring that grows and fades where the click happened."""
    ov = Image.new('RGBA', im.size, (0, 0, 0, 0))
    d = ImageDraw.Draw(ov)
    r = 6 + 16 * t
    a = int(160 * (1 - t))
    d.ellipse((x - r, y - r, x + r, y + r), outline=(0, 120, 215, a), width=3)
    d.ellipse((x - 6, y - 6, x + 6, y + 6), fill=(0, 120, 215, int(90 * (1 - t))))
    im.alpha_composite(ov)

def ease(t):
    return 0.5 - 0.5 * math.cos(math.pi * t)

class Film:
    """Frames are (RGBA image, pointer position or None, duration ms)."""
    def __init__(self, crop, scale):
        self.crop, self.scale, self.frames, self.pos = crop, scale, [], None

    def _frame(self, base, extra=None, ms=FRAME_MS):
        im = base.copy()
        if extra: extra(im)
        if self.pos: draw_pointer(im, *self.pos, scale=1.0 / self.scale)
        self.frames.append((im, ms))

    def hold(self, base, ms):
        self._frame(base, ms=ms)

    def move(self, base, to, ms=700):
        start = self.pos or to
        n = max(1, ms // FRAME_MS)
        for i in range(1, n + 1):
            t = ease(i / n)
            self.pos = (start[0] + (to[0] - start[0]) * t, start[1] + (to[1] - start[1]) * t)
            self._frame(base)

    def click(self, base, double=False, after=None):
        x, y = self.pos
        for k in range(2 if double else 1):
            for i in range(4):
                self._frame(base, lambda im, i=i: draw_ripple(im, x, y, i / 4))
        if after is not None:
            for i in range(4, 7):
                self._frame(after, lambda im, i=i: draw_ripple(im, x, y, i / 7))

    def save(self, name):
        os.makedirs(OUT, exist_ok=True)
        out = []
        for im, ms in self.frames:
            im = im.crop(self.crop)
            if self.scale != 1.0:
                im = im.resize((round(im.width * self.scale), round(im.height * self.scale)), Image.LANCZOS)
            out.append((im.convert('RGB'), ms))
        # One shared palette (from the first frame) keeps frames consistent and small.
        pal = out[0][0].quantize(colors=255, method=Image.MEDIANCUT)
        frames = [im.quantize(palette=pal, dither=Image.Dither.NONE) for im, _ in out]
        path = os.path.join(OUT, name)
        frames[0].save(path, save_all=True, append_images=frames[1:], loop=0,
                       duration=[ms for _, ms in out], optimize=True, disposal=1)
        print(f'{name}: {len(frames)} frames, {frames[0].size[0]}x{frames[0].size[1]}, {os.path.getsize(path) // 1024} KB')

def load(name):
    return Image.open(os.path.join(SRC, name)).convert('RGBA')

def rects():
    p = os.path.join(SRC, 'rects.json')
    return json.load(open(p)) if os.path.exists(p) else {}

def center(r):
    x, y, w, h = r
    return (x + w / 2, y + h / 2)

def guest_tools():
    """In a Windows VM: This PC -> the HYPRV_TOOLS disc -> HyprV-Guest-Tools-Setup -> done."""
    a = load('vm-this-pc.png')
    b = load('vm-tools-disc.png')
    f = Film(crop=(0, 0, 1320, 720), scale=0.8)
    f.pos = (760, 560)
    f.hold(a, 800)
    f.move(a, (1150, 272), 900)
    f.hold(a, 250)
    f.click(a, double=True, after=b)
    f.hold(b, 500)
    f.move(b, (620, 256), 800)
    f.hold(b, 250)
    done_path = os.path.join(SRC, 'agent-done.png')
    if os.path.exists(done_path):
        box = Image.open(done_path).convert('RGBA')
        c = b.copy()
        bx, by = 960 - box.width // 2 - 300, 300
        c.alpha_composite(box, (bx, by))
        ok = rects().get('agent-ok')
        ok_pos = (bx + ok[0] + ok[2] / 2, by + ok[1] + ok[3] / 2) if ok else (bx + box.width - 60, by + box.height - 28)
        f.click(b, double=True, after=c)
        f.hold(c, 600)
        f.move(c, ok_pos, 700)
        f.hold(c, 250)
        f.click(c, after=b)
    else:
        f.click(b, double=True)
    f.hold(b, 1500)
    f.save('guest-tools.gif')

def desktop(size):
    """A plain dark desktop behind the windows (no wallpaper from anyone)."""
    w, h = size
    top, bot = (27, 31, 42), (44, 49, 62)
    im = Image.new('RGBA', size)
    d = ImageDraw.Draw(im)
    for y in range(h):
        t = y / max(1, h - 1)
        d.line((0, y, w, y), fill=tuple(round(a + (b - a) * t) for a, b in zip(top, bot)) + (255,))
    return im

def with_shadow(canvas, win, pos):
    sh = Image.new('RGBA', (win.width + 40, win.height + 40), (0, 0, 0, 0))
    ImageDraw.Draw(sh).rectangle((20, 24, 20 + win.width, 24 + win.height), fill=(0, 0, 0, 110))
    from PIL import ImageFilter
    sh = sh.filter(ImageFilter.GaussianBlur(12))
    canvas.alpha_composite(sh, (pos[0] - 20, pos[1] - 20))
    canvas.alpha_composite(win, pos)
    ImageDraw.Draw(canvas).rectangle((pos[0] - 1, pos[1] - 1, pos[0] + win.width, pos[1] + win.height), outline=(80, 86, 100, 255))

# Remote Desktop area of the VM tab in app-tabs-0.png (left, top, right, bottom). The CI test VM
# has no OS (firmware boot screen); a real Windows desktop (vm-desktop.png) is shown there
# instead, letterboxed on the app's background like HyprV does for a fixed-size session.
SESSION = (197, 40, 1115, 808)


def with_desktop(win):
    p = os.path.join(SRC, 'vm-desktop.png')
    if not os.path.exists(p):
        return win
    out = win.copy()
    x0, y0, x1, y1 = SESSION
    w, h = x1 - x0, y1 - y0
    ImageDraw.Draw(out).rectangle((x0, y0, x1 - 1, y1 - 1), fill=out.getpixel((x0 - 6, y0 + 10)))
    dsk = Image.open(p).convert('RGBA')
    k = min(w / dsk.width, h / dsk.height)
    dsk = dsk.resize((round(dsk.width * k), round(dsk.height * k)), Image.LANCZOS)
    out.alpha_composite(dsk, (x0 + (w - dsk.width) // 2, y0 + (h - dsk.height) // 2))
    return out


def tabs():
    """Tabs: grab a VM's tab, drag it out of the tab bar, release: it opens in its own window."""
    main = with_desktop(load('app-tabs-0.png'))
    home = load('app-tabs-home.png')        # same window, host tab only, same VMs
    r = rects()['tabs-vmtab']               # x, y, w, h of the VM tab in app-tabs-0.png
    tx, ty, tw, th = r
    # The torn-off window: the VM tab alone in its strip.
    torn = main.copy()
    strip_bg = torn.getpixel((torn.width - 260, 16))
    d = ImageDraw.Draw(torn)
    tab = main.crop((tx, 0, tx + tw, 33))
    plus = main.crop((tx + tw + 4, 0, tx + tw + 40, 33))
    d.rectangle((56, 0, tx + tw + 60, 32), fill=strip_bg)
    torn.alpha_composite(tab, (56, 0))
    torn.alpha_composite(plus, (56 + tw + 4, 0))
    torn = torn.resize((round(torn.width * 0.55), round(torn.height * 0.55)), Image.LANCZOS)

    W = (main.width + 120, main.height + 110)
    at = (40, 30)
    def scene(win, extra=None):
        c = desktop(W)
        with_shadow(c, win, at)
        if extra: extra(c)
        return c
    base = scene(main)
    f = Film(crop=(0, 0, W[0], W[1]), scale=0.68)
    f.pos = (980, 560)
    f.hold(base, 700)
    grab = (at[0] + tx + tw / 2, at[1] + ty + th / 2)
    f.move(base, grab, 800)
    f.hold(base, 200)
    f.click(base)
    # Drag: the tab follows the pointer.
    ghost = tab.copy()
    ghost.putalpha(ghost.getchannel('A').point(lambda v: v * 0.85))
    drop = (700, 440)
    n = 900 // FRAME_MS
    for i in range(1, n + 1):
        t = ease(i / n)
        f.pos = (grab[0] + (drop[0] - grab[0]) * t, grab[1] + (drop[1] - grab[1]) * t)
        gx, gy = f.pos[0] - tw / 2, f.pos[1] - th / 2
        f._frame(scene(main, lambda c, gx=gx, gy=gy: c.alpha_composite(ghost, (round(gx), round(gy)))))
    # Release: the main window keeps the host tab; the VM opens in its own window.
    tpos = (round(drop[0] - (56 + tw / 2) * 0.55), round(drop[1] - 16 * 0.55))
    after = scene(home, lambda c: with_shadow(c, torn, tpos))
    f.click(after)
    f.hold(after, 2200)
    f.save('tabs.gif')

def clone():
    """Right-click a VM in the left panel, Clone..., Clone: the copy appears in the list."""
    a, b, c, d = (load('app-clone-%d.png' % i) for i in range(4))
    R = rects()
    f = Film(crop=(0, 0, 1060, 818), scale=0.9)
    f.pos = (560, 330)
    f.hold(a, 700)
    f.move(a, center(R['clone-railitem']), 800)
    f.hold(a, 200)
    f.click(a, after=b)
    f.hold(b, 500)
    f.move(b, center(R['clone-menuitem']), 700)
    f.hold(b, 200)
    f.click(b, after=c)
    f.hold(c, 900)
    f.move(c, center(R['clone-button']), 800)
    f.hold(c, 250)
    f.click(c, after=d)
    f.hold(d, 2200)
    f.save('clone.gif')

if __name__ == '__main__':
    tabs()
    clone()
    guest_tools()
