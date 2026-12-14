"""Texture writers and the hand-made maps of the mod (emission, glass, wheels, tyre tread, water ripples)."""
import io

import random
import struct

import numpy as np
from PIL import Image, ImageChops, ImageFilter


def write_dds(path, im):
    """RGBA8 (DXGI 28) DX10 DDS with a full mip chain"""
    im = im.convert('RGBA'); w, h = im.size
    levels = [im]
    while levels[-1].size[0] > 1 or levels[-1].size[1] > 1:
        a = levels[-1]
        levels.append(a.resize((max(1, a.size[0] // 2), max(1, a.size[1] // 2)), Image.BOX))
    n = len(levels)
    hdr = struct.pack('<4sIIIIIII44xII4sIIIIIIIIII', b'DDS ', 124, 0x100F | 0x20000, h, w, w * 4, 0, n, 32, 4, b'DX10',
                      0, 0, 0, 0, 0, 0x1000 | 0x400008, 0, 0, 0, 0)
    open(path, 'wb').write(hdr + struct.pack('<IIIII', 28, 3, 0, 1, 0) + b''.join(l.tobytes() for l in levels))


def write_dds_bc(path, im, fmt=None, levels=None):
    """BC1 (opaque) / BC3 (alpha) / BC5 (normal maps) DDS with mips down to 4x4, by Pillow's encoder"""
    if fmt == 'BC5': im = im.convert('RGB')
    else:
        im = im.convert('RGBA'); fmt = 'DXT5' if im.getchannel('A').getextrema()[0] < 255 else 'DXT1'
    if levels is None:
        levels = [im]
        while min(levels[-1].size) > 4:
            a = levels[-1]; levels.append(a.resize((a.size[0] // 2, a.size[1] // 2), Image.BOX))
    blobs = []
    for l in levels:
        b = io.BytesIO(); l.save(b, 'DDS', pixel_format=fmt); d = b.getvalue()
        hl = 148 if d[84:88] == b'DX10' else 128
        blobs.append(d[hl:])
    w, h = im.size
    first = io.BytesIO(); im.save(first, 'DDS', pixel_format=fmt); hdr = bytearray(first.getvalue()[:hl])
    struct.pack_into('<I', hdr, 8, struct.unpack_from('<I', hdr, 8)[0] | 0x20000)   # DDSD_MIPMAPCOUNT
    struct.pack_into('<I', hdr, 28, len(levels))
    if hl == 148:  # Pillow writes BC5 as DXGI 82 (TYPELESS) with arraySize 0 - Remix fails to load it
        struct.pack_into('<IIIII', hdr, 128, 83, 3, 0, 1, 0); struct.pack_into('<I', hdr, 20, w * h)
    struct.pack_into('<I', hdr, 108, struct.unpack_from('<I', hdr, 108)[0] | 0x400008)  # COMPLEX | MIPMAP
    open(path, 'wb').write(bytes(hdr) + b''.join(blobs))


def write_height_dds(path, h):
    """BC1 grey with MAX mips (Remix QuadtreePOM wants a max-quadtree mip chain)"""
    a = np.asarray(h, dtype=np.uint8); levels = [a]
    while min(levels[-1].shape) > 4:
        x = levels[-1]; hh, ww = x.shape[0] // 2 * 2, x.shape[1] // 2 * 2
        levels.append(x[:hh, :ww].reshape(hh // 2, 2, ww // 2, 2).max(axis=(1, 3)))
    write_dds_bc(path, Image.fromarray(a, 'L').convert('RGB'),
                 levels=[Image.fromarray(l, 'L').convert('RGBA') for l in levels])


def emissive_mask(im, thr):
    """bright, opaque texels glow (neon, lit windows): luminance above thr, ramp 0.3"""
    a = np.asarray(im.convert('RGBA'), np.float32)
    l = (0.3 * a[..., 0] + 0.59 * a[..., 1] + 0.11 * a[..., 2]) / 255
    k = np.where(a[..., 3] < 128, 0.0, np.clip((l - thr) / 0.3, 0, 1))
    rgb = (a[..., :3] * k[..., None]).astype(np.uint8)
    return Image.fromarray(np.dstack([rgb, np.full(k.shape, 255, np.uint8)]), 'RGBA')


def glass_rough(im):
    """painted windows: smooth, uniform areas are the panes -> roughness 0.05, detail (frames, sills) -> 0.55"""
    g = im.convert('L'); r = max(1.0, im.size[0] / 128)
    mean = g.filter(ImageFilter.GaussianBlur(r)); dev = ImageChops.difference(g, mean).filter(ImageFilter.GaussianBlur(r))
    return dev.point(lambda v: int(255 * (0.05 + 0.5 * min(1.0, v / 18.0))))


def wheel_maps(im):
    """bright rim -> metallic 0.55 / rough 0.45; dark tyre -> metallic 0 / rough 0.75"""
    g = im.convert('L')
    met = g.point(lambda v: int(255 * 0.55 * min(1.0, max(0.0, (v / 255 - 0.3) / 0.2))))
    rough = g.point(lambda v: int(255 * (0.75 - 0.3 * min(1.0, max(0.0, (v / 255 - 0.3) / 0.2)))))
    return Image.merge('RGBA', (met, met, met, met)), Image.merge('RGBA', (rough, rough, rough, rough))


def tread(im):
    """the 64 px PC tyre has only lengthwise streaks: staggered lateral grooves along V, 12 blocks per height"""
    im = im.convert('RGB').resize((256, 256), Image.LANCZOS); px = im.load()
    for y in range(256):
        for x in range(256):
            col = x * 3 // 256; yy = (y + (col % 2) * 11) % 21
            groove = yy < 4 or x % 86 < 5
            r, g, b = px[x, y]
            k = 0.35 if groove else 1.25; add = 0 if groove else 6
            px[x, y] = (min(255, int(r * k + add)), min(255, int(g * k + add)), min(255, int(b * k + add)))
    return im


def water_normal(n=512):
    """tiling ripple normal map (sum of random waves, amplitude ~ 1/f^1.5)"""
    rnd = random.Random(29)
    waves = []
    while len(waves) < 60:
        fx, fy = rnd.randint(-40, 40), rnd.randint(-40, 40)
        f = (fx * fx + fy * fy) ** 0.5
        if f >= 3: waves.append((fx, fy, rnd.uniform(0, 6.283), 6.0 / f ** 1.5))
    y, x = np.mgrid[0:n, 0:n].astype(np.float64)
    dx = np.zeros((n, n)); dy = np.zeros((n, n))
    for fx, fy, ph, amp in waves:
        c = np.cos(6.283185 * (fx * x + fy * y) / n + ph) * amp
        dx += c * fx; dy += c * fy
    nx, ny = -dx * 0.02, -dy * 0.02
    l = np.abs(nx) + np.abs(ny) + 1.0
    r = ((nx / l * 0.5 + 0.5) * 255 + 0.5).astype(np.uint8); g = ((ny / l * 0.5 + 0.5) * 255 + 0.5).astype(np.uint8)
    return Image.fromarray(np.dstack([r, g, np.zeros_like(r), np.full_like(r, 255)]), 'RGBA')
