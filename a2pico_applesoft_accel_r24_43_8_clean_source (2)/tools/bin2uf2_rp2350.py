#!/usr/bin/env python3
import argparse, struct
from pathlib import Path

UF2_MAGIC_START0 = 0x0A324655
UF2_MAGIC_START1 = 0x9E5D5157
UF2_MAGIC_END    = 0x0AB16F30
UF2_FLAG_FAMILY_ID = 0x00002000
RP2350_ARM_S_FAMILY = 0xE48BFF59
PAYLOAD = 256
BASE = 0x10000000

def convert(src: bytes, base=BASE, family=RP2350_ARM_S_FAMILY) -> bytes:
    nblocks = (len(src) + PAYLOAD - 1) // PAYLOAD
    out = bytearray()
    pad = bytes(476 - PAYLOAD)
    for block_no in range(nblocks):
        off = block_no * PAYLOAD
        chunk = src[off:off+PAYLOAD]
        if len(chunk) < PAYLOAD:
            chunk += bytes(PAYLOAD - len(chunk))
        header = struct.pack('<8I',
            UF2_MAGIC_START0, UF2_MAGIC_START1, UF2_FLAG_FAMILY_ID,
            base + off, PAYLOAD, block_no, nblocks, family)
        block = header + chunk + pad + struct.pack('<I', UF2_MAGIC_END)
        assert len(block) == 512
        out += block
    return bytes(out)

def main():
    ap = argparse.ArgumentParser(description='Wrap a contiguous RP2350 ARM-S flash binary in UF2.')
    ap.add_argument('input')
    ap.add_argument('output')
    ap.add_argument('--base', type=lambda x:int(x,0), default=BASE)
    ap.add_argument('--family', type=lambda x:int(x,0), default=RP2350_ARM_S_FAMILY)
    ns = ap.parse_args()
    src = Path(ns.input).read_bytes()
    Path(ns.output).write_bytes(convert(src, ns.base, ns.family))

if __name__ == '__main__': main()
