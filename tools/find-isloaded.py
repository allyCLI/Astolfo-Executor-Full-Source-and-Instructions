import struct, re, os, sys

path = os.path.expandvars(r'%LOCALAPPDATA%\Bloxstrap\Versions\version-70bb79661b974de9\RobloxPlayerBeta.exe')
data = open(path, 'rb').read()
print('file size', len(data))

pe = struct.unpack_from('<I', data, 0x3C)[0]
assert data[pe:pe+4] == b'PE\0\0', 'not PE'
nsec = struct.unpack_from('<H', data, pe + 6)[0]
optsz = struct.unpack_from('<H', data, pe + 20)[0]
opt = pe + 24
magic = struct.unpack_from('<H', data, opt)[0]
print('pe off', hex(pe), 'magic', hex(magic), 'sections', nsec)
if magic == 0x20B:
    image_base = struct.unpack_from('<Q', data, opt + 24)[0]
else:
    image_base = struct.unpack_from('<I', data, opt + 28)[0]
print('image base', hex(image_base))

secoff = opt + optsz
sections = []
for i in range(nsec):
    o = secoff + i * 40
    name = data[o:o+8].rstrip(b'\0').decode('ascii', 'replace')
    vsize, vaddr, rawsize, rawptr = struct.unpack_from('<IIII', data, o + 8)
    sections.append((name, vaddr, vsize, rawptr, rawsize))
    print(f'{name:10s} rva={vaddr:#010x} vsize={vsize:#010x} raw={rawptr:#010x} rawsize={rawsize:#010x}')

def rva_to_off(rva):
    for name, vaddr, vsize, rawptr, rawsize in sections:
        if vaddr <= rva < vaddr + max(vsize, rawsize):
            delta = rva - vaddr
            if delta < rawsize:
                return rawptr + delta
    return None

def off_to_rva(off):
    for name, vaddr, vsize, rawptr, rawsize in sections:
        if rawptr <= off < rawptr + rawsize:
            return vaddr + (off - rawptr)
    return None

def section_of(off):
    for name, vaddr, vsize, rawptr, rawsize in sections:
        if rawptr <= off < rawptr + rawsize:
            return name
    return None

# locate the literal string
lit = b'IsLoaded\x00'
hits = [m.start() for m in re.finditer(re.escape(lit), data)]
print('\n"IsLoaded" literal hits:', len(hits))
vas = []
for h in hits:
    rva = off_to_rva(h)
    sec = section_of(h)
    if rva is None:
        continue
    vas.append(image_base + rva)
    before = data[max(0, h - 32):h]
    print(f'  off={h:#x} sec={sec} va={image_base + rva:#x} before={before!r}')

# scan .rdata for qword pointers to those VAs
print('\npointer scan:')
found = []
for va in vas:
    pat = struct.pack('<Q', va)
    for m in re.finditer(re.escape(pat), data):
        o = m.start()
        sec = section_of(o)
        if sec != '.rdata':
            continue
        found.append((va, o))
        print(f'  ref to {va:#x} at off={o:#x} sec={sec} rva={off_to_rva(o):#x}')

print('\ncontext of refs:')
for va, o in found[:12]:
    base = o - 0x40
    print(f'--- ref at {o:#x} (rva {off_to_rva(o):#x})')
    for i in range(16):
        p = base + i * 8
        if p < 0 or p + 8 > len(data):
            continue
        q = struct.unpack_from('<Q', data, p)[0]
        note = ''
        r = off_to_rva(p)
        if r is not None:
            note = f' (rva {r:#x})'
        if q == va:
            note += '  <== IsLoaded name'
        # printable string target?
        if q and len(data) > q - image_base >= 0:
            pass
        print(f'  {p:#x} {q:#018x}{note}')
