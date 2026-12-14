"""Read GTA III's own files: IMG archives, TXD textures, IDE car list, and the RTX Remix texture hash of every texture.

The Remix 1.6.1 hash of a texture is XXH3-64 of mip 0 as the game uploads it (dxvk-remix d3d9_common_texture.cpp).
RenderWare D3D8 expands palettized rasters to A8R8G8B8 (BGRA in memory); other rasters go up as stored.
"""
import ctypes
import glob
import os
import re
import struct

import txd as T

_here = os.path.dirname(os.path.abspath(__file__))
_x = ctypes.CDLL(os.path.join(_here, 'native', 'xxh.dll'))
_x.h3.restype = ctypes.c_uint64
_x.h3.argtypes = [ctypes.c_char_p, ctypes.c_size_t]


def h3(b):
    return '%016X' % _x.h3(b, len(b))


def directory(path):
    """IMG v1 .dir file -> {name: (sector offset, sector count)}"""
    b = open(path, 'rb').read()
    out = {}
    for i in range(len(b) // 32):
        o, s = struct.unpack_from('<II', b, i * 32)
        out[b[i * 32 + 8:i * 32 + 32].split(b'\0')[0].decode('latin1').lower()] = (o, s)
    return out


def rasters(b):
    """TXD bytes -> (name, w, h, fmt, palette, mip-0 data) for every raster"""
    for t, o, s in T.chunks(b, 0, len(b)):
        if t != 0x16: continue
        for t2, o2, s2 in T.chunks(b, o, o + s):
            if t2 != 0x15: continue
            for t3, o3, s3 in T.chunks(b, o2, o2 + s2):
                if t3 != 1: continue
                name = b[o3 + 8:o3 + 40].split(b'\0')[0].decode('latin1').lower()
                fmt, d3, w, h, depth, nl, rt, comp = struct.unpack_from('<IIHHBBBB', b, o3 + 72)
                p = o3 + 88
                pal = None
                if fmt & 0x2000: pal = b[p:p + 1024]; p += 1024
                elif fmt & 0x4000: pal = b[p:p + 64]; p += 64
                sz = struct.unpack_from('<I', b, p)[0]
                yield name, w, h, fmt, pal, b[p + 4:p + 4 + sz]
                break


def remix_hash(w, h, fmt, pal, data):
    if pal is None: return h3(data)
    idx = data if not fmt & 0x4000 else bytes(v for byte in data for v in (byte & 15, byte >> 4))
    pl = [bytes((pal[i * 4 + 2], pal[i * 4 + 1], pal[i * 4], pal[i * 4 + 3])) for i in range(len(pal) // 4)]
    return h3(b''.join(pl[i] for i in idx[:w * h]))


class Game:
    def __init__(self, root):
        self.root = root
        self.models = os.path.join(root, 'models')
        self._txd = {}
        self.images = self._images()

    def path(self, rel):
        """case-insensitive path inside the game folder"""
        cur = self.root
        for part in re.split(r'[\\/]', rel):
            if not part: continue
            hit = [n for n in os.listdir(cur) if n.lower() == part.lower()] if os.path.isdir(cur) else []
            cur = os.path.join(cur, hit[0] if hit else part)
        return cur

    def _images(self):
        """IMG archives the game streams from, highest priority first. The game registers models/gta3.img and every
        CDIMAGE of data/gta3.dat from the last to the first and keeps the first registration of a name."""
        imgs = ['models/gta3.img']
        for l in open(self.path('data/gta3.dat'), encoding='latin1'):
            m = re.match(r'\s*CDIMAGE\s+(\S+)', l, re.I)
            if m: imgs.append(m.group(1).replace('\\', '/'))
        out = []
        for rel in reversed(imgs):
            img = self.path(rel)
            d = img[:-4] + '.dir'
            if os.path.exists(img) and os.path.exists(d):
                out.append((os.path.basename(img).lower(), img, directory(d)))
        tx = self.path('models/txd.img')
        if os.path.exists(tx):  # the PC texture cache: the game reads ped and vehicle textures from here
            out.append(('txd.img', tx, directory(tx[:-4] + '.dir')))
        return out

    def txd_files(self):
        """(source label, txd name, bytes) of every TXD the game can load"""
        seen = set()
        for label, img, d in self.images:
            f = open(img, 'rb')
            for nm, (o, s) in d.items():
                if not nm.endswith('.txd'): continue
                key = (label == 'txd.img', nm)
                if key in seen: continue
                seen.add(key)
                f.seek(o * 2048)
                yield label, nm[:-4], f.read(s * 2048)
        for p in glob.glob(os.path.join(self.models, '*.txd')):
            yield 'models', os.path.basename(p)[:-4].lower(), open(p, 'rb').read()

    def hashes(self):
        """{remix hash: [(label, txd, texture, w, h), ...]}"""
        out = {}
        for label, txd, b in self.txd_files():
            try:
                for name, w, h, fmt, pal, data in rasters(b):
                    out.setdefault(remix_hash(w, h, fmt, pal, data), []).append((label, txd, name, w, h))
            except Exception:
                pass
        return out

    def picture(self, label, txd, tex):
        """decoded PIL image of one texture, or None"""
        key = (label, txd)
        if key not in self._txd:
            pics = {}
            try:
                if label == 'models':
                    data = open(os.path.join(self.models, txd + '.txd'), 'rb').read()
                else:
                    img, d = next((i, d) for l, i, d in self.images if l == label)
                    o, s = d[txd + '.txd']
                    with open(img, 'rb') as f:
                        f.seek(o * 2048); data = f.read(s * 2048)
                for nm, w, h, fmt, comp, d3, im in T.read_txd(data):
                    if im is not None: pics[nm.lower()] = im
            except Exception:
                pass
            if len(self._txd) > 64: self._txd.clear()
            self._txd[key] = pics
        return self._txd[key].get(tex)

    def car_txds(self):
        ide = open(self.path('data/default.ide'), encoding='latin1').read()
        sec = re.search(r'\ncars\s*\n(.*?)\nend', ide, re.S | re.I).group(1)
        return {l.split(',')[2].strip().lower() for l in sec.splitlines()
                if l.count(',') > 3 and not l.strip().startswith('#')}
