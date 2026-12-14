"""PBRify_Remix 1.7.2 models (Kim2091, CC0): 4x albedo upscaler and the normal / roughness / height generators."""
import os

import numpy as np
from PIL import Image

FILES = {'up': '4x-PBRify-UpscalerV4.safetensors', 'normal': '1x-PBRify_NormalV3.pth',
         'rough': '1x-PBRify_RoughnessV2.pth', 'height': '1x-PBRify_Height.pth'}


def find_models(root):
    """the Models folder of an unpacked PBRify_Remix release, anywhere under root"""
    for d, _, files in os.walk(root):
        if all(f in files for f in FILES.values()): return d
    return None


def load(folder, key):
    import spandrel
    import torch
    p = os.path.join(folder, FILES[key])
    if p.endswith('.safetensors'):
        from safetensors.torch import load_file
        sd = load_file(p)
    else:
        sd = torch.load(p, map_location='cpu', weights_only=True)
    m = spandrel.ModelLoader().load_from_state_dict(sd)
    return m.eval().cuda().half() if m.supports_half else m.eval().cuda()


def run(model, img, tile=256, pad=16):
    """float HxWx3 0..1 -> model output HsxWsxC, tiled with overlap"""
    import torch
    with torch.no_grad():
        s = model.scale; h, w, _ = img.shape
        t = torch.from_numpy(np.ascontiguousarray(img)).permute(2, 0, 1)[None]
        dt = next(model.model.parameters()).dtype
        out = None
        for y in range(0, h, tile):
            for x in range(0, w, tile):
                y0, x0 = max(0, y - pad), max(0, x - pad)
                y1, x1 = min(h, y + tile + pad), min(w, x + tile + pad)
                r = model(t[:, :, y0:y1, x0:x1].cuda().to(dt)).float().clamp(0, 1)[0].permute(1, 2, 0).cpu().numpy()
                if out is None: out = np.zeros((h * s, w * s, r.shape[2]), np.float32)
                hh, ww = min(tile, h - y) * s, min(tile, w - x) * s
                out[y * s:y * s + hh, x * s:x * s + ww] = r[(y - y0) * s:(y - y0) * s + hh, (x - x0) * s:(x - x0) * s + ww]
        return out


def cap(im, n):
    if max(im.size) <= n: return im
    return im.resize((im.size[0] * n // max(im.size), im.size[1] * n // max(im.size)), Image.LANCZOS)


def upscale(model, im, limit):
    """game texture -> RGBA x4; wrap-padded so tiling textures stay seamless; alpha = the game's alpha (Lanczos)"""
    im = im.convert('RGBA'); w, h = im.size; p, q = max(4, w // 8), max(4, h // 8)
    rgb = np.asarray(im.convert('RGB'), np.float32) / 255.0
    big = np.tile(rgb, (3, 3, 1))[h - q:2 * h + q, w - p:2 * w + p]
    o = run(model, big, tile=128)[4 * q:4 * (q + h), 4 * p:4 * (p + w)]
    out = Image.fromarray((np.clip(o, 0, 1) * 255 + 0.5).astype(np.uint8), 'RGB').convert('RGBA')
    a = im.getchannel('A')
    if a.getextrema()[0] < 255: out.putalpha(a.resize(out.size, Image.LANCZOS))
    return cap(out, limit)


def hemi_oct(n_dx):
    """DirectX-convention unit normals -> the hemi-octahedral RG encoding Remix decodes (OpenGL green)"""
    nx, ny, nz = n_dx[..., 0], -n_dx[..., 1], np.abs(n_dx[..., 2])
    s = np.abs(nx) + np.abs(ny) + nz + 1e-6
    tx, ty = nx / s, ny / s
    rg = np.stack([(tx + ty) * 127.5 + 127.5, (tx - ty) * 127.5 + 127.5, np.zeros_like(tx)], 2)
    return Image.fromarray(np.clip(rg + 0.5, 0, 255).astype(np.uint8), 'RGB')
