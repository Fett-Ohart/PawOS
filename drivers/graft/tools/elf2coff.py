#!/usr/bin/env python3
#
# PROJECT:     PawOS driver graft
# LICENSE:     GPL-2.0-only (https://spdx.org/licenses/GPL-2.0-only)
# PURPOSE:     Turns a Linux object file into a Windows one, so our linker can use it
#
# Why not objcopy: it turns position-relative addresses into absolute ones on the way.
#
# usage: elf2coff.py in.o out.obj [--border host_ --entry kpi_]
#
# With --border and --entry it also guards the border: the Linux side may only ask for
# functions that start with host_, and only its kpi_ functions can be seen from outside.
# Everything else becomes private. That matters, because both sides have a memcpy, and
# they take their parameters in different registers.

import argparse
import struct
import sys

R_64, R_PC32, R_PLT32 = 1, 2, 4
SHT_PROGBITS, SHT_SYMTAB, SHT_RELA, SHT_NOBITS = 1, 2, 4, 8
SHF_WRITE, SHF_ALLOC, SHF_EXEC = 1, 2, 4
STT_SECTION, STT_FILE = 3, 4


def die(text):
    sys.exit("elf2coff: " + text)


def cstr(blob, at):
    return blob[at:blob.index(b"\0", at)].decode()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("source")
    ap.add_argument("target")
    ap.add_argument("--border")
    ap.add_argument("--entry")
    args = ap.parse_args()

    elf = open(args.source, "rb").read()
    if elf[:6] != b"\x7fELF\x02\x01" or struct.unpack_from("<HH", elf, 16) != (1, 62):
        die(args.source + " is not a 64-bit x86 Linux object file")
    shoff = struct.unpack_from("<Q", elf, 40)[0]
    shentsize, shnum, shstrndx = struct.unpack_from("<HHH", elf, 58)

    raw = [struct.unpack_from("<IIQQQQIIQQ", elf, shoff + i * shentsize) for i in range(shnum)]
    keys = ("name", "type", "flags", "addr", "offset", "size", "link", "info", "align", "entsize")
    sections = [dict(zip(keys, r)) for r in raw]
    names = elf[sections[shstrndx]["offset"]:][:sections[shstrndx]["size"]]
    for s in sections:
        s["name"] = cstr(names, s["name"])
        s["data"] = b"" if s["type"] == SHT_NOBITS else elf[s["offset"]:s["offset"] + s["size"]]

    strings = bytearray(4)

    def coff_name(name):
        b = name.encode()
        if len(b) <= 8:
            return b.ljust(8, b"\0")
        at = len(strings)
        strings.extend(b + b"\0")
        return struct.pack("<II", 0, at)

    # Sections: only what ends up in memory, under the four names the linker script knows
    out, number = [], {}
    for i, s in enumerate(sections):
        if not s["flags"] & SHF_ALLOC or s["name"].startswith((".eh_frame", ".note")):
            continue
        if s["type"] == SHT_NOBITS:
            name, flags = ".bss", 0xC0000080
        elif s["flags"] & SHF_EXEC:
            name, flags = ".text", 0x60000020
        elif s["flags"] & SHF_WRITE:
            name, flags = ".data", 0xC0000040
        else:
            name, flags = ".rdata", 0x40000040
        align = max(s["align"], 1)
        if align > 8192:
            die("section %s wants an alignment of %d" % (s["name"], align))
        flags |= (align.bit_length()) << 20
        number[i] = len(out) + 1
        out.append({"name": name, "flags": flags, "data": bytearray(s["data"]), "size": s["size"],
                    "relocs": [], "bss": s["type"] == SHT_NOBITS})

    # Symbols
    tab = next(s for s in sections if s["type"] == SHT_SYMTAB)
    symstr = sections[tab["link"]]["data"]
    symbols, index, problems = bytearray(), {}, []
    count = 0
    for i in range(1, tab["size"] // 24):
        nm, info, other, shndx, value, size = struct.unpack_from("<IBBHQQ", tab["data"], i * 24)
        kind, bind = info & 15, info >> 4
        if kind == STT_FILE:
            continue
        name = cstr(symstr, nm)
        if shndx == 0:
            if args.border and not name.startswith(args.border):
                problems.append(name)
            section, storage = 0, 2
        elif shndx in number:
            section = number[shndx]
            public = bind != 0 and (not args.entry or name.startswith(args.entry))
            storage = 2 if public else 3
            if kind == STT_SECTION:
                name = out[section - 1]["name"]
        elif shndx == 0xFFF2:
            die("%s is a common symbol, build with -fno-common" % name)
        else:
            continue
        index[i] = count
        symbols += coff_name(name) + struct.pack("<IhHBB", value, section, 0x20 if kind == 2 else 0, storage, 0)
        count += 1
    if problems:
        die("the Linux side asks for %d words the translator doesn't know:\n  %s"
            % (len(problems), "\n  ".join(sorted(problems))))

    # Relocations. Linux keeps the extra distance in the table, Windows keeps it in the code.
    for s in sections:
        if s["type"] != SHT_RELA or s["info"] not in number:
            continue
        o = out[number[s["info"]] - 1]
        for at in range(0, s["size"], 24):
            offset, info, addend = struct.unpack_from("<QQq", s["data"], at)
            sym, kind = info >> 32, info & 0xFFFFFFFF
            if sym not in index:
                die("a relocation in %s points at something that was left out" % s["name"])
            if kind == R_64:
                struct.pack_into("<q", o["data"], offset, addend)
                coff = 1
            elif kind in (R_PC32, R_PLT32):
                # ELF counts from the field itself, COFF from the byte behind it
                struct.pack_into("<i", o["data"], offset, addend + 4)
                coff = 4
            else:
                die("relocation type %d in %s: build with -fPIE and hidden visibility" % (kind, s["name"]))
            o["relocs"].append(struct.pack("<IIH", offset, index[sym], coff))

    # Write it all down
    body, headers = bytearray(), bytearray()
    start = 20 + 40 * len(out)
    for o in out:
        while (start + len(body)) % 16:
            body.append(0)
        data_at = 0 if o["bss"] else start + len(body)
        if not o["bss"]:
            body += o["data"]
        relocs, n = o["relocs"], len(o["relocs"])
        if n >= 0xFFFF:
            o["flags"] |= 0x01000000
            relocs = [struct.pack("<IIH", n + 1, 0, 0)] + relocs
            n = 0xFFFF
        reloc_at = start + len(body) if n else 0
        body += b"".join(relocs)
        headers += coff_name(o["name"]) + struct.pack("<IIIIIIHHI", 0, 0, o["size"], data_at, reloc_at, 0, n, 0, o["flags"])
    struct.pack_into("<I", strings, 0, len(strings))
    head = struct.pack("<HHIIIHH", 0x8664, len(out), 0, start + len(body), count, 0, 0)
    with open(args.target, "wb") as f:
        f.write(head + headers + body + symbols + strings)


if __name__ == "__main__":
    main()
