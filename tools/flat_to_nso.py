#!/usr/bin/env python3
"""Rebuilds an NSO (uncompressed) from a flat memory image (the `analysis/<module>.bin` files of a game data pack), so
`python -m recomp` can recompile a game whose original NSO is not at hand.

The image is text | rodata | data at module-relative addresses, starting with the MOD0 pointer. What it lacks is the
NSO header's segment table, so the boundaries are derived from the image itself:
  - ro starts at the page of the lowest dynamic table (.rela.dyn is the first thing after the module-name record);
  - data starts at the first page holding a relocated pointer (every relocation target lies in writable memory);
  - bss comes from MOD0.
`--check <real NSO>` compares the derived boundaries with a real NSO's header (calibration).

usage: flat_to_nso.py <image.bin> <out.nso> [--check <real nso>]
"""
import argparse
import struct
import sys
import os

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..'))
from recomp import nso  # noqa: E402

PAGE = 0x1000


def up(v):
    return (v + PAGE - 1) & ~(PAGE - 1)


def eh_frame_text_end(m, hdr_start):
    """The highest address any FDE of .eh_frame_hdr's table covers."""
    version, enc_frame, enc_count, enc_table = struct.unpack_from('<BBBB', m.image, hdr_start)
    assert version == 1 and enc_count == 0x03 and enc_table == 0x3b, (version, hex(enc_frame), hex(enc_count), hex(enc_table))
    count = struct.unpack_from('<I', m.image, hdr_start + 8)[0]
    table = hdr_start + 12
    end = 0
    for k in range(count):
        # entries: (initial_location, fde_address) as 32-bit offsets relative to the start of .eh_frame_hdr
        loc, fde = struct.unpack_from('<ii', m.image, table + 8 * k)
        start = hdr_start + loc
        # the FDE: length, CIE pointer, pc_begin(4, pcrel sdata4), pc_range(4)
        a = hdr_start + fde
        length = struct.unpack_from('<I', m.image, a)[0]
        if length == 0:
            continue
        rng = struct.unpack_from('<I', m.image, a + 12)[0]
        end = max(end, start + rng)
    return end, count


def derive(image):
    m = nso.Module(name='flat', image=bytearray(image), text=(0, len(image)), ro=(0, 0), data=(0, 0), bss=(0, 0))
    nso._parse_mod0(m)
    hdr = m.eh_frame_hdr[0]
    text_end, fdes = eh_frame_text_end(m, hdr)  # the last code a function covers: ro cannot start before it
    tables = [m.dynamic[k] for k in (nso.DT_RELA, nso.DT_JMPREL, nso.DT_HASH, nso.DT_GNU_HASH, nso.DT_SYMTAB, nso.DT_STRTAB)
              if k in m.dynamic]
    ro_start = min(tables) & ~(PAGE - 1)
    assert ro_start >= text_end - PAGE, (hex(ro_start), hex(text_end))
    first_reloc = min(r.offset for r in m.relocs if r.offset >= ro_start)
    data_start = first_reloc & ~(PAGE - 1)
    return m, ro_start, data_start, fdes


def build(image, ro_start, data_start, bss_size):
    segs = [(0, image[:ro_start]), (ro_start, image[ro_start:data_start]), (data_start, image[data_start:])]
    header = bytearray(0x100)
    header[0:4] = b'NSO0'
    struct.pack_into('<I', header, 0x0C, 0)  # no compression, no hashes
    off = 0x100
    for i, (mem, blob) in enumerate(segs):
        struct.pack_into('<III', header, 0x10 + i * 0x10, off, mem, len(blob))
        struct.pack_into('<I', header, 0x60 + i * 4, len(blob))
        off += len(blob)
    struct.pack_into('<I', header, 0x3C, bss_size)
    return bytes(header) + b''.join(b for _, b in segs)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('image')
    ap.add_argument('out')
    ap.add_argument('--check')
    a = ap.parse_args()
    image = open(a.image, 'rb').read()
    m, ro_start, data_start, fdes = derive(image)
    print(f'{a.image}: {len(image):#x} bytes, {fdes} FDEs, bss {m.bss[0]:#x}+{m.bss[1]:#x}')
    print(f'derived: text 0..{ro_start:#x}, ro {ro_start:#x}..{data_start:#x}, data {data_start:#x}..{len(image):#x}')
    if a.check:
        real = nso.load(a.check)
        print(f'real:    text 0..{real.text[1]:#x}, ro {real.ro[0]:#x}..{real.ro[0] + real.ro[1]:#x}, '
              f'data {real.data[0]:#x}..{real.data[0] + real.data[1]:#x}, bss {real.bss[0]:#x}+{real.bss[1]:#x}')
    open(a.out, 'wb').write(build(image, ro_start, data_start, m.bss[1]))
    print('wrote', a.out)


if __name__ == '__main__':
    main()
