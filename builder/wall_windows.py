"""Lit windows on building wall textures: GTA III paints most windows straight onto wall textures.
Detector: dark, filled, window-shaped boxes that repeat (>= MIN_REPEAT of a similar size) - a window grid,
not a single door or a stain. Run on a downscaled copy (max side 128), the label map is scaled back with nearest.
Used by build_mod.py."""
import os, sys, json, random
import numpy as np
from PIL import Image, ImageDraw

LIT = 0.32  # fix46 (owner v56: some districts all lit, windows smeared) - was 0.5
MARGIN = 0.14  # fix46: lit rectangle inset from the pane box on each side (frame stays dark)
CATS = ('stone', 'plain', 'wood', 'metal', 'glass')   # fix45: + wood, metal, glass without lit panes
MIN_REPEAT = 3  # fix46: back to 3 (largest same-size group) - fix45 had 2;  # fix45 (owner v55: windows lit on very few houses) - was 3 / 0.72 / 0.72
DARK = 0.85   # pane: darker than median x DARK (and the 45th percentile)
SIGN_SAT = 0.10   # share of strongly coloured pixels above which a texture is a sign/poster
SIGN_WHITE = 0.18   # share of near-white pixels above which it is a sign/poster
FILL = 0.65   # pane: share of its bounding box filled
GLASS_DIST = 28   # fix47 second pass: colour distance from the wall (0-255 RGB)
GLASS_BLUE = 10   # fix47: bluer than the wall by this (B - (R+G)/2)
MIN_REPEAT_GLASS = 3   # fix47: aligned in rows/columns, see grid()
WARM = [(255, 196, 128), (255, 214, 160), (240, 230, 200), (255, 180, 110)]
TV = (150, 180, 255)   # fix46: now and then a bluish TV-lit room
SKIPNAME = ('road', 'pave', 'floor', 'roof', 'ground', 'grass', 'tar', 'kerb', 'curb', 'tile', 'dirt', 'sand',
            'rock', 'cliff', 'gravel', 'mud', 'track', 'rail', 'fence', 'sign', 'poster', 'board', 'grill', 'grate',
            'vent', 'pipe', 'crate', 'door', 'garage', 'shutter', 'lod', 'car', 'tyre', 'wheel', 'ped', 'skin')
# signs, bricks, stripes and furniture the detector took for window grids (review sheet capture/wall-windows.png, 13.12)
EXCLUDE = ('cr_7', 'pol_build', 'rush_64', 'notice', 'frznfood', 'stationscomp', 'policeparking', 'diner_128',
           'turtlehead', 'espresso', 'awning', 'brick8', 'sawmills', 'towaway', 'couch', 'storeroom', 'airportwind06',
           # fix45 sheet: aircon, button icons, billboards, taxi sign, frill, packaging, vehicles
           'aircon', 'x360btns', 'bilb', 'taxico', 'frill', 'packg', 'rumpo', 'tenblk4/now', 'learjet', 'heli',
           'nightnewall', 'towernew',   # final sheet: neon night wall, globe line drawing
           # fix47 sheet (glass pass): car, bare walls, metal plate, cracked plaster
           'kuruma', 'wallwash', 'metpat', 'jap_wall', 'stonhotel',
           'dojo', 'metal_stair', 'ledge_detl', 'policetop', 'comdectio', 'grating', 'factoryfwalls',
           # fix49 sheet (framed pass): metal, truss, crane, debris, doors/entrances, bare plaster and brick
           'dam_lower', 'bluemetal', 'junk', 'crane', 'twnhl', 'girder', 'build06_', 'plaster', 'metal3', 'shopwall',
           'warehouse1z1_l0_bak', 'shedwee', 'grnd_flr', 'decorentrance', 'ledge13', 'sffront')


def wanted(names):
    n = ' '.join(names).lower()
    return not any(s in n for s in SKIPNAME) and not any(s in n for s in EXCLUDE)


def close3(m):
    """binary closing with a 3x3 square (numpy only): joins panes split by thin mullions"""
    def dil(a):
        p = np.pad(a, 1); H, W = a.shape
        return np.logical_or.reduce([p[y:y + H, x:x + W] for y in range(3) for x in range(3)])
    def ero(a):
        p = np.pad(a, 1, constant_values=True); H, W = a.shape
        return np.logical_and.reduce([p[y:y + H, x:x + W] for y in range(3) for x in range(3)])
    return ero(dil(m))


def fill_holes(m):
    """fix49 (owner v59: whole districts dark - Saint Mark tenements): a window's dark frame around lighter glass
    comes out as a ring and failed the fill test; fill what the outside cannot reach"""
    H, W = m.shape
    seen = np.zeros((H, W), bool); st = [(y, x) for y in range(H) for x in (0, W - 1)] + [(y, x) for x in range(W) for y in (0, H - 1)]
    st = [(y, x) for y, x in st if not m[y, x]]
    for y, x in st: seen[y, x] = True
    while st:
        y, x = st.pop()
        for yy, xx in ((y + 1, x), (y - 1, x), (y, x + 1), (y, x - 1)):
            if 0 <= yy < H and 0 <= xx < W and not m[yy, xx] and not seen[yy, xx]:
                seen[yy, xx] = True; st.append((yy, xx))
    return m | ~seen


def open3(m):
    """binary opening 3x3: breaks thin mortar lines and sills that tie windows together"""
    H, W = m.shape
    p = np.pad(m, 1, constant_values=True); e = np.logical_and.reduce([p[y:y + H, x:x + W] for y in range(3) for x in range(3)])
    p = np.pad(e, 1); return np.logical_or.reduce([p[y:y + H, x:x + W] for y in range(3) for x in range(3)])


def grid(dark, min_repeat, aligned=False, min_side=0.05, fill=FILL, min_area=0.0):
    """window-shaped components of a mask, largest group of same-size boxes -> (keep, labels, n, boxes)"""
    H, W = dark.shape
    lab = np.zeros((H, W), np.int32); n = 0; sizes = [0]; boxes = [None]
    for y0 in range(H):
        for x0 in range(W):
            if not dark[y0, x0] or lab[y0, x0]: continue
            n += 1; lab[y0, x0] = n; st = [(y0, x0)]; c = 0; bb = [y0, x0, y0, x0]
            while st:
                y, x = st.pop(); c += 1
                if y < bb[0]: bb[0] = y
                if x < bb[1]: bb[1] = x
                if y > bb[2]: bb[2] = y
                if x > bb[3]: bb[3] = x
                for yy, xx in ((y + 1, x), (y - 1, x), (y, x + 1), (y, x - 1)):
                    if 0 <= yy < H and 0 <= xx < W and dark[yy, xx] and not lab[yy, xx]:
                        lab[yy, xx] = n; st.append((yy, xx))
            sizes.append(c); boxes.append(bb)
    tot = H * W
    cand = []
    for i in range(1, n + 1):
        y0, x0, y1, x1 = boxes[i]; bw, bh = x1 - x0 + 1, y1 - y0 + 1
        if (sizes[i] / (bw * bh) >= fill and 0.25 <= bw / bh <= 4.0 and bw >= min_side * W and bh >= min_side * H
                and bw <= 0.45 * W and bh <= 0.6 * H and max(min_area, 0.004 if min_side >= 0.05 else 0.0012) * tot <= sizes[i] <= 0.12 * tot):
            cand.append((i, bw, bh))
    # fix46 (owner v56: sloppy): only the biggest group of same-size boxes - the window grid; doors, merged blobs
    # and ornament holes of other sizes drop out
    groups = []
    for i, bw, bh in cand:
        groups.append([j for j, cw, ch in cand if abs(cw - bw) <= 0.2 * bw + 1 and abs(ch - bh) <= 0.2 * bh + 1])
    keep = max(groups, key=len) if groups else []
    if aligned:
        # fix47 second pass: a window grid - every box shares a row or a column with another one (doors, stains and
        # ornaments do not line up)
        # fix49: centres within a quarter of the box (blob edges of framed windows wander by a few pixels)
        def row(a, b):
            A, B = boxes[a], boxes[b]; h = (A[2] - A[0] + B[2] - B[0]) / 2 + 1
            return abs((A[0] + A[2]) - (B[0] + B[2])) / 2 <= max(1.5, 0.25 * h)
        def col(a, b):
            A, B = boxes[a], boxes[b]; w = (A[3] - A[1] + B[3] - B[1]) / 2 + 1
            return abs((A[1] + A[3]) - (B[1] + B[3])) / 2 <= max(1.5, 0.25 * w)
        keep = [i for i in keep if any(j != i and (row(i, j) or col(i, j)) for j in keep)]
    return (keep if len(keep) >= min_repeat else []), lab, n, boxes


# fix49 (owner v59: Saint Mark streets dark): the most used tenement tiles there carry 1-2 big windows (air
# conditioners cut the second) - for these names one window-shaped box is enough (checked on capture/ww-new49.png)
FEW_WINDOWS = ('ind_italywinda', 'tenterr2', 'tenreditaly', 'indtentop', 'indten2top')


def panes(im, seed, names=''):
    """-> (label map at the downscaled size, colour per label, n lit) or None"""
    w, h = im.size
    k = min(1.0, 128.0 / max(w, h))
    sm = im.convert('L').resize((max(8, int(w * k)), max(8, int(h * k))), Image.BILINEAR)
    lum = np.asarray(sm, dtype=np.float32)
    H, W = lum.shape
    med = float(np.median(lum))
    if med < 25:                      # a dark texture overall: no contrast to find windows in
        return None
    # fix45: signs, posters, faces - saturated colour or a large bright/white field; facades are muted
    rgb = np.asarray(im.convert('RGB').resize(sm.size, Image.BILINEAR), dtype=np.float32)
    mx, mn = rgb.max(axis=2), rgb.min(axis=2)
    sat = (mx - mn) / np.maximum(mx, 1.0)
    if float(((sat > 0.45) & (mx > 60)).mean()) > SIGN_SAT or float((lum > 200).mean()) > SIGN_WHITE:
        return None
    dark = lum < min(med * DARK, float(np.percentile(lum, 45)))
    keep, lab, n, boxes = grid(dark, MIN_REPEAT)
    # fix49: framed windows (dark frame round lighter glass -> ring masks), rings broken or joined by mortar/sills;
    # tenement tiles carry 2-4 windows of wandering blob size: >= 2 in a row/column, fill >= 0.55
    for pc in (45, 35):
        if keep: break
        d = lum < min(med * DARK, float(np.percentile(lum, pc)))
        for m in (fill_holes(close3(d)), open3(fill_holes(close3(d)))):
            if keep: break
            few = any(k in names for k in FEW_WINDOWS)
            keep, lab, n, boxes = grid(m, 1 if few else 2, aligned=not few, fill=0.55, min_area=0.02)   # big windows
    if not keep:
        # fix47 (owner v57: "some buildings have no lit windows"): many facades paint glass LIGHTER or bluer than the
        # wall (sky reflection) and split it by mullions; the dark pass misses them. Second pass: pixels that differ
        # from the wall colour (median) and are darker or bluer, mullions closed (3x3), window grid of >= 2.
        wall = np.median(rgb.reshape(-1, 3), axis=0)
        dist = np.sqrt(((rgb - wall) ** 2).sum(axis=2))
        blue = rgb[..., 2] - (rgb[..., 0] + rgb[..., 1]) / 2
        wblue = float(wall[2] - (wall[0] + wall[1]) / 2)
        glass = (dist > GLASS_DIST) & ((lum < med * 0.92) | (blue > wblue + GLASS_BLUE))
        keep, lab, n, boxes = grid(close3(glass), MIN_REPEAT_GLASS, aligned=True, min_side=0.035)
    if not keep: return None
    rnd = random.Random(seed)
    col = np.zeros((n + 1, 3), np.uint8); lit = 0
    # fix47 (owner v57: buildings without a single lit window): a texture with 2-3 windows drew no lit one in a
    # third to a half of the cases and the whole building stayed dark; now LIT of them, at least one
    order = list(keep); rnd.shuffle(order)
    for i in order[:max(1, round(len(keep) * LIT))]:
        c = TV if rnd.random() < 0.08 else rnd.choice(WARM)
        k = rnd.choice((1.0, 0.85, 0.7, 0.55, 0.4))   # fix46: rooms differ in brightness
        col[i] = tuple(int(v * k) for v in c); lit += 1
    return lab, col, lit, len(keep), [(i, boxes[i]) for i in keep], (W, H)


def mask(im, h, names=''):
    """RGBA emissive mask at the texture's size, or None"""
    r = panes(im, int(h, 16), names)
    if r is None: return None
    lab, col, lit, nk, bxs, (W, H) = r
    # fix46 (owner v56: "sloppy smears"): a clean rectangle inside each lit pane's box at the texture's own
    # resolution, instead of the pane's dark blob scaled up from 128 px
    out = Image.new('RGB', im.size, (0, 0, 0)); d = ImageDraw.Draw(out)
    sx, sy = im.size[0] / W, im.size[1] / H
    for i, (y0, x0, y1, x1) in bxs:
        if not col[i].any(): continue
        bw, bh = (x1 - x0 + 1) * sx, (y1 - y0 + 1) * sy
        mx, my = bw * MARGIN, bh * MARGIN
        d.rectangle([round(x0 * sx + mx), round(y0 * sy + my), round((x1 + 1) * sx - mx) - 1, round((y1 + 1) * sy - my) - 1],
                    fill=tuple(int(v) for v in col[i]))
    out.putalpha(Image.new('L', im.size, 255))
    return out
