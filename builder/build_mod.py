"""Build the GTA III (3) RTX Remix mod (materials and textures) from GTA III's own game files.

  python build_mod.py --game "C:/Games/GTA III" --models <PBRify Models folder> --out <game>/rtx-remix/mods/gta3rtx
                      --conf-out <game>/rtx.conf

1. Remix texture hash of every texture the game can load (models/gta3.img, models/txd.img, models/*.txd).
2. A material per texture, chosen by the texture's name: car paint, glass, chrome, metal, stone, road, wood, plants,
   neon, wheels... (roughness, metalness, emission, parallax).
3. Albedo x4 by PBRify UpscalerV4 for 8-256 px textures (capped at 1024 px); normal, roughness and height maps by the
   PBRify generators. Smooth surfaces (car paint, glass, chrome, neon) get no relief.
4. mod.usda, and rtx.conf with the hashes of this game's own textures in its texture lists.
Resumable: a second run skips the textures already done (state in <out>/build-state.json).
"""
import argparse
import json
import os
import re
import sys
import time

import numpy as np
from PIL import Image, ImageFilter

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import gamefiles  # noqa: E402
import pbrify  # noqa: E402
import texgen  # noqa: E402
import wall_windows  # noqa: E402

BUILD = '0.1.0'
CAP = 1024            # largest albedo side
NK, RV, RF = 1.5, 0.6, 0.2   # normal strength; roughness variation around the material constant, and its floor
# category: roughness, metallic, emissive intensity (0 = none), emissive luminance threshold
CAT = {'paint': (0.05, 0.35, 0, 0), 'cardetail': (0.25, 0.3, 0, 0), 'wheel': (0.5, 0.0, 0, 0),
       'carglass': (0.03, 0.0, 0, 0), 'chrome': (0.05, 1.0, 0, 0), 'carchrome': (0.1, 1.0, 0, 0),
       'metal': (0.32, 0.75, 0, 0), 'rust': (0.7, 0.4, 0, 0), 'glass': (0.04, 0.0, 0, 0), 'road': (0.65, 0.0, 0, 0),
       'stone': (0.88, 0.0, 0, 0), 'nature': (0.95, 0.0, 0, 0), 'wood': (0.8, 0.0, 0, 0),
       'wheel_tread': (0.85, 0.0, 0, 0), 'neon': (0.4, 0.0, 5.0, 0.35), 'nightwin': (0.3, 0.0, 3.0, 0.5),
       'plain': (0.7, 0.0, 0, 0)}
SMOOTH = {'paint', 'carglass', 'glass', 'chrome', 'neon', 'nightwin'}
POM = {'stone': 0.01, 'road': 0.008}  # parallax depth / UV width
EMISSIVE_WINDOWS = 2.0   # lit windows painted on wall textures (wall_windows.py), night only (the plugin)
SKIP = re.compile(r'shad|skid|spray|raindrop|corona|radar|flash|smoke|fire|explo|water|sky|cloud|font|blood|bullet|'
                  r'^white|^black|lod|target|arrow|cross|splash|wake|foam|^sun|particle|^shd|reflect|^envmap')
RULES = [('neon', r'neon|striplight|^lights_|^light64|floodlight|nightb|sexwin|newwin1b|emergencylight'),
         ('chrome', r'chrome'), ('glass', r'glass|window|winds|windscreen'), ('rust', r'rust'),
         ('metal', r'metal|steel|alum|iron|corrugat|grating|grill|girder|gird|bolt|drum|pipe|cargo|container|shutter|'
                   r'industdoor|inddoor|tank|metpat|metalox'),
         ('road', r'road|tar|tarmac|asphalt|street|junction|crossing|kerb|curb'),
         ('nature', r'grass|dirt|tree|bush|leaf|sand|mud|hedge|plant|gravel'),
         ('wood', r'wood|board|crate|plank|fence'),
         ('stone', r'pave|concrete|conc|stone|brick|wall|newall|build|block|ledge|slab|tile|cliff')]
SIGN_RX = re.compile(r'sign|poster|logo|advert|billboard|^ad_|_ad\d|neon|font|text|letter|graffiti|tag_')
CUT_RX = re.compile(r'cutscenecar|introbits|cs_')
VALID = re.compile(r'^[\w\-. ]+$')
VEH_SKIP = re.compile(r'under|shadow|alpha|rust|slats|subfloor|subinterior|subseat|subdivide|subdoor|corporateads')


def car_main(tex):
    """vehicle textures by name (paint, details, engine, lights); others are left to car_extra"""
    if 'body' in tex: return 'paint'
    if '8bit' in tex: return 'cardetail'
    if 'engine' in tex: return 'metal'
    if 'lite' in tex or 'light' in tex: return 'carglass'
    return 'skip'


def car_extra(tex):
    """the rest of a vehicle's textures: trim, windows, engines, chassis; underside, fake shadow, rust stay matte"""
    if 'body' in tex: return 'paint'
    if tex == 'white64': return 'carchrome'   # the game's chrome: white + env map
    if VEH_SKIP.search(tex): return None
    if re.search(r'motor|v12|v8_|metpat|truck_diff|engine', tex): return 'metal'
    if re.search(r'^whitea|^whitec|^white128$|lite|light', tex): return 'carglass'
    if re.search(r'8bit|wheelarch', tex): return 'cardetail'
    return 'paint'


def world(txd, tex):
    if txd == 'windowlit': return 'nightwin'
    if SKIP.search(tex): return 'skip'
    if 'wheel' in tex: return 'wheel'
    if 'carlite' in tex: return 'carglass'
    for cat, rx in RULES:
        if re.search(rx, tex):
            return 'nightwin' if cat == 'neon' and re.search(r'nightb|sexwin|newwin1b', tex) else cat
    return None


def classify(names, cars):
    """[(txd, tex)] of one texture -> category, or None (no material)"""
    carns = [n for n in names if n[0] in cars]
    use = carns if carns and all(car_main(t) != 'skip' for _, t in carns) else names
    cls = [car_main(t) if x in cars else world(x, t) for x, t in use]
    if 'skip' not in cls:
        cats = set(cls) - {None}
        if len(cats) == 1 and None not in cls: return cats.pop()
        return 'plain'   # unclassified, or the same picture on different kinds of objects
    # vehicle-only pictures (car TXDs and cutscene copies of them) the name rules above leave out
    if carns and all(x in cars or CUT_RX.match(x) for x, _ in names):
        cats = {car_extra(t) for _, t in names}
        if None in cats: return None
        return next(c for c in ('carglass', 'cardetail', 'carchrome', 'metal', 'paint') if c in cats)
    return None


def material(h, diffuse, r, m, extra='', shader='AperturePBR_Opacity'):
    return f'''        def Material "mat_{h}"
        {{
            token outputs:mdl:displacement.connect = </RootNode/Looks/mat_{h}/Shader.outputs:out>
            token outputs:mdl:surface.connect = </RootNode/Looks/mat_{h}/Shader.outputs:out>
            token outputs:mdl:volume.connect = </RootNode/Looks/mat_{h}/Shader.outputs:out>

            def Shader "Shader"
            {{
                uniform token info:implementationSource = "sourceAsset"
                uniform asset info:mdl:sourceAsset = @{shader}.mdl@
                uniform token info:mdl:sourceAsset:subIdentifier = "{shader}"{diffuse}
                float inputs:metallic_constant = {m}
                float inputs:reflection_roughness_constant = {r}{extra}
                int inputs:filter_mode = 1
                int inputs:wrap_mode_u = 1
                int inputs:wrap_mode_v = 1
                token outputs:out
            }}
        }}
'''


def water(h):
    """translucent water: reflections, refraction, deep dark absorption (the game has no sea floor), ripple normals"""
    return f'''        def Material "mat_{h}"
        {{
            token outputs:mdl:displacement.connect = </RootNode/Looks/mat_{h}/Shader.outputs:out>
            token outputs:mdl:surface.connect = </RootNode/Looks/mat_{h}/Shader.outputs:out>
            token outputs:mdl:volume.connect = </RootNode/Looks/mat_{h}/Shader.outputs:out>

            def Shader "Shader"
            {{
                uniform token info:implementationSource = "sourceAsset"
                uniform asset info:mdl:sourceAsset = @AperturePBR_Translucent.mdl@
                uniform token info:mdl:sourceAsset:subIdentifier = "AperturePBR_Translucent"
                float inputs:ior_constant = 1.33
                bool inputs:thin_walled = 0
                color3f inputs:transmittance_color = (0.16, 0.30, 0.28)
                float inputs:transmittance_measurement_distance = 1.0
                asset inputs:normalmap_texture = @./textures/water_normal.dds@
                int inputs:filter_mode = 1
                int inputs:wrap_mode_u = 1
                int inputs:wrap_mode_v = 1
                token outputs:out
            }}
        }}
'''


def resolve_lists(H, lists):
    """{rtx.conf key: sorted hashes} for the txd/texture names of texture_lists.json"""
    by_name = {}
    for h, refs in H.items():
        for l, t, n, w, hh in refs: by_name.setdefault(f'{t}/{n}', set()).add(h)
    return {k: sorted({h for n in v for h in by_name.get(n, ())}) for k, v in lists.items() if not k.startswith('_')}


def plan(game, lists):
    H = game.hashes()
    conf = resolve_lists(H, lists)
    special = {h for k, v in conf.items() if k != 'rtx.animatedWaterTextures' for h in v}
    cars = game.car_txds()
    jobs, waters = [], []
    for h, refs in sorted(H.items()):
        if h in special: continue
        refs = [x for x in refs if VALID.match(x[2]) and 0 < x[3] <= 4096 and 0 < x[4] <= 4096]
        if not refs: continue   # broken TXD entries (islandlodcomindnt has garbage names and sizes)
        names = sorted({(t, n) for l, t, n, w, hh in refs})
        if any(n == 'water_old' for _, n in names): waters.append(h); continue
        cat = classify(names, cars)
        if cat is None: continue
        jobs.append(dict(h=h, cat=cat, names=[f'{t}/{n}' for t, n in names], ref=refs[0][:3]))
    # the plugin draws untextured vehicle parts with its own 32x32 white texture (A8R8G8B8, B G R A in memory)
    for cat, bgra in (('paint', b'\xff\xff\xff\xff'), ('carglass', b'\xfe\xfe\xfe\xff')):
        h = gamefiles.h3(bgra * 1024)
        jobs.append(dict(h=h, cat=cat, names=['plugin/untextured_' + cat], ref=None,
                         pixel=(bgra[2], bgra[1], bgra[0], bgra[3])))
    return H, conf, jobs, waters


def make(job, game, models, tex):
    """write the textures of one material, return its mod.usda block"""
    h, cat = job['h'], job['cat']
    r, m, e, thr = CAT[cat]
    names = job['names']
    if job['ref'] is None:
        orig = Image.new('RGBA', (32, 32), job['pixel'])
    else:
        orig = game.picture(*job['ref'])
        if orig is None: return None
    orig = orig.convert('RGBA')
    alpha = orig.getchannel('A').getextrema()[0] < 255
    if not alpha: orig = orig.convert('RGB')
    upscaled = job['ref'] is not None and min(orig.size) >= 8 and max(orig.size) <= 256
    alb = pbrify.upscale(models['up'], orig, CAP) if upscaled else pbrify.cap(orig.convert('RGBA'), CAP)
    if cat == 'plain' and all(n.endswith('/tyre64a') for n in names) and max(orig.size) <= 64:
        cat = 'wheel_tread'; r, m, e, thr = CAT[cat]
        alb = texgen.tread(alb).convert('RGBA')
        diffuse = h + '_tread.dds'; texgen.write_dds_bc(tex + diffuse, alb)
    elif upscaled:
        diffuse = h + '_p4.dds'; texgen.write_dds_bc(tex + diffuse, alb)
    else:
        diffuse = h + '.dds'; texgen.write_dds(tex + diffuse, alb)
    extra = []
    own_rough = False
    if e:
        texgen.write_dds(tex + h + '_em.dds', texgen.emissive_mask(alb, thr))
        extra += ['bool inputs:enable_emission = 1', f'asset inputs:emissive_mask_texture = @./textures/{h}_em.dds@',
                  f'float inputs:emissive_intensity = {e}']
    if cat == 'glass':
        texgen.write_dds(tex + h + '_gr.dds', texgen.glass_rough(alb).convert('RGBA')); own_rough = True
        extra.append(f'asset inputs:reflectionroughness_texture = @./textures/{h}_gr.dds@')
    if cat in wall_windows.CATS and not e and wall_windows.wanted(names):
        em = wall_windows.mask(alb.convert('RGB'), h, ' '.join(names).lower())
        if em is not None:
            texgen.write_dds(tex + h + '_ww.dds', em)
            extra += ['bool inputs:enable_emission = 1', f'asset inputs:emissive_mask_texture = @./textures/{h}_ww.dds@',
                      f'float inputs:emissive_intensity = {EMISSIVE_WINDOWS}']
    if cat == 'wheel':
        met, rough = texgen.wheel_maps(alb); own_rough = True
        texgen.write_dds(tex + h + '_met.dds', met); texgen.write_dds(tex + h + '_rough.dds', rough)
        extra += [f'asset inputs:metallic_texture = @./textures/{h}_met.dds@',
                  f'asset inputs:reflectionroughness_texture = @./textures/{h}_rough.dds@']
    smooth = cat in SMOOTH or job['ref'] is None
    if not smooth:
        rgb = alb.convert('RGB'); d = np.asarray(rgb, np.float32) / 255.0
        n = pbrify.run(models['normal'], d) * 2 - 1
        k = NK * (0.5 if any(SIGN_RX.search(x.split('/')[1]) for x in names) else 1.0)
        if alpha:   # no relief on cut-out edges (fences, foliage, decals)
            a = np.asarray(alb.getchannel('A').filter(ImageFilter.MinFilter(5)), np.float32) / 255.0
            k = k * np.clip((a - 0.5) * 4, 0, 1)[..., None]
        n[..., :2] *= k
        n /= np.linalg.norm(n, axis=2, keepdims=True) + 1e-6
        texgen.write_dds_bc(tex + h + '_pn.dds', pbrify.hemi_oct(n), 'BC5')
        extra.insert(0, f'asset inputs:normalmap_texture = @./textures/{h}_pn.dds@')
        if not own_rough:
            rr = pbrify.run(models['rough'], d)[..., 0]
            rr = np.clip(r + (rr - rr.mean()) * RV, max(0.02, r - RF), 1.0)
            ri = Image.fromarray((rr * 255 + 0.5).astype(np.uint8), 'L')
            ri = ri.filter(ImageFilter.GaussianBlur(max(1.0, ri.size[0] / 512)))  # fine grain shimmers when wet
            texgen.write_dds_bc(tex + h + '_pr.dds', ri.convert('RGB'))
            extra.insert(0, f'asset inputs:reflectionroughness_texture = @./textures/{h}_pr.dds@')
        if cat in POM and not any(x.split('/')[1].startswith('curb') for x in names):
            hg = pbrify.run(models['height'], np.asarray(rgb.filter(ImageFilter.GaussianBlur(0.8)), np.float32) / 255.0)[..., 0]
            lo, hi = np.percentile(hg, 2), np.percentile(hg, 99.5)
            hg = np.clip((hg - lo) / max(1e-3, hi - lo), 0.0, 1.0)
            texgen.write_height_dds(tex + h + '_ph.dds', Image.fromarray((hg * 255 + 0.5).astype(np.uint8), 'L'))
            extra += [f'asset inputs:height_texture = @./textures/{h}_ph.dds@', f'float inputs:displace_in = {POM[cat]}']
    return material(h, f'\n                asset inputs:diffuse_texture = @./textures/{diffuse}@', r, m,
                    ''.join('\n                ' + x for x in extra))


def write_conf(src, dst, conf):
    lines = open(src, encoding='utf-8').read().splitlines()
    done = set()
    for i, l in enumerate(lines):
        k = l.split('=')[0].strip()
        if k in conf:
            lines[i] = f'{k} = ' + ', '.join('0x' + h for h in conf[k]); done.add(k)
    lines += [f'{k} = ' + ', '.join('0x' + h for h in v) for k, v in conf.items() if k not in done]
    open(dst, 'w', encoding='utf-8', newline='\n').write('\n'.join(lines) + '\n')


def main():
    here = os.path.dirname(os.path.abspath(__file__))
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('--game', required=True)
    ap.add_argument('--models', required=True, help='PBRify_Remix Models folder (or a folder that contains it)')
    ap.add_argument('--out', required=True, help='mod folder: <game>/rtx-remix/mods/gta3rtx')
    ap.add_argument('--conf-in', default=os.path.join(here, 'rtx.conf.in'))
    ap.add_argument('--conf-out', default=None)
    ap.add_argument('--lists', default=os.path.join(here, 'texture_lists.json'))
    ap.add_argument('--limit', type=int, default=0, help='only the first N textures (test)')
    a = ap.parse_args()

    game = gamefiles.Game(a.game)
    print('reading game textures...', flush=True)
    H, conf, jobs, waters = plan(game, json.load(open(a.lists, encoding='utf-8')))
    print(f'{len(H)} textures, {len(jobs)} materials, water {len(waters)}, '
          + ', '.join(f'{k} {len(v)}' for k, v in conf.items()), flush=True)
    if a.conf_out: write_conf(a.conf_in, a.conf_out, conf); print('written', a.conf_out, flush=True)

    tex = os.path.join(a.out, 'textures') + os.sep
    os.makedirs(tex, exist_ok=True)
    state_f = os.path.join(a.out, 'build-state.json')
    state = json.load(open(state_f, encoding='utf-8')) if os.path.exists(state_f) else {}
    if state.get('_build') != BUILD: state = {'_build': BUILD}
    todo = [j for j in jobs if j['h'] not in state]
    if a.limit: todo = todo[:a.limit]
    if todo:
        import torch
        if not torch.cuda.is_available(): sys.exit('CUDA is not available: PyTorch needs an NVIDIA GPU and driver')
        mdir = pbrify.find_models(a.models)
        if not mdir: sys.exit('PBRify models not found under ' + a.models)
        models = {k: pbrify.load(mdir, k) for k in pbrify.FILES}
        print(f'{len(todo)} to build on {torch.cuda.get_device_name(0)}', flush=True)
    t0 = time.time(); fails = 0
    for i, j in enumerate(todo):
        try:
            block = make(j, game, models, tex)
        except Exception as e:
            print('FAIL', j['h'], j['names'][:2], repr(e)[:200], flush=True); fails += 1; continue
        if block: state[j['h']] = block
        if (i + 1) % 50 == 0 or i + 1 == len(todo):
            json.dump(state, open(state_f, 'w', encoding='utf-8'))
            el = time.time() - t0
            print(f'{i + 1}/{len(todo)}  ~{el / (i + 1) * (len(todo) - i - 1) / 60:.0f} min left', flush=True)
    if not os.path.exists(tex + 'water_normal.dds'): texgen.write_dds(tex + 'water_normal.dds', texgen.water_normal())
    blocks = [state[j['h']] for j in jobs if j['h'] in state] + [water(h) for h in waters]
    open(os.path.join(a.out, 'mod.usda'), 'w', encoding='utf-8', newline='\n').write(
        '#usda 1.0\n(\n    doc = "GTA III (3) RTX Remix ' + BUILD + ': materials built from the game\'s own textures '
        '(builder/build_mod.py)"\n    upAxis = "Z"\n)\n\nover "RootNode"\n{\n    over "Looks"\n    {\n'
        + '\n'.join(blocks) + '    }\n}\n')
    print(f'mod.usda: {len(blocks)} materials; failed {fails}', flush=True)
    if fails: sys.exit(1)


if __name__ == '__main__':
    main()
