#!/usr/bin/env python3
"""mkjo: gcc -> ELF -> objcopy -O binary -> jell-o (.jo)
usage: mkjo.py in.elf out.jo [--stack N] [--server] [--objcopy PATH] [--nm PATH]"""
import argparse, struct, subprocess, tempfile, os, sys
MAGIC = 0x4F4C4C454A5A4E55

p = argparse.ArgumentParser()
p.add_argument("elf"); p.add_argument("out")
p.add_argument("--stack", type=lambda x: int(x, 0), default=0)
p.add_argument("--server", action="store_true")
p.add_argument("--objcopy", default="objcopy"); p.add_argument("--nm", default="nm")
a = p.parse_args()

def sym(name):
    for l in subprocess.check_output([a.nm, a.elf], text=True).splitlines():
        f = l.split()
        if len(f) == 3 and f[2] == name: return int(f[0], 16)
    sys.exit(f"mkjo: symbol {name} missing (link with jo.ld)")

start, iend, mend, entry = sym("__jo_start"), sym("__jo_image_end"), sym("__jo_mem_end"), sym("_start")
with tempfile.TemporaryDirectory() as d:
    binp = os.path.join(d, "x.bin")
    subprocess.check_call([a.objcopy, "-O", "binary", a.elf, binp])
    payload = open(binp, "rb").read()
payload = payload[: iend - start]          # drop anything past file-backed end
flags = 2 if a.server else 0
hdr = struct.pack("<8Q", MAGIC, 1, flags, start, entry - start,
                  len(payload), mend - start, a.stack)
open(a.out, "wb").write(hdr + payload)
print(f"{a.out}: load={start:#x} entry=+{entry-start:#x} image={len(payload)} mem={mend-start}")

