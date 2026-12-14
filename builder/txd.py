import struct, io, sys
from PIL import Image
def chunks(b, off, end):
    while off + 12 <= end:
        t, s, v = struct.unpack_from('<III', b, off)
        yield t, off + 12, s
        off += 12 + s
def dds(fourcc, w, h, data):
    hdr = struct.pack('<4sIIIIIII44xII4sIIIIIIIIII', b'DDS ', 124, 0x81007, h, w, len(data), 0, 1,
                      32, 4, fourcc, 0, 0, 0, 0, 0, 0x1000, 0, 0, 0, 0)
    return Image.open(io.BytesIO(hdr + data)).convert('RGBA')
def decode(fmt, w, h, comp, d3dfmt, pal, data):
    f = fmt & 0xF00
    if comp or d3dfmt in (0x31545844, 0x33545844, 0x35545844):
        cc = {1: b'DXT1', 3: b'DXT3', 5: b'DXT5'}.get(comp) or struct.pack('<I', d3dfmt)
        return dds(cc, w, h, data)
    if fmt & 0x2000 and pal is not None:
        im = Image.frombuffer('P', (w, h), data[:w*h], 'raw', 'P', 0, 1)
        rgba = [tuple(pal[i*4:i*4+4]) for i in range(256)]
        return Image.frombytes('RGBA', (w, h), bytes(c for i in im.getdata() for c in rgba[i]))
    if f == 0x500: return Image.frombuffer('RGBA', (w, h), data[:w*h*4], 'raw', 'BGRA', 0, 1).copy()
    if f == 0x600: return Image.frombuffer('RGB', (w, h), data[:w*h*4], 'raw', 'BGRX', 0, 1).convert('RGBA')
    if f == 0x200: return Image.frombuffer('RGB', (w, h), data[:w*h*2], 'raw', 'BGR;16', 0, 1).convert('RGBA')
    if f == 0x100: return Image.frombuffer('RGB', (w, h), data[:w*h*2], 'raw', 'BGR;15', 0, 1).convert('RGBA')
    return None
def read_txd(b):
    out = []
    for t, o, s in chunks(b, 0, len(b)):
        if t != 0x16: continue
        for t2, o2, s2 in chunks(b, o, o + s):
            if t2 != 0x15: continue
            for t3, o3, s3 in chunks(b, o2, o2 + s2):
                if t3 != 1: continue
                plat, flt = struct.unpack_from('<II', b, o3)
                name = b[o3+8:o3+40].split(b'\0')[0].decode('latin1')
                fmt, d3dfmt, w, h, depth, nl, rt, comp = struct.unpack_from('<IIHHBBBB', b, o3 + 72)
                p = o3 + 88
                pal = None
                if fmt & 0x2000: pal = b[p:p+1024]; p += 1024
                elif fmt & 0x4000: pal = b[p:p+64]; p += 64
                sz = struct.unpack_from('<I', b, p)[0]
                data = b[p+4:p+4+sz]
                try: img = decode(fmt, w, h, comp if plat == 8 else 0, d3dfmt if plat == 9 else 0, pal, data)
                except Exception as e: img = None
                out.append((name, w, h, fmt, comp, d3dfmt, img))
                break
    return out
if __name__ == '__main__':
    b = open(sys.argv[1], 'rb').read()
    for n, w, h, fmt, comp, d3, img in read_txd(b):
        print(n, w, h, hex(fmt), comp, hex(d3), 'ok' if img else 'no')
