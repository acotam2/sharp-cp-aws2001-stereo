#!/usr/bin/env python3
"""flashcheck.py - offline helper for the Sharp speaker flash backup.
Runs on the PC only. It never talks to the speaker.

  python flashcheck.py decode LOG OUT.bin --base 0x21000000 --size 0x140000 [--crc XXXXXXXX]
      Turn a PuTTY log of U-Boot "md.b" output into a binary file. Fails if any
      line is missing, garbled or inconsistent with its ASCII column.
      If the log holds several dumps, add --nth 1, 2, ... to choose one.

  python flashcheck.py check FOLDER
      FOLDER holds mtd0a.bin..mtd8a.bin and mtd0b.bin..mtd8b.bin.
      Checks sizes, compares pass a with pass b, prints CRC32 and SHA-256,
      and checks the kernel image, U-Boot environment and UBI structures.
"""
import argparse, hashlib, os, re, struct, sys, zlib

BLOCK = 0x20000
PARTS = [("IPL0", 0x140000, 0x60000), ("IPL1", 0x1A0000, 0x60000),
         ("UBOOT0", 0x200000, 0x140000), ("UBOOT1", 0x340000, 0x140000),
         ("ENV", 0x480000, 0xC0000), ("KERNEL0", 0x540000, 0x340000),
         ("KERNEL1", 0x880000, 0xA80000), ("CKB", 0x1300000, 0x60000),
         ("UBI", 0x1360000, 0x6CA0000)]
LINE = re.compile(r"^([0-9a-f]{8}):((?: [0-9a-f]{2}){16}) {4}(.*)$")
CMD = re.compile(r"MTK # .*\bmd\.b\b")


def crc(b):
    return zlib.crc32(b) & 0xFFFFFFFF


def decode(a):
    text = open(a.log, "rb").read().decode("latin-1").replace("\r", "")
    chunks = CMD.split(text)[1:]
    if not chunks:
        return "no 'md.b' command found in the log"
    if len(chunks) > 1 and a.nth is None:
        return "log holds %d md.b dumps; choose one with --nth" % len(chunks)
    n = a.nth or 1
    if not 1 <= n <= len(chunks):
        return "--nth is out of range"
    out, want = bytearray(), a.base
    for ln in chunks[n - 1].split("\n")[1:]:
        if len(out) >= a.size:
            break
        m = LINE.match(ln)
        if not m:
            return "bad or missing line, expected address %08x, got: %r" % (want, ln[:90])
        data = bytes.fromhex(m.group(2).replace(" ", ""))
        if int(m.group(1), 16) != want:
            return "gap: expected address %08x, got %s" % (want, m.group(1))
        asc = "".join(chr(c) if 32 <= c < 127 else "." for c in data)
        if m.group(3).rstrip() != asc.rstrip():
            return "hex and ASCII columns disagree at %08x" % want
        out += data
        want += len(data)
    if len(out) != a.size:
        return "decoded %d bytes, expected %d" % (len(out), a.size)
    print("decoded %d bytes  CRC32 %08x" % (len(out), crc(out)))
    if a.crc and int(a.crc, 16) != crc(out):
        return "CRC32 does not match the value U-Boot printed (%s)" % a.crc
    with open(a.out, "wb") as f:
        f.write(out)
    print("wrote", a.out, "- CRC matches U-Boot" if a.crc else "- NOT checked against U-Boot, pass --crc")


def look_uimage(b):
    if b[:4] != b"\x27\x05\x19\x56":
        return None, "no uImage header"
    h = struct.unpack(">7I", b[:28])
    head = b[:4] + b"\0" * 4 + b[8:64]
    size = h[3]
    ok = crc(head) == h[1] and 64 + size <= len(b) and crc(b[64:64 + size]) == h[6]
    return ok, "uImage, data %d bytes, header and data CRC %s" % (size, "OK" if ok else "BAD")


def look_env(b):
    good = []
    for off in range(0, len(b), BLOCK):
        e = b[off:off + BLOCK]
        if struct.unpack("<I", e[:4])[0] == crc(e[5:]):
            good.append("0x%x (flag %d)" % (off, e[4]))
    return bool(good), "valid environment copies at: " + (", ".join(good) or "none")


def look_ubi(b):
    ec = vid = blank = other = 0
    for off in range(0, len(b), BLOCK):
        h = b[off:off + 64]
        if h[:4] == b"UBI#" and crc(h[:60]) ^ 0xFFFFFFFF == struct.unpack(">I", h[60:64])[0]:
            ec += 1
            vid += b[off + 2048:off + 2052] == b"UBI!"
        elif h == b"\xff" * 64:
            blank += 1
        else:
            other += 1
    return ec > 0 and other == 0, "%d blocks with valid UBI header (log showed 869), %d mapped, %d blank, %d unreadable" % (ec, vid, blank, other)


def check(a):
    bad = 0
    for i, (name, off, size) in enumerate(PARTS):
        blobs = []
        for p in "ab":
            fn = os.path.join(a.folder, "mtd%d%s.bin" % (i, p))
            if os.path.exists(fn):
                blobs.append(open(fn, "rb").read())
            else:
                print("FAIL mtd%d %s: %s is missing" % (i, name, fn))
                bad += 1
        if not blobs:
            continue
        b = blobs[0]
        print("\nmtd%d %-8s flash 0x%07x size 0x%07x" % (i, name, off, size))
        print("  CRC32 %08x  SHA-256 %s" % (crc(b), hashlib.sha256(b).hexdigest()))
        for x in blobs:
            if len(x) != size:
                print("  FAIL size is %d, expected %d" % (len(x), size))
                bad += 1
        if len(blobs) == 2:
            if blobs[0] == blobs[1]:
                print("  ok   pass a and pass b are identical")
            else:
                d = [o // BLOCK for o in range(0, size, BLOCK)
                     if blobs[0][o:o + BLOCK] != blobs[1][o:o + BLOCK]]
                print("  FAIL passes differ in %d block(s): %s" % (len(d), d[:20]))
                bad += 1
        if b == b"\xff" * len(b) or b == b"\0" * len(b):
            print("  note partition is entirely blank")
        if name in ("KERNEL0", "KERNEL1", "ENV", "UBI") and len(b) == size:
            ok, msg = {"E": look_env, "K": look_uimage, "U": look_ubi}[name[0]](b)
            # KERNEL1's content was never seen in the logs, so it is informational
            if name == "KERNEL1" and not ok:
                print("  note", msg)
            else:
                print("  ok  " if ok else "  FAIL", msg)
                bad += not ok
    print("\nRESULT:", "ALL CHECKS PASSED" if not bad else "%d PROBLEM(S), do not rely on this dump yet" % bad)
    return bad


ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
sp = ap.add_subparsers(dest="cmd", required=True)
d = sp.add_parser("decode")
d.add_argument("log"); d.add_argument("out")
num = lambda s: int(s, 0)
d.add_argument("--base", type=num, default=0x21000000)
d.add_argument("--size", type=num, required=True)
d.add_argument("--crc"); d.add_argument("--nth", type=int)
c = sp.add_parser("check"); c.add_argument("folder")
a = ap.parse_args()
r = decode(a) if a.cmd == "decode" else check(a)
if r:
    if isinstance(r, str):
        print("FAIL", r)
    sys.exit(1)
