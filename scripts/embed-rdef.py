#!/usr/bin/env python3
# Copyright 2026, RenkuOS Contributors.
# SPDX-License-Identifier: MIT
"""Pure-Python Haiku .rdef compiler and ELF64 resource embedder/verifier.

Produces byte-for-byte compatible Haiku ELF64 resources (`BEOS:APP_SIG`,
`BEOS:APP_FLAGS`, `BEOS:APP_VERSION`, `BEOS:ICON`) matching Haiku's `rc` +
`xres` (`src/kits/storage/ResourceFile.cpp`) so CI containers without host
`rc`/`xres` binaries still embed valid signatures and HVIF vector icons.
"""

from __future__ import annotations

import ctypes
import os
import re
import stat
import struct
import sys
import tempfile
from pathlib import Path

RESOURCES_HEADER_MAGIC = 0x444F1000
RESOURCES_HEADER_SIZE = 68
INDEX_SECTION_OFFSET = 0x44
INDEX_SECTION_ALIGNMENT = 0x600
INDEX_SECTION_HEADER_SIZE = 132
INDEX_ENTRY_SIZE = 12
UNKNOWN_SECTION_SIZE = 0x168
UNUSED_PATTERN = (0xFFFFFFFF, 0x000003E9, 0x00000000)

ELF64_HEADER_SIZE = 64
ELF64_PHDR_MIN_SIZE = 56
ELF64_SHDR_MIN_SIZE = 64

MAX_ELF_BYTES = 256 * 1024 * 1024
MAX_RDEF_BYTES = 4 * 1024 * 1024
MAX_MIME_SIG_BYTES = 240  # Haiku B_MIME_TYPE_LENGTH

APP_FLAGS_MAP = {
    "B_SINGLE_LAUNCH": 0x0,
    "B_MULTIPLE_LAUNCH": 0x1,
    "B_EXCLUSIVE_LAUNCH": 0x2,
    "B_BACKGROUND_APP": 0x4,
    "B_ARGV_ONLY": 0x8,
}

APP_VARIETY_MAP = {
    "B_APPV_DEVELOPMENT": 0,
    "B_APPV_ALPHA": 1,
    "B_APPV_BETA": 2,
    "B_APPV_GAMMA": 3,
    "B_APPV_GOLDEN_MASTER": 4,
    "B_APPV_FINAL": 5,
    "B_DEVELOPMENT_VERSION": 0,
    "B_ALPHA_VERSION": 1,
    "B_BETA_VERSION": 2,
    "B_GAMMA_VERSION": 3,
    "B_GOLDEN_MASTER_VERSION": 4,
    "B_FINAL_VERSION": 5,
}

_QUOTED_STR_RE = r'"((?:\\.|[^"\\])*)"'


def fourcc(code: str) -> int:
    raw = code.encode("ascii")
    if len(raw) != 4:
        raise ValueError(f"invalid FourCC: {code!r}")
    return struct.unpack(">I", raw)[0]


def align_up(val: int, alignment: int) -> int:
    return ((val + alignment - 1) // alignment) * alignment


def fill_pattern(byte_offset: int, word_count: int) -> bytes:
    start = byte_offset // 4
    return b"".join(
        struct.pack("<I", UNUSED_PATTERN[(start + i) % 3])
        for i in range(word_count)
    )


def calculate_checksum(data: bytes) -> int:
    checksum = 0
    for i in range(0, len(data), 4):
        chunk = data[i : i + 4]
        word = 0
        for b in chunk:
            word = (word << 8) + b
        checksum = (checksum + word) & 0xFFFFFFFF
    return checksum


def _check_u32(val: int, label: str) -> int:
    if val < 0 or val > 0xFFFFFFFF:
        raise ValueError(f"{label} out of uint32 range: {val}")
    return val


def _unescape_rdef_string(raw: str) -> str:
    return re.sub(r"\\(.)", lambda m: {"n": "\n", "r": "\r", "t": "\t"}.get(m.group(1), m.group(1)), raw)


def _read_regular_file(path: Path, max_bytes: int) -> tuple[bytes, int]:
    """Atomically opens a non-symlink regular file with bounded read size."""
    flags = os.O_RDONLY | getattr(os, "O_NOFOLLOW", 0) | getattr(os, "O_CLOEXEC", 0)
    try:
        fd = os.open(path, flags)
    except OSError as exc:
        raise ValueError(f"refusing to read {path}: {exc}") from exc
    with os.fdopen(fd, "rb") as f:
        st = os.fstat(f.fileno())
        if not stat.S_ISREG(st.st_mode):
            raise ValueError(f"refusing to read non-regular file: {path}")
        if st.st_size > max_bytes:
            raise ValueError(f"file exceeds {max_bytes} byte limit: {path}")
        data = f.read(max_bytes + 1)
        if len(data) > max_bytes:
            raise ValueError(f"file exceeds {max_bytes} byte limit: {path}")
        return data, st.st_mode


def strip_comments(text: str) -> str:
    out: list[str] = []
    i = 0
    n = len(text)
    in_str = False
    while i < n:
        ch = text[i]
        if in_str:
            out.append(ch)
            if ch == "\\" and i + 1 < n:
                out.append(text[i + 1])
                i += 2
                continue
            if ch == '"':
                in_str = False
            i += 1
            continue
        if ch == '"':
            in_str = True
            out.append(ch)
            i += 1
        elif ch == "/" and i + 1 < n and text[i + 1] == "/":
            while i < n and text[i] != "\n":
                i += 1
        elif ch == "/" and i + 1 < n and text[i + 1] == "*":
            i += 2
            while i + 1 < n and not (text[i] == "*" and text[i + 1] == "/"):
                i += 1
            i += 2
        else:
            out.append(ch)
            i += 1
    return "".join(out)


def _bmessage_hash_name(name: bytes) -> int:
    h = 0
    for b in name:
        h = (((h << 7) & 0xFFFFFFFF) ^ (h >> 24)) ^ b
    h ^= (h << 12) & 0xFFFFFFFF
    return h


def _serialize_file_types_bmessage(mime_types: list[str]) -> bytes:
    """Serialize a Haiku HMF1 flattened BMessage containing `"types"` CSTR entries."""
    field_name = b"types\x00"
    payload = bytearray(field_name)
    values_size = 0
    for mt in mime_types:
        enc = mt.encode("utf-8") + b"\x00"
        payload.extend(struct.pack("<I", len(enc)))
        payload.extend(enc)
        values_size += 4 + len(enc)

    hash_table_size = 5
    slot = _bmessage_hash_name(b"types") % hash_table_size
    hash_slots = [-1] * hash_table_size
    hash_slots[slot] = 0

    header = struct.pack(
        "<4sII6iIII",
        b"HMF1",
        0,  # what
        1,  # MESSAGE_FLAG_VALID
        -1, -1, -1, -1, -1, -1,
        len(payload),
        1,  # field_count
        hash_table_size,
    )
    hash_table = struct.pack(f"<{hash_table_size}i", *hash_slots)
    field_hdr = struct.pack(
        "<HH4sIIIi",
        1,  # FIELD_FLAG_VALID
        len(field_name),
        b"RTSC",  # 'CSTR' little-endian
        len(mime_types),
        values_size,
        0,  # offset in data buffer
        -1,  # next_field
    )
    return header + hash_table + field_hdr + bytes(payload)


def _hvif_read_coord(buf: bytes, pos: int) -> int:
    if pos >= len(buf):
        raise ValueError("HVIF truncated inside coordinate")
    b = buf[pos]
    pos += 1
    if b & 0x80:
        if pos >= len(buf):
            raise ValueError("HVIF truncated inside 15-bit coordinate")
        pos += 1
    return pos


def validate_hvif(data: bytes) -> None:
    """Validate Haiku HVIF binary icon data against FlatIconImporter.cpp format."""
    if len(data) < 7 or data[:4] != b"ncif":
        raise ValueError(f"invalid HVIF magic: {data[:4]!r} (expected b'ncif')")
    pos = 4
    n = len(data)

    # 1. Styles section
    style_count = data[pos]
    pos += 1
    for si in range(style_count):
        if pos >= n:
            raise ValueError(f"HVIF truncated at style {si}")
        st = data[pos]
        pos += 1
        if st == 1:  # STYLE_TYPE_SOLID_COLOR (RGBA)
            pos += 4
        elif st == 3:  # STYLE_TYPE_SOLID_COLOR_NO_ALPHA (RGB)
            pos += 3
        elif st == 4:  # STYLE_TYPE_SOLID_GRAY (GA)
            pos += 2
        elif st == 5:  # STYLE_TYPE_SOLID_GRAY_NO_ALPHA (G)
            pos += 1
        elif st == 2:  # STYLE_TYPE_GRADIENT
            if pos + 3 > n:
                raise ValueError(f"HVIF truncated in gradient header {si}")
            _gtype, gflags, stops = data[pos], data[pos + 1], data[pos + 2]
            pos += 3
            if gflags & (1 << 1):  # GRADIENT_FLAG_TRANSFORM (6 * float24)
                pos += 18
            alpha = not (gflags & (1 << 2))
            gray = bool(gflags & (1 << 4))
            per_stop = 1 + (2 if (alpha and gray) else 4 if alpha else 1 if gray else 3)
            pos += stops * per_stop
        else:
            if pos + 2 > n:
                raise ValueError(f"HVIF truncated in unknown style tag {st}")
            tag_len = data[pos] | (data[pos + 1] << 8)
            pos += 2 + tag_len
        if pos > n:
            raise ValueError(f"HVIF style {si} overran buffer ({pos} > {n})")

    # 2. Paths section
    if pos >= n:
        raise ValueError("HVIF truncated before path count")
    path_count = data[pos]
    pos += 1
    for pi in range(path_count):
        if pos + 2 > n:
            raise ValueError(f"HVIF truncated at path {pi}")
        pflags, pcount = data[pos], data[pos + 1]
        pos += 2
        if pflags & (1 << 3):  # PATH_FLAG_NO_CURVES (2 coords per point)
            for _ in range(pcount):
                pos = _hvif_read_coord(data, pos)
                pos = _hvif_read_coord(data, pos)
        elif pflags & (1 << 2):  # PATH_FLAG_USES_COMMANDS
            cmd_bytes = (pcount + 3) // 4
            if pos + cmd_bytes > n:
                raise ValueError(f"HVIF truncated in path {pi} command stream")
            cmds_raw = data[pos : pos + cmd_bytes]
            pos += cmd_bytes
            for k in range(pcount):
                cmd = (cmds_raw[k // 4] >> (2 * (k % 4))) & 0x3
                if cmd in (0, 1):
                    pos = _hvif_read_coord(data, pos)
                elif cmd == 2:
                    pos = _hvif_read_coord(data, pos)
                    pos = _hvif_read_coord(data, pos)
                else:
                    for _ in range(6):
                        pos = _hvif_read_coord(data, pos)
        else:  # Curves (6 coords per point: point, pointIn, pointOut)
            for _ in range(pcount):
                for _ in range(6):
                    pos = _hvif_read_coord(data, pos)
        if pos > n:
            raise ValueError(f"HVIF path {pi} overran buffer ({pos} > {n})")

    # 3. Shapes section
    if pos >= n:
        raise ValueError("HVIF truncated before shape count")
    shape_count = data[pos]
    pos += 1
    for shi in range(shape_count):
        if pos + 3 > n:
            raise ValueError(f"HVIF truncated at shape {shi}")
        stype, sidx, pcnt = data[pos], data[pos + 1], data[pos + 2]
        pos += 3
        if stype != 10:  # SHAPE_TYPE_PATH_SOURCE
            raise ValueError(f"HVIF unsupported shape type {stype} at shape {shi}")
        if sidx >= style_count:
            raise ValueError(f"HVIF shape {shi} references invalid style {sidx} >= {style_count}")
        if pos + pcnt > n:
            raise ValueError(f"HVIF truncated in shape {shi} path list")
        for k in range(pcnt):
            if data[pos + k] >= path_count:
                raise ValueError(f"HVIF shape {shi} references invalid path {data[pos + k]}")
        pos += pcnt
        if pos >= n:
            raise ValueError(f"HVIF truncated before shape {shi} flags")
        sflags = data[pos]
        pos += 1
        if sflags & (1 << 1):  # SHAPE_FLAG_TRANSFORM (6 * float24)
            pos += 18
        elif sflags & (1 << 5):  # SHAPE_FLAG_TRANSLATION (2 coords)
            pos = _hvif_read_coord(data, pos)
            pos = _hvif_read_coord(data, pos)
        if sflags & (1 << 3):  # SHAPE_FLAG_LOD_SCALE
            pos += 2
        if sflags & (1 << 4):  # SHAPE_FLAG_HAS_TRANSFORMERS
            if pos >= n:
                raise ValueError(f"HVIF truncated before transformer count at shape {shi}")
            tcnt = data[pos]
            pos += 1
            for _ in range(tcnt):
                if pos >= n:
                    raise ValueError(f"HVIF truncated in transformer at shape {shi}")
                tt = data[pos]
                pos += 1
                if tt == 20:  # TRANSFORMER_TYPE_AFFINE (6 * 32-bit float)
                    pos += 24
                elif tt == 21:  # TRANSFORMER_TYPE_CONTOUR
                    pos += 3
                elif tt == 22:  # TRANSFORMER_TYPE_PERSPECTIVE (9 * float24)
                    pos += 27
                elif tt == 23:  # TRANSFORMER_TYPE_STROKE
                    pos += 3
                else:
                    if pos + 2 > n:
                        raise ValueError(f"HVIF truncated in unknown transformer {tt}")
                    tlen = data[pos] | (data[pos + 1] << 8)
                    pos += 2 + tlen
        if pos > n:
            raise ValueError(f"HVIF shape {shi} overran buffer ({pos} > {n})")

    if pos != n:
        raise ValueError(f"HVIF has {n - pos} trailing bytes after shapes ({pos}/{n})")


def _load_haiku_attr_lib():
    """Load libroot_build.so (Linux cross-tools/CI) or libroot.so (Haiku) for fs_write_attr."""
    candidates = [
        "libroot_build.so",
        "/lib/x86_64-linux-gnu/libroot_build.so",
        "/usr/lib/libroot_build.so",
        "libroot.so",
    ]
    for cand in candidates:
        try:
            lib = ctypes.CDLL(cand)
            fn = lib.fs_write_attr
            fn.argtypes = [
                ctypes.c_int,
                ctypes.c_char_p,
                ctypes.c_uint32,
                ctypes.c_int64,
                ctypes.c_void_p,
                ctypes.c_size_t,
            ]
            fn.restype = ctypes.c_ssize_t
            return fn
        except (OSError, AttributeError):
            continue
    return None


def write_bfs_attributes(
    elf_path: Path,
    items: list[tuple[int, int, str, bytes]],
    *,
    require: bool = False,
) -> bool:
    """Write Haiku BFS extended attributes (BEOS:TYPE, BEOS:ICON, BEOS:APP_SIG, etc.)
    onto `elf_path` via libroot_build.so / libroot.so so Tracker and Deskbar display
    the app icon when packaged into an .hpkg archive."""
    fs_write_attr = _load_haiku_attr_lib()
    if fs_write_attr is None:
        if require:
            raise ValueError(
                "libroot_build.so (or libroot.so) not found; cannot write BFS attributes "
                "(set LD_LIBRARY_PATH to Haiku host libs directory)"
            )
        return False

    attrs: list[tuple[str, int, bytes]] = [
        ("BEOS:TYPE", fourcc("MIMS"), b"application/x-vnd.Be-elfexecutable\x00"),
    ]
    for rtype, _rid, rname, rdata in items:
        if rname:
            attrs.append((rname, rtype, rdata))

    flags = os.O_RDWR | getattr(os, "O_NOFOLLOW", 0) | getattr(os, "O_CLOEXEC", 0)
    try:
        fd = os.open(elf_path, flags)
    except OSError as exc:
        raise ValueError(f"cannot open {elf_path} to write BFS attributes: {exc}") from exc
    try:
        st = os.fstat(fd)
        if not stat.S_ISREG(st.st_mode):
            raise ValueError(f"refusing to write BFS attributes on non-regular file: {elf_path}")
        for name, type_code, data in attrs:
            wrote = fs_write_attr(fd, name.encode("utf-8"), type_code, 0, data, len(data))
            if wrote != len(data):
                raise ValueError(
                    f"fs_write_attr({name!r}) failed on {elf_path}: returned {wrote} != {len(data)}"
                )
    finally:
        os.close(fd)
    return True


def parse_rdef(text: str) -> list[tuple[int, int, str, bytes]]:
    """Parses supported Haiku .rdef resources into (type_code, id, name, data)."""
    clean = strip_comments(text)
    supported_kinds = {"app_signature", "app_flags", "app_version", "file_types", "vector_icon"}
    for m in re.finditer(r"\bresource\s+([A-Za-z_][A-Za-z0-9_]*)\b", clean):
        kind = m.group(1)
        if kind not in supported_kinds:
            raise ValueError(f"unsupported resource kind in .rdef: {kind!r}")
    items: list[tuple[int, int, str, bytes]] = []

    sig_match = re.search(rf"\bresource\s+app_signature\s+{_QUOTED_STR_RE}\s*;", clean)
    if sig_match:
        sig_str = _unescape_rdef_string(sig_match.group(1))
        if not sig_str or "\x00" in sig_str:
            raise ValueError("invalid app_signature in .rdef")
        sig = sig_str.encode("utf-8") + b"\x00"
        if len(sig) > MAX_MIME_SIG_BYTES:
            raise ValueError(
                f"app_signature exceeds Haiku B_MIME_TYPE_LENGTH ({MAX_MIME_SIG_BYTES})"
            )
        items.append((fourcc("MIMS"), 1, "BEOS:APP_SIG", sig))

    flags_match = re.search(r"\bresource\s+app_flags\s+([^;]+);", clean)
    if flags_match:
        flags_val = 0
        for part in flags_match.group(1).split("|"):
            tok = part.strip()
            if not tok:
                continue
            if tok in APP_FLAGS_MAP:
                flags_val |= APP_FLAGS_MAP[tok]
            else:
                flags_val |= _check_u32(int(tok, 0), f"app_flags token {tok!r}")
        items.append(
            (fourcc("APPF"), 1, "BEOS:APP_FLAGS", struct.pack("<I", _check_u32(flags_val, "app_flags")))
        )

    ver_match = re.search(r"\bresource\s+app_version\s*\{([^}]*)\}\s*;", clean, re.S)
    if ver_match:
        body = ver_match.group(1)

        def parse_int_field(field: str, default: int = 0) -> int:
            m = re.search(rf"\b{field}\s*=\s*([^,\n;]+)", body)
            if not m:
                return default
            raw = m.group(1).strip()
            if raw in APP_VARIETY_MAP:
                return APP_VARIETY_MAP[raw]
            return _check_u32(int(raw, 0), f"app_version.{field}")

        def parse_str_field(field: str, max_len: int) -> bytes:
            m = re.search(rf"\b{field}\s*=\s*{_QUOTED_STR_RE}", body)
            val = _unescape_rdef_string(m.group(1)) if m else ""
            # Truncate strictly on UTF-8 codepoint boundaries (SEC-L3 / L-5)
            out_bytes = bytearray()
            for ch in val:
                enc = ch.encode("utf-8")
                if len(out_bytes) + len(enc) > max_len - 1:
                    break
                out_bytes.extend(enc)
            return bytes(out_bytes).ljust(max_len, b"\x00")

        ver_bytes = (
            struct.pack(
                "<5I",
                parse_int_field("major"),
                parse_int_field("middle"),
                parse_int_field("minor"),
                parse_int_field("variety", 5),
                parse_int_field("internal"),
            )
            + parse_str_field("short_info", 64)
            + parse_str_field("long_info", 256)
        )
        items.append((fourcc("APPV"), 1, "BEOS:APP_VERSION", ver_bytes))

    ft_match = re.search(r"\bresource\s+file_types\s+message\s*\{([^}]*)\}\s*;", clean, re.S)
    if ft_match:
        types_list = [
            _unescape_rdef_string(m.group(1))
            for m in re.finditer(rf'"types"\s*=\s*{_QUOTED_STR_RE}', ft_match.group(1))
        ]
        if not types_list or any(not t or "\x00" in t for t in types_list):
            raise ValueError("empty or malformed file_types message in .rdef")
        items.append((fourcc("MSGG"), 1, "BEOS:FILE_TYPES", _serialize_file_types_bmessage(types_list)))

    icon_match = re.search(r"\bresource\s+vector_icon\s*\{([^}]*)\}\s*;", clean, re.S)
    if icon_match:
        hex_chunks = re.findall(r'\$"([0-9A-Fa-f\s]+)"', icon_match.group(1))
        if not hex_chunks:
            raise ValueError("empty or malformed vector_icon resource in .rdef")
        hex_str = "".join(re.sub(r"\s+", "", c) for c in hex_chunks)
        if not hex_str:
            raise ValueError("empty vector_icon payload in .rdef")
        icon_bytes = bytes.fromhex(hex_str)
        validate_hvif(icon_bytes)
        items.append((fourcc("VICN"), 101, "BEOS:ICON", icon_bytes))

    if not items:
        raise ValueError("no supported resources found in .rdef")
    return items


def serialize_resources(items: list[tuple[int, int, str, bytes]]) -> bytes:
    """Serializes resource entries into Haiku's binary resource payload."""
    if not items:
        raise ValueError("cannot serialize empty resource list")

    # Group items by type_code preserving first-seen type order (matching rc/BResources).
    grouped: list[tuple[int, int, str, bytes]] = []
    seen_types: list[int] = []
    for item in items:
        if item[0] not in seen_types:
            seen_types.append(item[0])
    for t in seen_types:
        grouped.extend(i for i in items if i[0] == t)

    count = len(grouped)
    index_section_size = align_up(
        INDEX_SECTION_HEADER_SIZE + count * INDEX_ENTRY_SIZE,
        INDEX_SECTION_ALIGNMENT,
    )
    unknown_section_offset = INDEX_SECTION_OFFSET + index_section_size
    data_offset = unknown_section_offset + UNKNOWN_SECTION_SIZE
    data_blob = b"".join(item[3] for item in grouped)
    info_table_offset = data_offset + len(data_blob)

    # Build info table body
    info_parts: list[bytes] = []
    prev_type: int | None = None
    for idx, (rtype, rid, rname, _rdata) in enumerate(grouped, start=1):
        if prev_type is None or rtype != prev_type:
            if prev_type is not None:
                info_parts.append(struct.pack("<II", 0xFFFFFFFF, 0xFFFFFFFF))
            prev_type = rtype
            info_parts.append(struct.pack("<I", rtype))
        name_bytes = (rname.encode("utf-8") + b"\x00") if rname else b""
        if len(name_bytes) > 0xFFFF:
            raise ValueError(f"resource name too long: {rname!r}")
        info_parts.append(struct.pack("<iiH", rid, idx, len(name_bytes)))
        if name_bytes:
            info_parts.append(name_bytes)
    info_parts.append(struct.pack("<II", 0xFFFFFFFF, 0xFFFFFFFF))
    info_body = b"".join(info_parts)
    info_table_end = struct.pack("<II", calculate_checksum(info_body), 0)
    info_table = info_body + info_table_end

    if info_table_offset + len(info_table) > 0xFFFFFFFF:
        raise ValueError("serialized resource payload exceeds 32-bit Haiku resource limit")

    # 1. resources_header (68 bytes)
    header = struct.pack(
        "<4I13I",
        RESOURCES_HEADER_MAGIC,
        count,
        INDEX_SECTION_OFFSET,
        INDEX_SECTION_OFFSET + index_section_size,
        *([0] * 13),
    )

    # 2. resource_index_section_header (132 bytes) + entries + pattern padding
    index_header = bytearray()
    index_header += struct.pack("<II", INDEX_SECTION_OFFSET, index_section_size)
    index_header += fill_pattern(INDEX_SECTION_OFFSET + len(index_header), 1)
    index_header += struct.pack("<II", unknown_section_offset, UNKNOWN_SECTION_SIZE)
    index_header += fill_pattern(INDEX_SECTION_OFFSET + len(index_header), 25)
    index_header += struct.pack("<II", info_table_offset, len(info_table))
    index_header += fill_pattern(INDEX_SECTION_OFFSET + len(index_header), 1)
    if len(index_header) != INDEX_SECTION_HEADER_SIZE:
        raise RuntimeError("internal error: invalid index section header size")

    entries = bytearray()
    cur_off = data_offset
    for _rtype, _rid, _rname, rdata in grouped:
        entries += struct.pack("<III", cur_off, len(rdata), 0)
        cur_off += len(rdata)

    used_in_index = INDEX_SECTION_HEADER_SIZE + len(entries)
    pad_bytes = index_section_size - used_in_index
    index_pad = fill_pattern(INDEX_SECTION_OFFSET + used_in_index, pad_bytes // 4)
    index_section = bytes(index_header) + bytes(entries) + index_pad
    if len(index_section) != index_section_size:
        raise RuntimeError("internal error: invalid index section size")

    # 3. unknown section
    unknown_section = fill_pattern(unknown_section_offset, UNKNOWN_SECTION_SIZE // 4)

    return header + index_section + unknown_section + data_blob + info_table


def elf64_resource_offset(elf: bytes) -> int:
    """Computes the exact 8-byte-aligned ELF64 resource offset per Haiku ResourceFile."""
    file_size = len(elf)
    if (
        file_size < ELF64_HEADER_SIZE
        or elf[:4] != b"\x7fELF"
        or elf[4] != 2
        or elf[5] != 1
        or elf[6] != 1
    ):
        raise ValueError("target binary is not a little-endian EV_CURRENT ELF64 file")

    e_phoff, e_shoff = struct.unpack_from("<QQ", elf, 32)
    e_ehsize, e_phentsize, e_phnum, e_shentsize, e_shnum = struct.unpack_from(
        "<HHHHH", elf, 52
    )
    if e_ehsize < ELF64_HEADER_SIZE or e_ehsize > 96 or e_ehsize > file_size:
        raise ValueError(f"invalid ELF64 header size: {e_ehsize}")
    end = e_ehsize

    if e_phoff and e_phnum:
        if e_phentsize < ELF64_PHDR_MIN_SIZE or e_phoff < e_ehsize:
            raise ValueError(f"invalid ELF64 program header table: off={e_phoff} entsz={e_phentsize}")
        ph_end = e_phoff + e_phentsize * e_phnum
        if e_phoff > file_size or ph_end > file_size:
            raise ValueError("ELF64 program header table exceeds file")
        end = max(end, ph_end)
        for i in range(e_phnum):
            p_type, _flags, p_offset, _va, _pa, p_filesz = struct.unpack_from(
                "<IIQQQQ", elf, e_phoff + i * e_phentsize
            )
            if p_type != 0:
                if p_offset > file_size or p_filesz > file_size - p_offset:
                    raise ValueError("ELF64 segment exceeds file")
                end = max(end, p_offset + p_filesz)

    if e_shoff and e_shnum:
        if e_shentsize < ELF64_SHDR_MIN_SIZE or e_shoff < e_ehsize:
            raise ValueError(f"invalid ELF64 section header table: off={e_shoff} entsz={e_shentsize}")
        sh_end = e_shoff + e_shentsize * e_shnum
        if e_shoff > file_size or sh_end > file_size:
            raise ValueError("ELF64 section header table exceeds file")
        end = max(end, sh_end)
        for i in range(e_shnum):
            _name, sh_type, _flags, _addr, sh_offset, sh_size = struct.unpack_from(
                "<IIQQQQ", elf, e_shoff + i * e_shentsize
            )
            if sh_type not in (0, 8):
                if sh_offset < e_ehsize or sh_offset > file_size or sh_size > file_size - sh_offset:
                    raise ValueError("ELF64 section exceeds file")
                end = max(end, sh_offset + sh_size)

    return align_up(end, 8)


def extract_elf64_resources(elf: bytes) -> dict[tuple[int, int, str], bytes]:
    """Reads and strictly verifies embedded Haiku resources from an ELF64 binary."""
    base = elf64_resource_offset(elf)
    if base >= len(elf):
        return {}
    blob = elf[base:]
    blob_len = len(blob)
    if blob_len < RESOURCES_HEADER_SIZE + INDEX_SECTION_HEADER_SIZE:
        raise ValueError("truncated resource header")

    magic, count, idx_off, _admin_sz = struct.unpack_from("<4I", blob, 0)
    if magic != RESOURCES_HEADER_MAGIC or idx_off != INDEX_SECTION_OFFSET:
        raise ValueError(f"invalid Haiku resource magic: {magic:#x}")

    r_idx_off, r_idx_sz, _, r_unk_off, r_unk_sz = struct.unpack_from("<5I", blob, idx_off)
    if (
        r_idx_off != INDEX_SECTION_OFFSET
        or r_idx_sz < INDEX_SECTION_HEADER_SIZE
        or idx_off + r_idx_sz > blob_len
        or r_unk_sz != UNKNOWN_SECTION_SIZE
        or r_unk_off + r_unk_sz > blob_len
    ):
        raise ValueError("invalid resource index section header")

    max_entries = (r_idx_sz - INDEX_SECTION_HEADER_SIZE) // INDEX_ENTRY_SIZE
    if count > max_entries:
        raise ValueError(
            f"resource count ({count}) exceeds index section capacity ({max_entries})"
        )

    info_off, info_sz = struct.unpack_from("<2I", blob, idx_off + 20 + 100)
    if info_off >= blob_len or info_sz < 8 or info_sz > blob_len - info_off:
        raise ValueError("invalid resource info table bounds")

    entries: list[tuple[int, int]] = []
    entry_base = idx_off + INDEX_SECTION_HEADER_SIZE
    for i in range(count):
        off, sz, _pad = struct.unpack_from("<3I", blob, entry_base + i * INDEX_ENTRY_SIZE)
        if off > blob_len or sz > blob_len - off:
            raise ValueError(f"resource entry {i} exceeds file")
        entries.append((off, sz))

    info_table = blob[info_off : info_off + info_sz]
    expected_cs, term = struct.unpack_from("<2I", info_table, len(info_table) - 8)
    actual_cs = calculate_checksum(info_table[:-8])
    if term != 0 or expected_cs != actual_cs:
        raise ValueError(
            f"resource info table checksum mismatch: {expected_cs:#x} != {actual_cs:#x}"
        )

    out: dict[tuple[int, int, str], bytes] = {}
    pos = 0
    body = info_table[:-8]
    body_len = len(body)
    while pos < body_len:
        if pos + 4 > body_len:
            raise ValueError("truncated resource type header in info table")
        if pos + 8 <= body_len and struct.unpack_from("<2I", body, pos) == (
            0xFFFFFFFF,
            0xFFFFFFFF,
        ):
            pos += 8
            break
        (rtype,) = struct.unpack_from("<I", body, pos)
        pos += 4
        terminated = False
        while pos + 10 <= body_len:
            rid, ridx, name_sz = struct.unpack_from("<iiH", body, pos)
            pos += 10
            if name_sz > body_len - pos:
                raise ValueError("truncated resource name in info table")
            name = ""
            if name_sz > 0:
                raw_name = body[pos : pos + name_sz]
                pos += name_sz
                name = raw_name.rstrip(b"\x00").decode("utf-8", errors="replace")
            if ridx < 1 or ridx > len(entries):
                raise ValueError(f"out-of-range resource entry index: {ridx}")
            key = (rtype, rid, name)
            if key in out:
                raise ValueError(f"duplicate resource entry: {key!r}")
            e_off, e_sz = entries[ridx - 1]
            out[key] = blob[e_off : e_off + e_sz]
            if pos + 8 <= body_len and struct.unpack_from("<2I", body, pos) == (
                0xFFFFFFFF,
                0xFFFFFFFF,
            ):
                pos += 8
                terminated = True
                break
        if not terminated:
            raise ValueError("unterminated resource type block in info table")

    if pos != body_len or len(out) != count:
        raise ValueError(
            f"resource info table entry count mismatch (parsed {len(out)}, expected {count})"
        )
    return out


def embed_rdef_into_elf64(
    elf_path: Path, rdef_path: Path, *, require_bfs_attrs: bool = False
) -> None:
    elf, mode = _read_regular_file(elf_path, MAX_ELF_BYTES)
    rdef_raw, _ = _read_regular_file(rdef_path, MAX_RDEF_BYTES)
    base = elf64_resource_offset(elf)
    items = parse_rdef(rdef_raw.decode("utf-8"))
    payload = serialize_resources(items)

    # Preserve exact ELF bytes up to `base` (zero-padding alignment gap if needed)
    prefix = elf[:base]
    if len(prefix) < base:
        prefix += b"\x00" * (base - len(prefix))
    combined = prefix + payload

    # Verify exact round-trip before atomically replacing binary
    parsed = extract_elf64_resources(combined)
    expected = {(t, rid, name): data for t, rid, name, data in items}
    if parsed != expected:
        raise ValueError("round-trip resource verification mismatch")

    fd, tmp_str = tempfile.mkstemp(prefix=f".{elf_path.name}.rsrc.", dir=elf_path.parent)
    tmp = Path(tmp_str)
    replaced = False
    try:
        with os.fdopen(fd, "wb") as f:
            os.fchmod(f.fileno(), mode & 0o777)
            f.write(combined)
            f.flush()
            os.fsync(f.fileno())
        os.replace(tmp, elf_path)
        replaced = True
    finally:
        if not replaced:
            try:
                tmp.unlink()
            except OSError:
                pass

    # Write BFS extended attributes AFTER atomic replace so inode/xattr mapping stays intact.
    write_bfs_attributes(elf_path, items, require=require_bfs_attrs)


def verify_elf64_resources(
    elf_path: Path, expected_sig: str, rdef_path: Path | None = None
) -> None:
    elf, _ = _read_regular_file(elf_path, MAX_ELF_BYTES)
    resources = extract_elf64_resources(elf)
    sig_key = (fourcc("MIMS"), 1, "BEOS:APP_SIG")
    if sig_key not in resources:
        raise ValueError(f"{elf_path}: missing BEOS:APP_SIG ELF resource")
    actual = resources[sig_key].rstrip(b"\x00").decode("utf-8", errors="replace")
    if actual != expected_sig:
        raise ValueError(
            f"{elf_path}: BEOS:APP_SIG mismatch (got {actual!r}, expected {expected_sig!r})"
        )
    icon_key = (fourcc("VICN"), 101, "BEOS:ICON")
    if icon_key in resources:
        validate_hvif(resources[icon_key])
    if rdef_path is not None:
        rdef_raw, _ = _read_regular_file(rdef_path, MAX_RDEF_BYTES)
        expected_items = parse_rdef(rdef_raw.decode("utf-8"))
        for rtype, rid, rname, rdata in expected_items:
            key = (rtype, rid, rname)
            if key not in resources:
                raise ValueError(f"{elf_path}: missing expected resource {rname!r}")
            if resources[key] != rdata:
                raise ValueError(
                    f"{elf_path}: resource {rname!r} payload mismatch "
                    f"(got {len(resources[key])} B, expected {len(rdata)} B)"
                )


def _require(cond: bool, msg: str) -> None:
    if not cond:
        raise AssertionError(msg)


def _expect_value_error(fn, label: str) -> None:
    try:
        fn()
    except ValueError:
        return
    raise AssertionError(f"expected ValueError for {label}")


def _make_minimal_elf(size: int = 64) -> bytearray:
    fake_elf = bytearray(size)
    fake_elf[0:4] = b"\x7fELF"
    fake_elf[4] = 2  # ELFCLASS64
    fake_elf[5] = 1  # ELFDATA2LSB
    fake_elf[6] = 1  # EV_CURRENT
    struct.pack_into("<H", fake_elf, 52, 64)  # e_ehsize = 64
    return fake_elf


def run_self_test() -> None:
    # Minimal valid HVIF: 1 solid RGB style (#1E64DC), 1 closed no-curves triangle (flags=0x0A), 1 shape
    valid_hvif_hex = "6E63696601031E64DC010A03282848283848010A00010000"
    sample_rdef = f"""
    // Line comment with "quote"
    /* Block comment */
    resource app_signature "application/x-vnd.RenkuOS-Test";
    resource app_flags B_MULTIPLE_LAUNCH | B_BACKGROUND_APP;
    resource app_version {{
        major = 1, middle = 2, minor = 3,
        variety = B_APPV_FINAL, internal = 4,
        short_info = "Short \\"Name\\"", long_info = "Long info"
    }};
    resource vector_icon {{ $"{valid_hvif_hex}" }};
    """
    items = parse_rdef(sample_rdef)
    _require(len(items) == 4, "expected 4 parsed resources")
    payload = serialize_resources(items)

    # 1. Basic round-trip
    combined = bytes(_make_minimal_elf(64)) + payload
    extracted = extract_elf64_resources(combined)
    _require(
        extracted[(fourcc("MIMS"), 1, "BEOS:APP_SIG")] == b"application/x-vnd.RenkuOS-Test\x00",
        "BEOS:APP_SIG mismatch",
    )
    _require(
        extracted[(fourcc("APPF"), 1, "BEOS:APP_FLAGS")] == struct.pack("<I", 0x5),
        "BEOS:APP_FLAGS mismatch",
    )
    ver = extracted[(fourcc("APPV"), 1, "BEOS:APP_VERSION")]
    _require(len(ver) == 340, "BEOS:APP_VERSION must be 340 bytes")
    _require(ver[20:32] == b'Short "Name"', "unescaped short_info mismatch")
    _require(
        extracted[(fourcc("VICN"), 101, "BEOS:ICON")] == bytes.fromhex(valid_hvif_hex),
        "BEOS:ICON mismatch",
    )

    # 1b. HVIF validator rejects malformed pathFlags (0x03 missing PATH_FLAG_NO_CURVES 0x08)
    bad_hvif = bytes.fromhex("6E63696601031E64DC010303282848283848010A00010000")
    _expect_value_error(lambda: validate_hvif(bad_hvif), "bad HVIF pathFlags 0x03")
    _expect_value_error(lambda: validate_hvif(b"BAD!"), "bad HVIF magic")

    # 2. Checksum corruption detection
    corrupt = bytearray(combined)
    corrupt[-10] ^= 0xFF
    _expect_value_error(lambda: extract_elf64_resources(bytes(corrupt)), "corrupt checksum")

    # 3. Malformed ELF header & huge resource count DoS rejection
    bad_phent = _make_minimal_elf(128)
    struct.pack_into("<Q", bad_phent, 32, 64)  # e_phoff = 64
    struct.pack_into("<HH", bad_phent, 54, 16, 1)  # e_phentsize = 16 (< 56), e_phnum = 1
    _expect_value_error(lambda: elf64_resource_offset(bytes(bad_phent)), "small e_phentsize")

    huge_count = bytearray(combined)
    struct.pack_into("<I", huge_count, 68, 0x7FFFFFFF)  # resource count = 2^31-1
    _expect_value_error(lambda: extract_elf64_resources(bytes(huge_count)), "huge count DoS")

    # 4. File-level embed, idempotent re-embed, verify (with & without rdef), symlink refusal
    with tempfile.TemporaryDirectory() as td:
        td_path = Path(td)
        elf_file = td_path / "test.elf"
        rdef_file = td_path / "test.rdef"
        rdef_file.write_text(sample_rdef, encoding="utf-8")

        # Non-8-byte-aligned e_ehsize (67 bytes -> aligned to 72)
        unaligned = _make_minimal_elf(67)
        struct.pack_into("<H", unaligned, 52, 67)
        elf_file.write_bytes(bytes(unaligned))
        os.chmod(elf_file, 0o755)

        embed_rdef_into_elf64(elf_file, rdef_file)
        first_bytes = elf_file.read_bytes()
        _require((elf_file.stat().st_mode & 0o777) == 0o755, "mode preserved")
        verify_elf64_resources(elf_file, "application/x-vnd.RenkuOS-Test", rdef_file)

        # Idempotent re-embed produces identical bytes
        embed_rdef_into_elf64(elf_file, rdef_file)
        _require(elf_file.read_bytes() == first_bytes, "re-embed must be idempotent")

        # Mismatched signature rejected
        _expect_value_error(
            lambda: verify_elf64_resources(elf_file, "application/x-vnd.Wrong", rdef_file),
            "wrong expected signature",
        )

        # Symlinks rejected on both embed and verify
        sym_elf = td_path / "link.elf"
        sym_elf.symlink_to(elf_file)
        _expect_value_error(
            lambda: embed_rdef_into_elf64(sym_elf, rdef_file), "symlink elf embed"
        )
        _expect_value_error(
            lambda: verify_elf64_resources(sym_elf, "application/x-vnd.RenkuOS-Test"),
            "symlink elf verify",
        )

    # 5. file_types message (BEOS:FILE_TYPES) + unknown resource rejection
    ft_rdef = (
        'resource app_signature "application/x-vnd.RenkuOS-FT";\n'
        'resource file_types message { "types" = "text/markdown", "types" = "text/plain" };\n'
    )
    ft_items = parse_rdef(ft_rdef)
    _require(len(ft_items) == 2, "file_types must be parsed")
    _require(ft_items[1][0] == fourcc("MSGG") and ft_items[1][2] == "BEOS:FILE_TYPES", "MSGG BEOS:FILE_TYPES")
    _require(ft_items[1][3].startswith(b"HMF1") and b"text/markdown\x00" in ft_items[1][3], "HMF1 payload")
    _expect_value_error(
        lambda: parse_rdef('resource unknown_kind "bad";'),
        "unsupported resource kind must fail closed",
    )

    print("[OK] embed-rdef.py self-test passed")


def main(argv: list[str]) -> int:
    try:
        if len(argv) == 2 and argv[1] == "--self-test":
            run_self_test()
            return 0
        if len(argv) in (4, 5) and argv[1] == "--verify":
            rdef = Path(argv[4]) if len(argv) == 5 else None
            verify_elf64_resources(Path(argv[2]), argv[3], rdef)
            return 0
        if len(argv) == 4 and argv[1] == "--require-bfs-attrs":
            embed_rdef_into_elf64(Path(argv[2]), Path(argv[3]), require_bfs_attrs=True)
            return 0
        if len(argv) == 3:
            embed_rdef_into_elf64(Path(argv[1]), Path(argv[2]))
            return 0
    except (ValueError, OSError) as exc:
        sys.stderr.write(f"Error: {exc}\n")
        return 1

    sys.stderr.write(
        "Usage:\n"
        "  embed-rdef.py [--require-bfs-attrs] <elf64-binary> <file.rdef>\n"
        "  embed-rdef.py --verify <elf64-binary> <expected-app-sig> [<file.rdef>]\n"
        "  embed-rdef.py --self-test\n"
    )
    return 2


if __name__ == "__main__":
    raise SystemExit(main(sys.argv))
