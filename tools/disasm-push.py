import struct, os, sys
from capstone import Cs, CS_ARCH_X86, CS_MODE_64

path = os.path.expandvars(r'%LOCALAPPDATA%\Bloxstrap\Versions\version-70bb79661b974de9\RobloxPlayerBeta.exe')
data = open(path, 'rb').read()
pe = struct.unpack_from('<I', data, 0x3C)[0]
nsec = struct.unpack_from('<H', data, pe + 6)[0]
optsz = struct.unpack_from('<H', data, pe + 20)[0]
opt = pe + 24
image_base = struct.unpack_from('<Q', data, opt + 24)[0]
secoff = opt + optsz
sections = []
for i in range(nsec):
    o = secoff + i * 40
    name = data[o:o+8].rstrip(b'\0').decode('ascii', 'replace')
    vsize, vaddr, rawsize, rawptr = struct.unpack_from('<IIII', data, o + 8)
    sections.append((name, vaddr, vsize, rawptr, rawsize))

def rva_to_off(rva):
    for name, vaddr, vsize, rawptr, rawsize in sections:
        if vaddr <= rva < vaddr + max(vsize, rawsize):
            d = rva - vaddr
            if d < rawsize:
                return rawptr + d
    return None

md = Cs(CS_ARCH_X86, CS_MODE_64)
md.detail = False

def disasm(rva, n, label):
    off = rva_to_off(rva)
    print(f'=== {label} RVA {rva:#x} (VA {image_base + rva:#x}) file {off:#x}')
    if off is None:
        print('  unmapped')
        return
    chunk = data[off:off+n]
    print('  bytes:', chunk[:32].hex(' '))
    code = md.disasm(chunk, image_base + rva)
    for ins in code:
        mark = ''
        if ins.address == image_base + 0x64420F0:
            mark = '   <== CRASH'
        if ins.address == image_base + 0x1F91AE4:
            mark = '   <== return addr'
        print(f'  {ins.address:#x}: {ins.mnemonic:8s} {ins.op_str}{mark}')

disasm(0x1F91900, 0x260, 'InstanceBridge::Push')
disasm(0x64420C0, 0x80, 'crash site')
disasm(0x1F91AC0, 0x60, 'push tail')
