"""Builds the first-launch presentation videos (src/resources/onboarding/*.mp4).

Sources (tools/onboarding/src):
  app-*.png   HyprV Hardnd windows captured by the CI build (English UI).
              The *-en / app-tabs-vm versions used here have the details panel
              of a VM running the guest tools (heartbeat, system name), and
              app-tabs-vm.png a real Windows 11 desktop in the session.
  vm-*.png    The screen of a Windows 11 VM (1280x800), Explorer texts put in
              English the way Windows writes them.
  rects.json  Where things are in the app captures (printed by CI).

Each slide is drawn frame by frame (Pillow + cairo for the pointer), then
encoded once to H.264 (MP4, 30 fps) by ffmpeg. Windows are drawn like Windows
11 draws them: rounded corners, a thin border and a soft shadow, so nothing of
what was behind them when they were captured shows.

    python3 tools/onboarding/make_videos.py
"""
import json
import math
import os
import subprocess

import cairocffi as cairo
from PIL import Image, ImageChops, ImageDraw, ImageFilter

HERE = os.path.dirname(os.path.abspath(__file__))
SRC = os.path.join(HERE, 'src')
OUT = os.path.join(HERE, '..', '..', 'src', 'resources', 'onboarding')
W, H = 1600, 1000
FPS = 30
RECTS = json.load(open(os.path.join(SRC, 'rects.json')))


def load(name):
    return Image.open(os.path.join(SRC, name)).convert('RGB')


# ---------------------------------------------------------------- drawing kit

def backdrop():
    """Dark, slightly blue gradient: a neutral desktop behind the windows."""
    top, bottom = (28, 32, 44), (16, 18, 26)
    g = Image.new('RGB', (1, H))
    for y in range(H):
        t = y / (H - 1)
        g.putpixel((0, y), tuple(round(a + (b - a) * t) for a, b in zip(top, bottom)))
    return g.resize((W, H)).convert('RGBA')


def rounded_mask(size, radius, ss=4):
    w, h = size
    m = Image.new('L', (w * ss, h * ss), 0)
    ImageDraw.Draw(m).rounded_rectangle((0, 0, w * ss - 1, h * ss - 1), radius * ss, fill=255)
    return m.resize(size, Image.LANCZOS)


def window(img, radius=8, trim=1):
    """A captured window as Windows 11 shows it. `trim` drops the capture's
    outer pixel ring (the frame bounds include the border and, at the
    corners, what was behind the window)."""
    if trim:
        img = img.crop((trim, trim, img.width - trim, img.height - trim))
    rgba = img.convert('RGBA')
    mask = rounded_mask(rgba.size, radius)
    rgba.putalpha(mask)
    # 1 px border, light on dark windows (as Windows 11 draws it).
    border = Image.new('RGBA', rgba.size, (255, 255, 255, 0))
    ss = 4
    bm = Image.new('L', (rgba.width * ss, rgba.height * ss), 0)
    ImageDraw.Draw(bm).rounded_rectangle((0, 0, rgba.width * ss - 1, rgba.height * ss - 1), radius * ss,
                                          outline=255, width=ss)
    bm = bm.resize(rgba.size, Image.LANCZOS).point(lambda v: v * 40 // 255)
    border.putalpha(bm)
    return Image.alpha_composite(rgba, border)


def shadow(win, blur=28, spread_alpha=120):
    """Soft drop shadow of a window, drawn at quarter size (cheap, smooth)."""
    pad = blur * 2
    a = win.getchannel('A').point(lambda v: spread_alpha if v > 0 else 0)
    q = Image.new('L', (win.width + pad * 2, win.height + pad * 2), 0)
    q.paste(a, (pad, pad))
    small = q.resize((q.width // 4, q.height // 4), Image.BILINEAR).filter(ImageFilter.GaussianBlur(blur / 4))
    s = small.resize(q.size, Image.BILINEAR)
    out = Image.new('RGBA', q.size, (0, 0, 0, 0))
    out.putalpha(s)
    return out, pad


class Sprite:
    """A window placed on the canvas: image + shadow, at a given scale."""

    def __init__(self, img, scale=1.0):
        self.cache = {}
        self.set(img, scale)

    def set(self, img, scale=1.0):
        if scale != 1.0:
            img = img.resize((round(img.width * scale), round(img.height * scale)), Image.LANCZOS)
        self.img = img
        self.sh, self.pad = shadow(img)
        self.cache = {}

    def draw(self, canvas, x, y, opacity=1.0, scale=1.0):
        img, sh, pad = self.img, self.sh, self.pad
        if abs(scale - 1.0) > 1e-3:
            key = round(scale, 3)
            if key not in self.cache:
                self.cache[key] = (img.resize((round(img.width * scale), round(img.height * scale)), Image.LANCZOS),
                                   sh.resize((round(sh.width * scale), round(sh.height * scale)), Image.BILINEAR))
            img, sh = self.cache[key]
            pad = round(pad * scale)
        if opacity < 1.0:
            img = img.copy(); img.putalpha(img.getchannel('A').point(lambda v: round(v * opacity)))
            sh = sh.copy(); sh.putalpha(sh.getchannel('A').point(lambda v: round(v * opacity)))
        canvas.alpha_composite(sh, (round(x) - pad, round(y) - pad + 10))
        canvas.alpha_composite(img, (round(x), round(y)))


def pointer(scale=1.2):
    """The Windows arrow pointer (white, black outline), antialiased."""
    pts = [(0, 0), (0, 17), (4, 13), (7, 20), (10, 19), (7, 12), (12, 12)]
    s = scale * 2
    wpx, hpx = int(16 * s) + 4, int(24 * s) + 4
    surf = cairo.ImageSurface(cairo.FORMAT_ARGB32, wpx, hpx)
    cr = cairo.Context(surf)
    cr.translate(1.5, 1.5)
    cr.scale(s, s)
    cr.move_to(*pts[0])
    for p in pts[1:]:
        cr.line_to(*p)
    cr.close_path()
    cr.set_source_rgb(1, 1, 1)
    cr.fill_preserve()
    cr.set_line_width(1.0)
    cr.set_line_join(cairo.LINE_JOIN_MITER)
    cr.set_source_rgb(0, 0, 0)
    cr.stroke()
    buf = bytes(surf.get_data())
    img = Image.frombuffer('RGBA', (wpx, hpx), buf, 'raw', 'BGRA', 0, 1)
    return img.resize((wpx // 2, hpx // 2), Image.LANCZOS)


POINTER = pointer()


def ring(radius, alpha):
    """Click feedback: a soft ring around the pointer tip."""
    size = int(radius * 2 + 8)
    surf = cairo.ImageSurface(cairo.FORMAT_ARGB32, size, size)
    cr = cairo.Context(surf)
    cr.arc(size / 2, size / 2, radius, 0, 2 * math.pi)
    cr.set_source_rgba(0.38, 0.68, 1.0, alpha)
    cr.set_line_width(3)
    cr.stroke()
    buf = bytes(surf.get_data())
    return Image.frombuffer('RGBA', (size, size), buf, 'raw', 'BGRA', 0, 1)


def ease(t):
    t = min(max(t, 0.0), 1.0)
    return t * t * (3 - 2 * t)


def lerp(a, b, t):
    return a + (b - a) * t


class Film:
    """Frame list with a pointer and click rings drawn over each frame."""

    def __init__(self):
        self.frames = []
        self.cursor = (W * 0.75, H * 0.8)
        self.clicks = []   # (frame index, x, y)

    def add(self, canvas, cursor=None):
        if cursor is not None:
            self.cursor = cursor
        self.frames.append((canvas, self.cursor))

    def click(self):
        self.clicks.append((len(self.frames), *self.cursor))

    def render(self):
        out = []
        dur = int(FPS * 0.45)
        for i, (canvas, (cx, cy)) in enumerate(self.frames):
            f = canvas.copy()
            for (ci, x, y) in self.clicks:
                k = i - ci
                if 0 <= k < dur:
                    t = k / dur
                    r = ring(8 + 18 * ease(t), 0.85 * (1 - t))
                    f.alpha_composite(r, (round(x - r.width / 2), round(y - r.height / 2)))
            f.alpha_composite(POINTER, (round(cx), round(cy)))
            out.append(f)
        return out


def encode(frames, name, loop_fade=0.5):
    """H.264, yuv420p (plays everywhere Windows has its H.264 decoder).
    The last frames cross-fade into the first one so the loop is seamless."""
    n = int(FPS * loop_fade)
    first, last = frames[0], frames[-1]
    for k in range(n):
        frames.append(Image.blend(last, first, (k + 1) / n))
    path = os.path.join(OUT, name)
    p = subprocess.Popen(['ffmpeg', '-y', '-loglevel', 'error', '-f', 'rawvideo', '-pix_fmt', 'rgb24',
                          '-s', f'{W}x{H}', '-r', str(FPS), '-i', '-',
                          '-c:v', 'libx264', '-preset', 'slow', '-crf', '18', '-tune', 'animation',
                          '-pix_fmt', 'yuv420p', '-movflags', '+faststart', path], stdin=subprocess.PIPE)
    for f in frames:
        p.stdin.write(f.convert('RGB').tobytes())
    p.stdin.close()
    if p.wait() != 0:
        raise SystemExit('ffmpeg failed for ' + name)
    print(name, len(frames), 'frames,', os.path.getsize(path), 'bytes')


def hold(film, base, seconds, cursor=None):
    for _ in range(int(FPS * seconds)):
        film.add(base, cursor)


def move(film, base_fn, to, seconds):
    """Pointer glides to `to`; base_fn(t) gives the canvas for progress t."""
    x0, y0 = film.cursor
    n = max(1, int(FPS * seconds))
    for i in range(1, n + 1):
        t = ease(i / n)
        film.add(base_fn(i / n), (lerp(x0, to[0], t), lerp(y0, to[1], t)))


# ---------------------------------------------------------------- slide 1: tabs

def torn_strip(img):
    """A torn-out window holds only the moved tab (no host tab)."""
    out = img.copy()
    bg = out.getpixel((470, 16))
    ImageDraw.Draw(out).rectangle((50, 0, 470, 33), fill=bg)
    out.paste(img.crop((180, 0, 384, 34)), (58, 0))
    out.paste(img.crop((395, 0, 420, 34)), (58 + (395 - 180), 0))
    return out


def tabs():
    vm_img = load('app-tabs-vm.png')
    home_img = load('app-tabs-home-en.png')
    m = 0.9
    main_vm = Sprite(window(vm_img), m)
    main_home = Sprite(window(home_img), m)
    ts = 0.54
    torn = Sprite(window(torn_strip(vm_img)), ts)
    bg = backdrop()
    mx = (W - main_vm.img.width) / 2
    my = 70
    tx, ty, tw, th = RECTS['tabs-vmtab']
    tab_c = (mx + (tx - 1 + tw / 2) * m, my + (ty - 1 + th / 2) * m)
    ghost = vm_img.crop((180, 0, 384, 34)).convert('RGBA')
    ghost = ghost.resize((round(ghost.width * m), round(ghost.height * m)), Image.LANCZOS)
    ghost.putalpha(200)

    def scene(main, extra=None):
        c = bg.copy()
        main.draw(c, mx, my)
        if extra:
            extra(c)
        return c

    film = Film()
    film.cursor = (mx + 700 * m, my + 520 * m)
    s_vm = scene(main_vm)
    hold(film, s_vm, 0.8)
    move(film, lambda t: s_vm, (tab_c[0] - 20, tab_c[1] - 4), 0.9)
    hold(film, s_vm, 0.25)
    film.click()
    # Drag: the tab follows the pointer out of the tab bar.
    drop = (mx + 600 * m, my + 430 * m)
    start = film.cursor
    n = int(FPS * 1.3)
    for i in range(1, n + 1):
        t = ease(i / n)
        cx, cy = lerp(start[0], drop[0], t), lerp(start[1], drop[1], t)

        def g(c, cx=cx, cy=cy):
            c.alpha_composite(ghost, (round(cx - ghost.width / 2 + 20), round(cy - ghost.height / 2 + 4)))
        film.add(scene(main_vm, g), (cx, cy))
    hold(film, film.frames[-1][0], 0.2)
    # Release: the tab opens in its own window, under the pointer.
    tdx = (58 + 102) * ts
    tdy = 16 * ts
    px, py = drop[0] + 20 - tdx, drop[1] + 4 - tdy
    s_home = scene(main_home)
    n = int(FPS * 0.35)
    for i in range(1, n + 1):
        t = ease(i / n)
        c = s_home.copy()
        sc = lerp(0.94, 1.0, t)
        torn.draw(c, px + torn.img.width * (1 - sc) / 2, py + torn.img.height * (1 - sc) / 2, opacity=t, scale=sc)
        film.add(c)
    final = s_home.copy()
    torn.draw(final, px, py)
    move(film, lambda t: final, (px + torn.img.width * 0.55, py + torn.img.height * 0.62), 0.8)
    hold(film, final, 2.4)
    encode(film.render(), 'tabs.mp4')


# ---------------------------------------------------------------- slide 2: clone

def clone():
    imgs = [Sprite(window(load(f'app-clone-{i}-en.png'))) for i in range(4)]
    bg = backdrop()
    ox = (W - imgs[0].img.width) / 2
    oy = (H - imgs[0].img.height) / 2 - 10
    scenes = []
    for s in imgs:
        c = bg.copy()
        s.draw(c, ox, oy)
        scenes.append(c)

    def at(name, fx=0.5, fy=0.5):
        x, y, w, h = RECTS[name]
        return (ox + x - 1 + w * fx, oy + y - 1 + h * fy)

    film = Film()
    film.cursor = (ox + 760, oy + 560)
    hold(film, scenes[0], 0.8)
    move(film, lambda t: scenes[0], at('clone-railitem', 0.35), 0.9)
    hold(film, scenes[0], 0.2)
    film.click()                       # right-click: the menu opens
    hold(film, scenes[1], 0.9)
    move(film, lambda t: scenes[1], at('clone-menuitem', 0.3), 0.7)
    hold(film, scenes[1], 0.2)
    film.click()
    hold(film, scenes[2], 1.6)         # the Clone dialog
    move(film, lambda t: scenes[2], at('clone-button'), 0.9)
    hold(film, scenes[2], 0.2)
    film.click()
    hold(film, scenes[3], 0.3)
    move(film, lambda t: scenes[3], (ox + 760, oy + 560), 0.8)
    hold(film, scenes[3], 2.2)
    encode(film.render(), 'clone.mp4')


# ---------------------------------------------------------------- slide 3: guest tools

def guest_tools():
    bg = backdrop()
    vx, vy = (W - 1280) // 2, (H - 800) // 2

    def screen(name):
        c = bg.copy()
        s = Sprite(window(load(name), radius=6, trim=0))
        s.draw(c, vx, vy)
        return c

    this_pc, disc, done = screen('vm-this-pc.png'), screen('vm-tools-disc.png'), screen('vm-tools-done.png')
    film = Film()
    film.cursor = (vx + 700, vy + 520)

    def dbl():
        film.click(); hold(film, film.frames[-1][0], 0.12); film.click()

    hold(film, this_pc, 0.8)
    move(film, lambda t: this_pc, (vx + 990, vy + 178), 1.0)       # the HYPRV_TOOLS disc
    hold(film, this_pc, 0.2)
    dbl()
    hold(film, disc, 1.0)
    move(film, lambda t: disc, (vx + 450, vy + 172), 0.8)         # HyprV-Guest-Tools-Setup
    hold(film, disc, 0.2)
    dbl()
    hold(film, disc, 0.5)
    hold(film, done, 1.8)                                          # "installed and running"
    move(film, lambda t: done, (vx + 797, vy + 466), 0.7)          # OK
    hold(film, done, 0.2)
    film.click()
    hold(film, disc, 0.3)
    move(film, lambda t: disc, (vx + 700, vy + 520), 0.8)
    hold(film, disc, 1.6)
    encode(film.render(), 'guest-tools.mp4')


if __name__ == '__main__':
    os.makedirs(OUT, exist_ok=True)
    tabs()
    clone()
    guest_tools()
