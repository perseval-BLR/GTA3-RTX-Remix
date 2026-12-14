"""Graffiti, tags and road cracks of GTA III are triangles drawn on the same plane as the wall or road. A rasteriser
draws them by draw order; a path tracer hits either surface at random, so they flicker. This moves the vertices used
only by those triangles OFF the surface by a few centimetres toward their front side (RW winding; near-horizontal
faces up); stacked tags each get their own layer. Positions are patched in place inside models/gta3.img (file size
unchanged). The installer keeps the original gta3.img and always patches the original.

  python patch_models.py --game <GTA III folder> [--apply]
"""
import os, re, struct, sys

G = ''
OFFSET = 0.02
# some models stack tags over tags: each graffiti material of a geometry gets its own layer, in material order
# (= the game's draw order; the later one won with LESSEQUAL)
LAYER = 0.01
TEXRE = re.compile(r'^(tag_gaz\d|graffiti2(_64)?|spraysign\d(_\d+)?|luigigraf\d*|roadcracks_\w+)$', re.I)


def rw_version(v):
    return (((v >> 14) & 0x3FF00) + 0x30000) | ((v >> 16) & 0x3F) if v & 0xFFFF0000 else v << 8


def chunks(b, o, end):
    while o + 12 <= end:
        t, s, v = struct.unpack_from('<III', b, o)
        yield t, o + 12, o + 12 + s, v
        o += 12 + s


def geometries(b):
    """-> [(struct_offset_in_b, nv, ntri, tris, verts_offset, mat_texnames, version)]"""
    out = []
    for t, s, e, v in chunks(b, 0, len(b)):
        if t != 0x10: continue
        for t2, s2, e2, v2 in chunks(b, s, e):
            if t2 != 0x1A: continue
            for t3, s3, e3, v3 in chunks(b, s2, e2):
                if t3 != 0x0F: continue
                out.append(geometry(b, s3, e3))
    return [g for g in out if g]


def geometry(b, s, e):
    it = list(chunks(b, s, e))
    st = [c for c in it if c[0] == 0x01][0]
    o = st[1]; ver = rw_version(st[3])
    fmt, ntri, nv, nmt = struct.unpack_from('<Iiii', b, o); o += 16
    flags = fmt & 0xFFFF; native = (fmt >> 24) & 0xFF
    if native: return None
    if ver < 0x34000: o += 12
    if flags & 8: o += 4 * nv
    nuv = (fmt >> 16) & 0xFF or (2 if flags & 0x80 else 1 if flags & 4 else 0)
    o += 8 * nv * nuv
    tris = []
    for i in range(ntri):
        w1, w2 = struct.unpack_from('<II', b, o + 8 * i)
        tris.append((w1 >> 16, w1 & 0xFFFF, w2 >> 16, w2 & 0xFFFF))  # v0, v1, v2, matId
    o += 8 * ntri
    cx, cy, cz, rad, hasv, hasn = struct.unpack_from('<ffffii', b, o); o += 24
    if not hasv: return None
    vo = o
    # material list -> texture names
    ml = [c for c in it if c[0] == 0x08][0]
    mats = []
    sub = list(chunks(b, ml[1], ml[2]))
    mst = sub[0]; nm = struct.unpack_from('<i', b, mst[1])[0]
    idx = struct.unpack_from('<%di' % nm, b, mst[1] + 4)
    real = []
    for t, cs, ce, cv in sub[1:]:
        if t != 0x07: continue
        name = ''
        for t2, s2, e2, v2 in chunks(b, cs, ce):
            if t2 == 0x06:
                strs = [b[s3:e3].split(b'\0')[0].decode('latin1') for t3, s3, e3, v3 in chunks(b, s2, e2) if t3 == 0x02]
                name = strs[0] if strs else ''
        real.append(name)
    ri = 0
    for i in idx:  # -1: the next material in the stream; else an instance of material i
        if i < 0: mats.append(real[ri] if ri < len(real) else ''); ri += 1
        else: mats.append(mats[i] if i < len(mats) else '')
    return dict(nv=nv, tris=tris, vo=vo, mats=mats, centre=(cx, cy, cz), ver=ver)


def directory(name):
    d = open(G + 'models/' + name, 'rb').read()
    return {d[i + 8:i + 32].split(b'\0')[0].decode('latin1').lower(): struct.unpack_from('<II', d, i) for i in range(0, len(d), 32)}


def ide_models():
    """model name -> txd name, from every IDE in gta3.dat"""
    out = {}
    for l in open(G + 'data/gta3.dat', encoding='latin1'):
        m = re.match(r'\s*IDE\s+(\S+)', l, re.I)
        if not m: continue
        sec = None
        for line in open(G + m.group(1).replace('\\', '/'), encoding='latin1'):
            line = line.split('#')[0].strip()
            if not line: continue
            if line.lower() in ('objs', 'tobj', 'peds', 'cars', 'hier', '2dfx', 'path', 'weap'): sec = line.lower(); continue
            if line.lower() == 'end': sec = None; continue
            if sec in ('objs', 'tobj'):
                p = [x.strip() for x in line.split(',')]
                if len(p) > 2: out[p[1].lower()] = p[2].lower()
    return out


def plan():
    d = directory('gta3.dir'); img = open(G + 'models/gta3.img', 'rb')
    models = ide_models()
    moves = []  # (absolute file offset of vertex xyz, new xyz, model)
    rep = []
    for mdl, txd in sorted(models.items()):
        e = d.get(mdl + '.dff')
        if not e: continue
        img.seek(e[0] * 2048); b = img.read(e[1] * 2048)
        try: geos = geometries(b)
        except Exception: continue
        for g in geos:
            hit = [i for i, n in enumerate(g['mats']) if TEXRE.match(n or '')]
            if not hit: continue
            V = [struct.unpack_from('<fff', b, g['vo'] + 12 * k) for k in range(g['nv'])]
            other = set(); mine = {}
            for v0, v1, v2, m in g['tris']:
                if m in hit:
                    a, bb, c = V[v0], V[v1], V[v2]
                    ux, uy, uz = bb[0] - a[0], bb[1] - a[1], bb[2] - a[2]
                    wx, wy, wz = c[0] - a[0], c[1] - a[1], c[2] - a[2]
                    n = (uy * wz - uz * wy, uz * wx - ux * wz, ux * wy - uy * wx)
                    ln = (n[0] ** 2 + n[1] ** 2 + n[2] ** 2) ** 0.5
                    if ln < 1e-9: continue
                    n = (n[0] / ln, n[1] / ln, n[2] / ln)
                    # the front side: RW winding, (v1-v0)x(v2-v0) points out (checked on closed car bodies: ~78% of
                    # faces outward, the rest arches/interiors); near-horizontal decals (road cracks) always up
                    if abs(n[2]) > 0.7 and n[2] < 0: n = (-n[0], -n[1], -n[2])
                    off = OFFSET + LAYER * hit.index(m)
                    for k in (v0, v1, v2): mine.setdefault(k, (n, off))
                else:
                    other.update((v0, v1, v2))
            free = [k for k in mine if k not in other]
            for k in free:
                x, y, z = V[k]; n, off = mine[k]
                moves.append((e[0] * 2048 + g['vo'] + 12 * k, (x + n[0] * off, y + n[1] * off, z + n[2] * off)))
            rep.append(f'{mdl} txd {txd}: textures {sorted(set(g["mats"][i] for i in hit))} vertices moved {len(free)} '
                       f'shared-with-wall {len(mine) - len(free)}')
    return moves, rep



if __name__ == '__main__':
    import argparse
    ap = argparse.ArgumentParser()
    ap.add_argument('--game', required=True)
    ap.add_argument('--apply', action='store_true')
    a = ap.parse_args()
    G = a.game.replace('\\', '/').rstrip('/') + '/'
    moves, rep = plan()
    print('graffiti models', len(rep), 'vertices', len(moves))
    if a.apply:
        with open(G + 'models/gta3.img', 'r+b') as f:
            for off, xyz in moves:
                f.seek(off); f.write(struct.pack('<fff', *xyz))
        print('patched', G + 'models/gta3.img')
