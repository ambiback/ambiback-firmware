# Crash symbol files

The release build (`.github/workflows/release-builds.yml`) writes two files per device that let a tool decode the addresses of a crash backtrace without the ELF. Both come from `build/make-symbols.py` and carry the `version`, `buildId` and `device` of the firmware. Use them only if `buildId` equals `build=` in the [boot banner](serial-protocol.md#boot-banner).

| File | Manifest key | Content |
|---|---|---|
| `symbols.json` | `symbols` | Functions: start, size, name, and file:line of the function start |
| `lines.json` | `lines` (optional) | Line table: address to file:line |

The manifest stays at schema 1. Releases up to 0.5.231 have no `lines` key, and neither does a device entry without the file. Fall back to the location in `symbols.json` then.

## `symbols.json`

```json
{"version": "0.5.231", "buildId": "ci...", "device": "ttgo",
 "symbols": [[1074266112, 64, "function", "dir/file.cpp:12"]]}
```

Sorted by start address.

## `lines.json`

```json
{"schema": 1, "version": "0.5.231", "buildId": "ci...", "device": "ttgo",
 "files": ["", "xtensa/xtensa_vectors.S", "AmbiBack.Controller/ledhelper.cpp"],
 "addr": [1074266112, 3, 5],
 "file": [1, 1, -2],
 "line": [105, 737, -842]}
```

- `files`: shortened source paths without duplicates, same form as in `symbols.json`. Entry 0 is always `""`.
- `addr`, `file`, `line`: three arrays of equal length, one row per index. Every value is the **difference to the previous row**; the first row is the difference to 0.
- Rows are sorted by address, one row per address, and neighbours always differ in file or line. A row is valid until the address of the next row.
- `file` 0 (then `line` is 0 too) means there is no line info from here on. The last row is always such an end marker.
- Only code addresses of the firmware are listed (IRAM and flash). ROM functions are not in the ELF.

The example decodes to: 0x40080000..0x40080002 is `xtensa_vectors.S:105`, 0x40080003..0x40080007 is `ledhelper.cpp:842`, nothing from 0x40080008 on.

```js
export function loadLines(doc) {
  if (doc.schema !== 1) return null
  const n = doc.addr.length
  const addr = new Uint32Array(n), file = new Uint32Array(n), line = new Uint32Array(n)
  for (let i = 0, a = 0, f = 0, l = 0; i < n; i++) {
    addr[i] = a += doc.addr[i]
    file[i] = f += doc.file[i]
    line[i] = l += doc.line[i]
  }
  return { files: doc.files, addr, file, line }
}

export function lookupLine(t, pc) {
  let lo = 0, hi = t.addr.length // first row with an address > pc
  while (lo < hi) {
    const mid = (lo + hi) >>> 1
    if (t.addr[mid] <= pc) lo = mid + 1
    else hi = mid
  }
  const i = lo - 1
  return i < 0 || t.file[i] === 0 ? null : `${t.files[t.file[i]]}:${t.line[i]}`
}
```

### Reading the result

- **`Backtrace:` addresses** are looked up as printed: ESP-IDF has already moved them back into the call instruction.
- **`PC`** is looked up as printed.
- **`A0`** is a return address. Set the top two bits to `01` (`((a0 & 0x3fffffff) | 0x40000000) >>> 0`) and subtract 3 before the lookup.
- **Inlined code**: the line belongs to the innermost inlined function, so it can be in another file than the function in `symbols.json` (like `addr2line` without `-i`). Show both: "function, at file:line".
- **No line**: the precompiled Wi-Fi, PHY and coexistence libraries from Espressif have no line info. Only the function name is available there. Newlib, libstdc++, mbedTLS, lwIP, FreeRTOS, the Arduino core and all Arduino libraries do have it.

### Check

`make-symbols.py` decodes the written table again and compares 5000 random code addresses with `xtensa-esp32-elf-addr2line`, including addresses without line info. Any difference fails the build. `--lines-check 99999999` compares every byte address.
