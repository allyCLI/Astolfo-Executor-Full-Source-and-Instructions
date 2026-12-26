import sys
from capstone import Cs, CS_ARCH_X86, CS_MODE_64


def main() -> int:
    if len(sys.argv) < 3:
        print("usage: disasm-bin.py <file> <rva-hex> [length]")
        return 2
    path = sys.argv[1]
    rva = int(sys.argv[2], 16)
    data = open(path, "rb").read()
    if len(sys.argv) > 3:
        data = data[: int(sys.argv[3], 0)]
    md = Cs(CS_ARCH_X86, CS_MODE_64)
    md.detail = False
    for ins in md.disasm(data, rva):
        print(f"{ins.address:#010x}  {ins.mnemonic:10s} {ins.op_str}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
