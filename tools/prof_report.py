#!/usr/bin/env python3
"""
Turn a profile dump from the SNES_PROFILE build into a per-function report.

Capture (device connected over USB, game running, press SELECT+L+R to dump):
    python3 tools/prof_report.py --port /dev/ttyACM0 build-prof/SNES.elf
or save the serial output to a file yourself (any terminal program) and run:
    python3 tools/prof_report.py --log capture.txt build-prof/SNES.elf

The ELF must be the exact one that is running on the device.
Needs arm-none-eabi-nm / arm-none-eabi-addr2line in PATH (or --prefix).
pyserial is only needed for --port.
"""
import argparse
import bisect
import collections
import os
import re
import subprocess
import sys

REGION_NAMES = {0: "FLASH", 1: "RAM", 2: "SCRATCH"}
DATA_IN_TEXT = ("S9xOpcodes", "__malloc_av_", "_impure_data", "keymap")


def read_dump_from_port(port, baud):
    import serial  # pyserial
    print(f"Waiting for dump on {port} (press SELECT+L+R on the device) ...", file=sys.stderr)
    lines = []
    with serial.Serial(port, baud, timeout=1) as s:
        started = False
        while True:
            raw = s.readline()
            if not raw:
                continue
            line = raw.decode(errors="replace").rstrip()
            if line.startswith("#PROF BEGIN"):
                started, lines = True, []
            if started:
                lines.append(line)
                if line.startswith("#PROF END"):
                    return lines


def read_dump_from_file(path, which):
    """Return the lines of dump number `which` (-1 = last) in the log file."""
    dumps, cur = [], None
    with open(path, errors="replace") as f:
        for line in f:
            line = line.rstrip()
            if line.startswith("#PROF BEGIN"):
                cur = []
            if cur is not None:
                cur.append(line)
                if line.startswith("#PROF END"):
                    dumps.append(cur)
                    cur = None
    if not dumps and cur:
        print("WARNING: dump is truncated (no '#PROF END'), the report covers only the lines received",
              file=sys.stderr)
        dumps.append(cur)
    if not dumps:
        sys.exit("no '#PROF BEGIN' block found in " + path)
    print(f"{len(dumps)} dump(s) in log, using #{which % len(dumps)}", file=sys.stderr)
    return dumps[which]


def parse_dump(lines):
    d = {"regions": {}, "cores": {}, "hits": collections.defaultdict(collections.Counter)}
    for line in lines:
        p = line.split()
        if not p:
            continue
        if p[0] == "P" and len(p) == 4:
            d["hits"][int(p[1])][int(p[2], 16)] += int(p[3])
        elif p[0] == "#PROF" and len(p) > 1:
            if p[1] == "sample_hz":
                d["sample_hz"], d["bucket"] = int(p[2]), 1 << int(p[4])
                d["sys_hz"], d["elapsed_us"] = int(p[6]), int(p[8])
            elif p[1] == "frames":
                d["frames"], d["rendered"] = int(p[2]), int(p[4])
            elif p[1] == "xip":
                d["xip_hit"], d["xip_acc"] = int(p[3]), int(p[5])
            elif p[1] == "render_split":
                d["split"] = dict(zip(p[2::2], (int(x) for x in p[3::2])))
            elif p[1] == "region":
                d["regions"][int(p[2])] = (int(p[4], 16), int(p[6]))
            elif p[1] == "core":
                d["cores"][int(p[2])] = dict(samples=int(p[4]), idle=int(p[6]), other=int(p[8]),
                                             last_other=int(p[10], 16))
    return d


class Symbols:
    def __init__(self, elf, prefix):
        out = subprocess.run([prefix + "nm", "-S", "-C", "--defined-only", elf],
                             capture_output=True, text=True, check=True).stdout
        syms = {}
        for line in out.splitlines():
            m = re.match(r"([0-9a-f]+) ([0-9a-f]+) (\w) (.+)", line)
            if not m or m.group(3) not in "tTwW":
                continue
            addr, size, name = int(m.group(1), 16) & ~1, int(m.group(2), 16), m.group(4)
            if size and (addr not in syms or len(name) < len(syms[addr][1])):
                syms[addr] = (size, name)
        self.addrs = sorted(syms)
        self.syms = syms
        self.elf, self.prefix = elf, prefix

    def lookup(self, addr):
        i = bisect.bisect_right(self.addrs, addr) - 1
        if i >= 0:
            a = self.addrs[i]
            size, name = self.syms[a]
            if a <= addr < a + size:
                return a, size, name
        return None, 0, f"?{addr:08x}"

    def lines(self, addrs):
        if not addrs:
            return {}
        out = subprocess.run([self.prefix + "addr2line", "-e", self.elf, "-i", "-a"] + [hex(a) for a in addrs],
                             capture_output=True, text=True).stdout
        res, cur = {}, None
        for line in out.splitlines():
            if line.startswith("0x"):
                cur = int(line, 16)
                res[cur] = []
            elif cur is not None:
                res[cur].append(os.path.relpath(line) if line.startswith("/") else line)
        return res


def region_of(d, addr):
    for r, (base, size) in d["regions"].items():
        if base <= addr < base + size:
            return REGION_NAMES.get(r, str(r))
    return "?"


def pct(a, b):
    return 100.0 * a / b if b else 0.0


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("elf")
    src = ap.add_mutually_exclusive_group(required=True)
    src.add_argument("--log", help="serial log containing one or more dumps")
    src.add_argument("--port", help="serial port to read a dump from")
    ap.add_argument("--baud", type=int, default=115200)
    ap.add_argument("--dump", type=int, default=-1, help="which dump in --log to use (default: last)")
    ap.add_argument("--top", type=int, default=40, help="functions to list per core")
    ap.add_argument("--hot-lines", type=int, default=25, help="hottest source lines to list for core 0")
    ap.add_argument("--save", help="also save the raw dump to this file (with --port)")
    ap.add_argument("--prefix", default="arm-none-eabi-")
    a = ap.parse_args()

    lines = read_dump_from_port(a.port, a.baud) if a.port else read_dump_from_file(a.log, a.dump)
    if a.save:
        with open(a.save, "w") as f:
            f.write("\n".join(lines) + "\n")
    d = parse_dump(lines)
    sym = Symbols(a.elf, a.prefix)

    secs = d["elapsed_us"] / 1e6
    print(f"Profile: {secs:.1f} s, {d['sample_hz']} Hz sampling, sys clock {d['sys_hz'] / 1e6:.0f} MHz")
    if secs:
        print(f"Frames:  {d['frames']} emulated ({d['frames'] / secs:.1f}/s), "
              f"{d['rendered']} rendered ({d['rendered'] / secs:.1f}/s)")
    if d.get("xip_acc"):
        miss = d["xip_acc"] - d["xip_hit"]
        print(f"XIP cache (flash code + PSRAM data): {d['xip_acc'] / secs / 1e6:.1f} M accesses/s, "
              f"hit rate {pct(d['xip_hit'], d['xip_acc']):.2f}%, {miss / secs / 1e6:.2f} M misses/s")

    if d.get("split"):
        sp = d["split"]
        total = sp["batches"] + sp["single"]
        print(f"Render split: {sp['batches']} of {total} batches on both cores, core 1 share "
              f"{100 * sp['share'] / 256:.0f}%, {sp['taken_back']} taken back by core 0, "
              f"min batch {sp['min_us']} us")
    func_total = {}
    for core in sorted(d["cores"]):
        c = d["cores"][core]
        hits = d["hits"][core]
        busy = c["samples"] - c["idle"]
        print()
        print(f"=== core {core}: {c['samples']} samples, busy {pct(busy, c['samples']):.1f}%, "
              f"idle/waiting {pct(c['idle'], c['samples']):.1f}%, outside known code {c['other']}"
              + (f" (e.g. pc={c['last_other']:08x})" if c["other"] else ""))
        if not busy:
            continue

        funcs = collections.Counter()
        info = {}
        per_region = collections.Counter()
        for addr, n in hits.items():
            fa, size, name = sym.lookup(addr)
            funcs[name] += n
            info[name] = (fa, size, region_of(d, addr))
            per_region[region_of(d, addr)] += n
        func_total[core] = (funcs, info)

        print("    where the busy time executes: " +
              ", ".join(f"{r} {pct(n, busy):.1f}%" for r, n in per_region.most_common()))
        print(f"    {'self%':>6} {'cum%':>6} {'samples':>8}  {'mem':7} {'size':>6}  function")
        cum = 0
        for name, n in funcs.most_common(a.top):
            cum += n
            fa, size, reg = info[name]
            print(f"    {pct(n, busy):6.2f} {pct(cum, busy):6.1f} {n:8d}  {reg:7} {size:6d}  {name}")

        if core == 0 and a.hot_lines:
            top = hits.most_common(a.hot_lines)
            src = sym.lines([addr for addr, _ in top])
            print(f"\n    hottest {d['bucket']}-byte code blocks on core 0:")
            for addr, n in top:
                where = " <- ".join(src.get(addr, ["?"]))
                print(f"    {pct(n, busy):6.2f}%  {addr:08x}  {sym.lookup(addr)[2]:28.28}  {where}")

    # RAM placement hints (core 0 is the emulation core)
    if 0 in func_total:
        funcs, info = func_total[0]
        busy = d["cores"][0]["samples"] - d["cores"][0]["idle"]
        print("\n=== hottest functions still in FLASH (candidates for __not_in_flash_func):")
        n_shown = 0
        for name, n in funcs.most_common():
            if info[name][2] == "FLASH" and pct(n, busy) >= 0.3:
                print(f"    {pct(n, busy):6.2f}%  {info[name][1]:6d} bytes  {name}")
                n_shown += 1
                if n_shown >= 25:
                    break

        ram_base, ram_size = d["regions"][1]
        cold = []
        for addr in sym.addrs:
            size, name = sym.syms[addr]
            if name.startswith(DATA_IN_TEXT):
                continue  # data tables that the linker types as code
            if ram_base <= addr < ram_base + ram_size and all(name not in ft[0] for ft in func_total.values()):
                cold.append((size, name))
        cold.sort(reverse=True)
        print(f"\n=== functions in RAM never sampled on any core ({sum(s for s, _ in cold)} bytes; "
              f"candidates to move back to flash - only meaningful after a long, representative run):")
        for size, name in cold[:30]:
            print(f"    {size:6d} bytes  {name}")


if __name__ == "__main__":
    main()
