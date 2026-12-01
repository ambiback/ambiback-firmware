"""Read the DWARF line info (versions 2 to 5) of a 32-bit little-endian ELF. Standard library only.

read_lines(path) returns (rows, files, code_ranges):
  rows         [(address, file index, line), ...] sorted by address, one per address. A row is valid
               until the next one; file index 0 means "no line info from here on".
  files        full source paths, files[0] == ""
  code_ranges  [(start, end), ...] of the executable sections
Sequences outside the executable sections (code removed by --gc-sections) are dropped.
"""
import bisect
import struct

SHF_EXECINSTR = 4
SHT_PROGBITS = 1

DW_AT_NAME, DW_AT_STMT_LIST, DW_AT_COMP_DIR = 0x03, 0x10, 0x1B
DW_LNCT_PATH, DW_LNCT_DIRECTORY_INDEX = 1, 2


class Reader:
    def __init__(self, data, pos=0):
        self.data = data
        self.pos = pos

    def u(self, size):
        value = int.from_bytes(self.data[self.pos:self.pos + size], "little")
        self.pos += size
        return value

    def uleb(self):
        result = shift = 0
        while True:
            byte = self.data[self.pos]
            self.pos += 1
            result |= (byte & 0x7F) << shift
            shift += 7
            if byte < 0x80:
                return result

    def sleb(self):
        result = shift = 0
        while True:
            byte = self.data[self.pos]
            self.pos += 1
            result |= (byte & 0x7F) << shift
            shift += 7
            if byte < 0x80:
                return result - (1 << shift) if byte & 0x40 else result

    def cstr(self):
        end = self.data.index(b"\0", self.pos)
        text = self.data[self.pos:end].decode("utf-8", "replace")
        self.pos = end + 1
        return text


def read_sections(path):
    with open(path, "rb") as f:
        data = f.read()
    if data[:6] != b"\x7fELF\x01\x01":
        raise ValueError("not a 32-bit little-endian ELF: " + path)
    shoff, = struct.unpack_from("<I", data, 32)
    shentsize, shnum, shstrndx = struct.unpack_from("<HHH", data, 46)
    heads = [struct.unpack_from("<10I", data, shoff + i * shentsize) for i in range(shnum)]
    names = Reader(data)
    sections, code = {}, []
    for name_off, typ, flags, addr, off, size, *_ in heads:
        names.pos = heads[shstrndx][4] + name_off
        name = names.cstr()
        if typ == SHT_PROGBITS and name.startswith(".debug_"):
            if flags & 0x800:
                raise ValueError("compressed debug section: " + name)
            sections[name] = data[off:off + size]
        elif typ == SHT_PROGBITS and flags & SHF_EXECINSTR and size:
            code.append((addr, addr + size))
    return sections, sorted(code)


def string_at(sections, name, offset):
    return Reader(sections.get(name, b"\0"), offset).cstr()


def read_form(r, form, ctx):
    """Read one attribute value. ctx: sections, version, offset size, address size, implicit const."""
    sections, version, offsize, addrsize, const = ctx
    if form == 0x08:                                     # string
        return r.cstr()
    if form == 0x0E:                                     # strp
        return string_at(sections, ".debug_str", r.u(offsize))
    if form == 0x1F:                                     # line_strp
        return string_at(sections, ".debug_line_str", r.u(offsize))
    fixed = {0x01: addrsize, 0x05: 2, 0x06: 4, 0x07: 8, 0x0B: 1, 0x0C: 1, 0x10: addrsize if version < 3 else offsize,
             0x11: 1, 0x12: 2, 0x13: 4, 0x14: 8, 0x17: offsize, 0x1C: 4, 0x1D: offsize, 0x1E: 16, 0x20: 8,
             0x24: 8, 0x25: 1, 0x26: 2, 0x27: 3, 0x28: 4, 0x29: 1, 0x2A: 2, 0x2B: 3, 0x2C: 4}
    if form in fixed:
        return r.u(fixed[form])
    if form == 0x0D:                                     # sdata
        return r.sleb()
    if form in (0x0F, 0x15, 0x1A, 0x1B, 0x22, 0x23):     # udata, ref_udata, strx, addrx, loclistx, rnglistx
        return r.uleb()
    if form == 0x19:                                     # flag_present
        return 1
    if form == 0x21:                                     # implicit_const
        return const
    if form in (0x09, 0x18):                             # block, exprloc
        size = r.uleb()
    elif form in (0x0A, 0x03, 0x04):                     # block1, block2, block4
        size = r.u({0x0A: 1, 0x03: 2, 0x04: 4}[form])
    elif form == 0x16:                                   # indirect
        return read_form(r, r.uleb(), ctx)
    else:
        raise ValueError("unknown DWARF form 0x%x" % form)
    r.pos += size
    return None


def read_comp_dirs(sections):
    """Compilation directory per .debug_line offset (DWARF < 5 does not repeat it in .debug_line)."""
    info, abbrev = sections.get(".debug_info", b""), sections.get(".debug_abbrev", b"")
    result = {}
    pos = 0
    while pos < len(info):
        r = Reader(info, pos)
        length, offsize = r.u(4), 4
        if length == 0xFFFFFFFF:
            length, offsize = r.u(8), 8
        pos = r.pos + length
        version = r.u(2)
        if version >= 5:
            unit_type, addrsize, abbrev_off = r.u(1), r.u(1), r.u(offsize)
            if unit_type not in (1, 3):                  # compile, partial
                continue
        else:
            abbrev_off, addrsize = r.u(offsize), r.u(1)
        code = r.uleb()
        a = Reader(abbrev, abbrev_off)
        while True:
            entry = a.uleb()
            if entry == 0:
                break
            a.uleb()
            a.u(1)
            attrs = []
            while True:
                at, form = a.uleb(), a.uleb()
                const = a.sleb() if form == 0x21 else None
                if not at and not form:
                    break
                attrs.append((at, form, const))
            if entry == code:
                values = {at: read_form(r, form, (sections, version, offsize, addrsize, const))
                          for at, form, const in attrs}
                if DW_AT_STMT_LIST in values:
                    result[values[DW_AT_STMT_LIST]] = values.get(DW_AT_COMP_DIR) or ""
                break
    return result


def join(base, path):
    path = path.replace("\\", "/")
    if path.startswith("/") or path[1:2] == ":" or not base:
        return path
    return base.replace("\\", "/").rstrip("/") + "/" + path


def read_entry_table(r, ctx):
    formats = [(r.uleb(), r.uleb()) for _ in range(r.u(1))]
    return [{kind: read_form(r, form, ctx) for kind, form in formats} for _ in range(r.uleb())]


def read_unit(sections, pos, comp_dirs, in_code):
    """Returns (next unit position, file list, sequences). A sequence is [(address, file, line), ...], end address."""
    data = sections[".debug_line"]
    r = Reader(data, pos)
    length, offsize = r.u(4), 4
    if length == 0xFFFFFFFF:
        length, offsize = r.u(8), 8
    end = r.pos + length
    version = r.u(2)
    if not 2 <= version <= 5:
        raise ValueError("unsupported .debug_line version %d" % version)
    addrsize = 4
    if version >= 5:
        addrsize = r.u(1)
        r.u(1)
    header_length = r.u(offsize)
    program = r.pos + header_length
    min_inst = r.u(1)
    if version >= 4:
        r.u(1)                                           # max ops per instruction, 1 on Xtensa
    r.u(1)                                               # default_is_stmt
    line_base = r.u(1)
    line_base -= 256 if line_base > 127 else 0
    line_range, opcode_base = r.u(1), r.u(1)
    arg_counts = [0] + [r.u(1) for _ in range(opcode_base - 1)]
    comp_dir = comp_dirs.get(pos, "")
    if version >= 5:
        ctx = (sections, version, offsize, addrsize, None)
        dirs = [join(comp_dir, e.get(DW_LNCT_PATH) or "") for e in read_entry_table(r, ctx)]
        dirs = [join(dirs[0], d) for d in dirs]
        files = []
        for e in read_entry_table(r, ctx):
            d = e.get(DW_LNCT_DIRECTORY_INDEX, 0)
            files.append(join(dirs[d] if d < len(dirs) else "", e.get(DW_LNCT_PATH) or ""))
    else:
        dirs = [comp_dir]
        while data[r.pos]:
            dirs.append(join(comp_dir, r.cstr()))
        r.pos += 1
        files = [""]
        while data[r.pos]:
            name, d = r.cstr(), r.uleb()
            r.uleb()
            r.uleb()
            files.append(join(dirs[d] if d < len(dirs) else "", name))
        r.pos += 1

    r.pos = program
    sequences = []
    rows, addr, file, line = [], 0, 1, 1
    const_add = (255 - opcode_base) // line_range * min_inst
    while r.pos < end:
        op = data[r.pos]
        r.pos += 1
        if op >= opcode_base:
            adj = op - opcode_base
            addr += adj // line_range * min_inst
            line += line_base + adj % line_range
            rows.append((addr, file, line))
        elif op == 0:
            size = r.uleb()
            stop = r.pos + size
            sub = r.u(1)
            if sub == 1:                                 # end_sequence
                if rows and addr > rows[0][0] and in_code(rows[0][0]):
                    sequences.append((rows, addr))
                rows, addr, file, line = [], 0, 1, 1
            elif sub == 2:                               # set_address
                addr = r.u(size - 1)
            r.pos = stop
        elif op == 1:                                    # copy
            rows.append((addr, file, line))
        elif op == 2:                                    # advance_pc
            addr += r.uleb() * min_inst
        elif op == 3:                                    # advance_line
            line += r.sleb()
        elif op == 4:                                    # set_file
            file = r.uleb()
        elif op == 8:                                    # const_add_pc
            addr += const_add
        elif op == 9:                                    # fixed_advance_pc
            addr += r.u(2)
        else:                                            # set_column, set_isa, ... : no effect here
            for _ in range(arg_counts[op]):
                r.uleb()
    return end, files, sequences


def read_lines(path):
    sections, code = read_sections(path)
    starts = [c[0] for c in code]

    def in_code(addr):
        i = bisect.bisect_right(starts, addr) - 1
        return i >= 0 and addr < code[i][1]

    comp_dirs = read_comp_dirs(sections)
    files, index = [""], {"": 0}
    sequences = []
    pos, size = 0, len(sections.get(".debug_line", b""))
    while pos < size:
        pos, unit_files, unit_sequences = read_unit(sections, pos, comp_dirs, in_code)
        for rows, end in unit_sequences:
            last = {}
            for addr, file, line in rows:                # last row of an address wins, as in addr2line
                name = unit_files[file] if file < len(unit_files) else ""
                if name not in index:
                    index[name] = len(files)
                    files.append(name)
                last[addr] = (index[name], line)
            sequences.append((rows[0][0], end, sorted(last.items())))

    sequences.sort(key=lambda s: (s[0], s[1]))
    result = []
    covered = 0
    for start, end, rows in sequences:
        if end <= covered:
            continue
        if result and covered < start:
            result.append((covered, 0, 0))
        low = max(start, covered)
        before = [r for r in rows if r[0] <= low]
        rows = before[-1:] + rows[len(before):]
        for addr, (file, line) in rows:
            if addr < end:
                result.append((max(addr, low), file, line))
        covered = end
    if result:
        result.append((covered, 0, 0))
    return result, files, code
