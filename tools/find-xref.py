import struct, os, re

p = os.path.expandvars(r'%LOCALAPPDATA%\Bloxstrap\Versions\version-70bb79661b974de9\RobloxPlayerBeta.exe')
data = open(p, 'rb').read()

pe = struct.unpack_from('<I', data, 0x3C)[0]
assert data[pe:pe+4] == b'PE\0\0'
nsect = struct.unpack_from('<H', data, pe + 6)[0]
opt_size = struct.unpack_from('<H', data, pe + 20)[0]
opt = pe + 24
magic = struct.unpack_from('<H', data, opt)[0]
image_base = struct.unpack_from('<Q', data, opt + 24)[0] if magic == 0x20b else struct.unpack_from('<I', data, opt + 28)[0]
print('magic', hex(magic), 'image_base', hex(image_base), 'sections', nsect)

sects = []
sec_off = opt + opt_size
for i in range(nsect):
    o = sec_off + i * 40
    name = data[o:o+8].rstrip(b'\0').decode('latin1')
    vsize, va, rawsize, rawptr = struct.unpack_from('<IIII', data, o + 8)
    sects.append((name, va, vsize, rawptr, rawsize))
    print(f'{name:8} va={va:#x} vsize={vsize:#x} raw={rawptr:#x} rawsize={rawsize:#x}')

def off_to_va(off):
    for name, va, vsize, rawptr, rawsize in sects:
        if rawptr <= off < rawptr + rawsize:
            return image_base + va + (off - rawptr)
    return None

def va_to_off(v):
    rva = v - image_base
    for name, va, vsize, rawptr, rawsize in sects:
        if va <= rva < va + max(vsize, rawsize):
            return rawptr + (rva - va)
    return None

needle = b'Cannot construct player information to send to server'
foff = data.find(needle)
va = off_to_va(foff)
print('string file off', hex(foff), 'va', hex(va))
print('term', data[foff+len(needle):foff+len(needle)+40])

# find absolute pointer references anywhere
ptr = struct.pack('<Q', va)
locs = [m.start() for m in re.finditer(re.escape(ptr), data)]
print('abs ptr refs:', len(locs), [hex(x) for x in locs[:10]])

# scan .text for RIP-relative lea/mov referencing the string
text = next(s for s in sects if s[0] == '.text')
tname, tva, tvsize, traw, trawsize = text
body = data[traw:traw+trawsize]
hits = []
for i in range(len(body) - 7):
    # REX.W + 8D /r  (lea r64, [rip+disp32])  : 48 8D xx
    if body[i] == 0x48 and body[i+1] == 0x8D and (body[i+2] & 0xC7) == 0x05:
        disp = struct.unpack_from('<i', body, i+3)[0]
        insn_va = image_base + tva + i
        target = insn_va + 7 + disp
        if target == va:
            hits.append(insn_va)
print('rip-relative lea refs:', len(hits), [hex(x) for x in hits[:10]])
# also 'mov r64, [rip+disp]' with 48 8B xx
for i in range(len(body) - 7):
    if body[i] == 0x48 and body[i+1] == 0x8B and (body[i+2] & 0xC7) == 0x05:
        disp = struct.unpack_from('<i', body, i+3)[0]
        insn_va = image_base + tva + i
        if insn_va + 7 + disp == va:
            print('mov ref at', hex(insn_va))
