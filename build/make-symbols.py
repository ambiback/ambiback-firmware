#!/usr/bin/env python3
"""Build a compact symbol map from a firmware ELF for crash backtrace decoding.

Output (JSON):
  {"version": "...", "buildId": "...", "device": "...",
   "symbols": [[start, size, "function", "file:line"], ...]}   sorted by start

Only code symbols (nm types T/t/W/w) in the ESP32 instruction address space are kept.

With --lines-out it also writes a line table (address -> file:line) from the DWARF line info.
A sample of it is compared with addr2line; any difference fails the build.
Format: docs/crash-symbols.md

Usage:
  make-symbols.py --elf fw.elf --nm xtensa-esp32-elf-nm --addr2line xtensa-esp32-elf-addr2line \
                  --out symbols.json --version 0.5.231 --build-id ci_x --device naked \
                  [--lines-out lines.json]
"""
import argparse
import bisect
import json
import os
import random
import subprocess
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import dwarf_lines  # noqa: E402

CODE_TYPES = set("TtWw")
CODE_MIN = 0x40000000
CODE_MAX = 0x50000000
CHUNK = 400
LINES_SCHEMA = 1
LINES_CHECK = 5000


def short_path(path):
    """Keep the useful tail of a source path (sketch file or library/file)."""
    path = path.replace("\\", "/")
    for marker in ("/libraries/", "/sketch/", "/cores/esp32/", "/AmbiBack.Controller/"):
        idx = path.rfind(marker)
        if idx >= 0:
            return path[idx + len(marker):]
    parts = [p for p in path.split("/") if p]
    return "/".join(parts[-2:]) if parts else path


def read_symbols(nm, elf):
    out = subprocess.run([nm, "-n", "-S", "-C", "--defined-only", elf],
                         check=True, capture_output=True, text=True, errors="replace").stdout
    symbols = {}
    for line in out.splitlines():
        # address size type name   (size missing for some symbols)
        parts = line.split(None, 3)
        if len(parts) < 4:
            continue
        addr_s, size_s, typ, name = parts
        if typ not in CODE_TYPES:
            continue
        try:
            addr = int(addr_s, 16)
            size = int(size_s, 16)
        except ValueError:
            continue
        if not (CODE_MIN <= addr < CODE_MAX) or size == 0:
            continue
        # Keep the first (or largest) symbol per address
        if addr not in symbols or size > symbols[addr][0]:
            symbols[addr] = (size, name)
    return symbols


def resolve_lines(addr2line, elf, addresses):
    result = {}
    for i in range(0, len(addresses), CHUNK):
        chunk = addresses[i:i + CHUNK]
        out = subprocess.run([addr2line, "-e", elf] + ["0x%08x" % a for a in chunk],
                             check=True, capture_output=True, text=True, errors="replace").stdout
        lines = out.splitlines()
        for addr, loc in zip(chunk, lines):
            loc = loc.split(" (discriminator")[0].strip()
            if loc.startswith("??"):
                result[addr] = ""
            else:
                file_part, _, line_part = loc.rpartition(":")
                result[addr] = (short_path(file_part) + ":" + line_part) if file_part else loc
    return result


def build_line_table(elf):
    """Returns (rows, files, code ranges); files are shortened and deduplicated, equal neighbours merged."""
    raw, paths, code = dwarf_lines.read_lines(elf)
    raw = [r for r in raw if CODE_MIN <= r[0] < CODE_MAX]
    files, index, remap = [""], {"": 0}, {}
    rows = []
    for addr, path_idx, line in raw:
        if path_idx not in remap:
            name = short_path(paths[path_idx])
            if name not in index:
                index[name] = len(files)
                files.append(name)
            remap[path_idx] = index[name]
        file = remap[path_idx]
        if line == 0:
            file = 0                                     # the compiler gives no line for this code
        if not rows and file == 0:
            continue
        if not rows or rows[-1][1:] != (file, line):
            rows.append((addr, file, line))
    return rows, files, code


def check_lines(addr2line, elf, doc, code, count):
    """Decode the emitted table and compare it with addr2line."""
    starts, locations = [], []
    addr = file = line = 0
    for d_addr, d_file, d_line in zip(doc["addr"], doc["file"], doc["line"]):
        addr, file, line = addr + d_addr, file + d_file, line + d_line
        starts.append(addr)
        locations.append("%s:%d" % (doc["files"][file], line) if file else "")
    addresses = [a for start, end in code for a in range(start, end)]
    if count < len(addresses):
        addresses = sorted(random.Random(1).sample(addresses, count))

    def query(batch):
        out = subprocess.run([addr2line, "-e", elf], input="\n".join("0x%08x" % a for a in batch) + "\n",
                             check=True, capture_output=True, text=True, errors="replace").stdout.splitlines()
        if len(out) != len(batch):
            sys.exit("make-symbols: addr2line returned %d results for %d addresses" % (len(out), len(batch)))
        result = []
        for loc in out:
            file_part, _, line_part = loc.split(" (discriminator")[0].strip().rpartition(":")
            # "file:?" is a name from the symbol table, without line info
            result.append("" if line_part in ("?", "0") else short_path(file_part) + ":" + line_part)
        return result

    with_line, excused, bad = 0, 0, []
    for addr, expected in zip(addresses, query(addresses)):
        i = bisect.bisect_right(starts, addr) - 1
        actual = locations[i] if i >= 0 else ""
        with_line += bool(expected)
        if actual != expected:
            # addr2line (binutils 2.43) answers "??" for some addresses at the end of a 256 byte block,
            # depending on what was asked before. Only an answer from a new process counts.
            if len(bad) < 20 and query([addr])[0] == actual:
                excused += 1
                continue
            bad.append("0x%08x: table '%s', addr2line '%s'" % (addr, actual, expected))
    print("make-symbols: %d of %d addresses equal to addr2line, %d with a line, %d only on a second query"
          % (len(addresses) - len(bad) - excused, len(addresses), with_line, excused))
    if bad:
        sys.exit("make-symbols: line table differs from addr2line:\n" + "\n".join(bad[:20]))


def write_lines(args):
    rows, files, code = build_line_table(args.elf)
    if not rows:
        sys.exit("make-symbols: no line info in " + args.elf)
    doc = {"schema": LINES_SCHEMA, "version": args.version, "buildId": args.build_id, "device": args.device,
           "files": files, "addr": [], "file": [], "line": []}
    previous = (0, 0, 0)
    for row in rows:
        for key, value, before in zip(("addr", "file", "line"), row, previous):
            doc[key].append(value - before)
        previous = row
    with open(args.lines_out, "w", encoding="utf-8") as f:
        json.dump(doc, f, separators=(",", ":"))
    covered = sum(after[0] - row[0] for row, after in zip(rows, rows[1:]) if row[1])
    total = sum(end - start for start, end in code)
    print("make-symbols: %d lines, %d files, %d%% of the code, %d KB -> %s"
          % (len(rows), len(files) - 1, 100 * covered // total, os.path.getsize(args.lines_out) // 1024,
             args.lines_out))
    check_lines(args.addr2line, args.elf, doc, code, args.lines_check)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--elf", required=True)
    ap.add_argument("--nm", required=True)
    ap.add_argument("--addr2line", required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--version", required=True)
    ap.add_argument("--build-id", required=True)
    ap.add_argument("--device", required=True)
    ap.add_argument("--lines-out", help="also write the line table to this file")
    ap.add_argument("--lines-check", type=int, default=LINES_CHECK, help="addresses to compare with addr2line")
    args = ap.parse_args()

    symbols = read_symbols(args.nm, args.elf)
    addresses = sorted(symbols)
    lines = resolve_lines(args.addr2line, args.elf, addresses)
    table = [[a, symbols[a][0], symbols[a][1], lines.get(a, "")] for a in addresses]

    doc = {"version": args.version, "buildId": args.build_id, "device": args.device, "symbols": table}
    with open(args.out, "w", encoding="utf-8") as f:
        json.dump(doc, f, separators=(",", ":"))
    print("make-symbols: %d symbols, %d KB -> %s" % (len(table), os.path.getsize(args.out) // 1024, args.out))
    if args.lines_out:
        write_lines(args)
    return 0


if __name__ == "__main__":
    sys.exit(main())
