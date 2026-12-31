#!/usr/bin/env python3
"""Pure-Python ITSF v3 Compiled HTML Help (.chm) compiler & self-verifier for NTcode."""

from __future__ import annotations

import argparse
import os
import struct
import sys
import uuid
from typing import List, Tuple

HELP_TITLE = "NTcode 1.10.0 Help"
DEFAULT_TOPIC = "index.htm"
WINDOW_NAME = "Main"

# Table of contents entries: (title, local_path_or_None_for_book, children)
TOC_TREE = [
    ("Welcome to NTcode 1.10.0", "index.htm", []),
    ("Getting Started & Configuration", "getting-started.htm", []),
    ("GUI Tour, Themes & Image Viewer", "gui.htm", []),
    ("Safety, Approval Modes & /undo", "safety.htm", []),
    ("Reference", None, [
        ("24 Built-in Tools Reference", "tools.htm", []),
        ("Background Tasks & Subagents", "tasks-subagents.htm", []),
        ("Remote MCP, Skills & Playbooks", "mcp-skills.htm", []),
        ("TLS 1.3 Proxy Bridge", "tls-proxy.htm", []),
        ("CLI Flags, Slash Commands & Applets", "cli-commands.htm", []),
    ]),
    ("Legacy Windows Tips & Troubleshooting", "troubleshooting.htm", []),
]

# Alphabetical Index keywords: (keyword, topic_htm)
INDEX_KEYWORDS = [
    ("a11y_tree", "tools.htm"),
    ("Activity Panel (Ctrl+Shift+T)", "tasks-subagents.htm"),
    ("Always trust workspace", "safety.htm"),
    ("Approval Judge (Stage-2 LLM)", "safety.htm"),
    ("Approval modes (audit/confirm/yolo)", "safety.htm"),
    ("Background tasks", "tasks-subagents.htm"),
    ("Capabilities tree", "gui.htm"),
    ("CLI flags", "cli-commands.htm"),
    ("com_eval", "tools.htm"),
    ("com_inspect", "tools.htm"),
    ("config.json (global)", "getting-started.htm"),
    ("Ctrl+F Find in Transcript", "gui.htm"),
    ("curl applet", "cli-commands.htm"),
    ("DejaVu Sans symbol font", "gui.htm"),
    ("DPAPI secret encryption", "safety.htm"),
    ("Drag-and-drop files", "gui.htm"),
    ("Environment variables", "getting-started.htm"),
    ("Ephemeral mode (--ephemeral)", "safety.htm"),
    ("fs_edit", "tools.htm"),
    ("fs_read (text & images)", "tools.htm"),
    ("fs_write", "tools.htm"),
    ("HTA & VBScript tips", "troubleshooting.htm"),
    ("Image Viewer (PNG/BMP/JPEG)", "gui.htm"),
    ("Inline transcript thumbnails", "gui.htm"),
    ("input_send", "tools.htm"),
    ("Job Object GUI launch rule", "tools.htm"),
    ("jq applet", "cli-commands.htm"),
    ("Live Log Viewer", "tasks-subagents.htm"),
    ("MCP servers (remote hosted)", "mcp-skills.htm"),
    ("Microsoft.XMLHTTP fallback", "troubleshooting.htm"),
    ("Playbooks (built-in)", "mcp-skills.htm"),
    ("proc_exec", "tools.htm"),
    ("reg_query / reg_write", "tools.htm"),
    ("research subagent", "tasks-subagents.htm"),
    ("rg applet", "cli-commands.htm"),
    ("screen_capture (PrintWindow/BitBlt)", "tools.htm"),
    ("Secret redaction", "safety.htm"),
    ("Session delete / purge / vacuum", "safety.htm"),
    ("Sessions & Resume", "gui.htm"),
    ("Settings dialog", "getting-started.htm"),
    ("Setup Wizard", "getting-started.htm"),
    ("Skills (Markdown)", "mcp-skills.htm"),
    ("Slash commands", "cli-commands.htm"),
    ("Subagents", "tasks-subagents.htm"),
    ("svc_manage", "tools.htm"),
    ("sys_inspect", "tools.htm"),
    ("Themes (Paper / CRT Green / Amber)", "gui.htm"),
    ("TLS 1.3 Proxy Bridge", "tls-proxy.htm"),
    ("Undo / Mutations Inspector", "safety.htm"),
    ("win32_ui", "tools.htm"),
    ("Windows 2000 SP4 notes", "troubleshooting.htm"),
    ("Windows XP SP3 notes", "troubleshooting.htm"),
    ("worker subagent", "tasks-subagents.htm"),
    ("workspace.json", "getting-started.htm"),
]

# Standard ITSF/CHM GUIDs
GUID_ITSF_FILES = uuid.UUID("7c01fd10-7baa-11d0-9e0c-00a0c922e6ec").bytes_le
GUID_ITSP_FILES = uuid.UUID("7c01fd11-7baa-11d0-9e0c-00a0c922e6ec").bytes_le
GUID_DIR_HDR = uuid.UUID("5d02926a-212e-11d0-9df9-00a0c922e6ec").bytes_le
GUID_DIR_HDR2 = uuid.UUID("5d02926b-212e-11d0-9df9-00a0c922e6ec").bytes_le


def encint(value: int) -> bytes:
    """Encode non-negative integer as CHM big-endian 7-bit VLQ."""
    if value < 0:
        raise ValueError(f"Negative encint: {value}")
    if value == 0:
        return b"\x00"
    out = []
    while value > 0:
        out.append(value & 0x7F)
        value >>= 7
    out.reverse()
    for i in range(len(out) - 1):
        out[i] |= 0x80
    return bytes(out)


def decint(data: bytes, pos: int) -> Tuple[int, int]:
    """Decode CHM big-endian 7-bit VLQ."""
    val = 0
    while True:
        b = data[pos]
        pos += 1
        val = (val << 7) | (b & 0x7F)
        if not (b & 0x80):
            return val, pos


def build_toc_hhc() -> bytes:
    lines = [
        "<!DOCTYPE HTML PUBLIC \"-//IETF//DTD HTML//EN\">",
        "<HTML><HEAD><META HTTP-EQUIV=\"Content-Type\" CONTENT=\"text/html; charset=utf-8\"></HEAD><BODY>",
        "<OBJECT type=\"text/site properties\">",
        "  <param name=\"ImageType\" value=\"Folder\">",
        "</OBJECT>",
        "<UL>",
    ]

    def emit(items, indent: str) -> None:
        for title, local, children in items:
            esc_title = title.replace("&", "&amp;").replace('"', "&quot;")
            lines.append(f"{indent}<LI><OBJECT type=\"text/sitemap\">")
            lines.append(f"{indent}  <param name=\"Name\" value=\"{esc_title}\">")
            if local:
                lines.append(f"{indent}  <param name=\"Local\" value=\"{local}\">")
            lines.append(f"{indent}</OBJECT>")
            if children:
                lines.append(f"{indent}<UL>")
                emit(children, indent + "  ")
                lines.append(f"{indent}</UL>")

    emit(TOC_TREE, "  ")
    lines.append("</UL></BODY></HTML>")
    return ("\r\n".join(lines) + "\r\n").encode("utf-8")


def build_index_hhk() -> bytes:
    lines = [
        "<!DOCTYPE HTML PUBLIC \"-//IETF//DTD HTML//EN\">",
        "<HTML><HEAD><META HTTP-EQUIV=\"Content-Type\" CONTENT=\"text/html; charset=utf-8\"></HEAD><BODY>",
        "<UL>",
    ]
    for kw, local in sorted(INDEX_KEYWORDS, key=lambda x: x[0].lower()):
        esc_kw = kw.replace("&", "&amp;").replace('"', "&quot;")
        lines.append("  <LI><OBJECT type=\"text/sitemap\">")
        lines.append(f"    <param name=\"Name\" value=\"{esc_kw}\">")
        lines.append(f"    <param name=\"Local\" value=\"{local}\">")
        lines.append("  </OBJECT>")
    lines.append("</UL></BODY></HTML>")
    return ("\r\n".join(lines) + "\r\n").encode("utf-8")


def build_namelist() -> bytes:
    name = "Uncompressed".encode("utf-16-le") + b"\x00\x00"
    name_chars = len("Uncompressed")
    body = struct.pack("<H", name_chars) + name
    total_words = (4 + len(body)) // 2
    return struct.pack("<HH", total_words, 1) + body


class StringPool:
    def __init__(self) -> None:
        self.buf = bytearray(b"\x00")
        self.map = {"": 0}

    def add(self, text: str) -> int:
        if text in self.map:
            return self.map[text]
        off = len(self.buf)
        self.buf.extend(text.encode("utf-8") + b"\x00")
        self.map[text] = off
        return off

    def bytes(self) -> bytes:
        return bytes(self.buf)


def build_system_and_metadata(topics: List[Tuple[str, str]]) -> dict:
    """Build /#SYSTEM, /#STRINGS, /#WINDOWS, /#URLSTR, /#URLTBL, /#TOPICS."""
    strings = StringPool()

    # /#URLSTR + /#URLTBL + /#TOPICS (one entry per HTML topic)
    urlstr = bytearray(b"\x00")
    urltbl = bytearray()
    topics_bin = bytearray()

    for idx, (local_path, title) in enumerate(topics):
        title_off = strings.add(title)
        # Align each URLSTR entry block to 4 bytes inside 4096-byte page feel
        url_rec_off = len(urlstr)
        urlstr.extend(struct.pack("<II", 0, 0))  # hash/id fields
        urlstr.extend(local_path.encode("utf-8") + b"\x00")
        # URLTBL entry: unknown(4), topic_idx(4), urlstr_off(4)
        urltbl_off = len(urltbl)
        urltbl.extend(struct.pack("<III", 0, idx, url_rec_off))
        # TOPICS entry: toc_idx(4), title_off(4), urltbl_off(4), visibility(2), unknown(2)
        topics_bin.extend(struct.pack("<IIIHH", 0, title_off, urltbl_off, 6, 0))

    # /#WINDOWS: 1 window definition ("Main"), 196 bytes (0xC4) per entry
    w_name_off = strings.add(WINDOW_NAME)
    w_title_off = strings.add(HELP_TITLE)
    w_toc_off = strings.add("toc.hhc")
    w_idx_off = strings.add("index.hhk")
    w_def_off = strings.add(DEFAULT_TOPIC)
    w_home_off = strings.add(DEFAULT_TOPIC)

    # Exact 32-bit <htmlhelp.h> / hhctrl.ocx HH_WINTYPE bitmasks
    HHWIN_PARAM_PROPERTIES = 1 << 1
    HHWIN_PARAM_RECT       = 1 << 4
    HHWIN_PARAM_NAV_WIDTH  = 1 << 5
    HHWIN_PARAM_SHOWSTATE  = 1 << 6
    HHWIN_PARAM_TB_FLAGS   = 1 << 8
    HHWIN_PARAM_EXPANSION  = 1 << 9
    HHWIN_PARAM_TABPOS     = 1 << 10
    HHWIN_PARAM_CUR_TAB    = 1 << 13
    valid_members = (
        HHWIN_PARAM_PROPERTIES
        | HHWIN_PARAM_RECT
        | HHWIN_PARAM_NAV_WIDTH
        | HHWIN_PARAM_SHOWSTATE
        | HHWIN_PARAM_TB_FLAGS
        | HHWIN_PARAM_EXPANSION
        | HHWIN_PARAM_TABPOS
        | HHWIN_PARAM_CUR_TAB
    )  # 0x2772 (no STYLES, INFOTYPES, or TABORDER)

    HHWIN_PROP_TRI_PANE      = 1 << 5
    HHWIN_PROP_AUTO_SYNC     = 1 << 8
    HHWIN_PROP_TAB_FAVORITES = 1 << 12
    HHWIN_PROP_CHANGE_TITLE  = 1 << 13
    HHWIN_PROP_USER_POS      = 1 << 18
    win_props = (
        HHWIN_PROP_TRI_PANE
        | HHWIN_PROP_AUTO_SYNC
        | HHWIN_PROP_TAB_FAVORITES
        | HHWIN_PROP_CHANGE_TITLE
        | HHWIN_PROP_USER_POS
    )  # 0x00043120 (no TAB_SEARCH / TAB_ADVSEARCH since $FIftiMain is omitted)

    # Toolbar buttons: EXPAND | BACK | FORWARD | HOME | SYNC | OPTIONS | PRINT
    tb_buttons = (
        (1 << 1) | (1 << 2) | (1 << 3) | (1 << 6)
        | (1 << 11) | (1 << 12) | (1 << 13)
    )  # 0x0000384E

    win_entry = bytearray(196)
    struct.pack_into("<I", win_entry, 0x00, 196)           # cbStruct
    struct.pack_into("<I", win_entry, 0x04, 0)             # fUniCodeStrings
    struct.pack_into("<I", win_entry, 0x08, w_name_off)    # pszType ("Main")
    struct.pack_into("<I", win_entry, 0x0C, valid_members) # fsValidMembers
    struct.pack_into("<I", win_entry, 0x10, win_props)     # fsWinProperties
    struct.pack_into("<I", win_entry, 0x14, w_title_off)   # pszCaption
    struct.pack_into("<I", win_entry, 0x18, 0)             # dwStyles
    struct.pack_into("<I", win_entry, 0x1C, 0)             # dwExStyles
    # Initial window rect: left, top, right, bottom
    struct.pack_into("<iiii", win_entry, 0x20, 60, 40, 880, 620)
    struct.pack_into("<I", win_entry, 0x30, 5)             # nShowState (SW_SHOW)
    struct.pack_into("<I", win_entry, 0x4C, 230)           # iNavWidth
    struct.pack_into("<I", win_entry, 0x60, w_toc_off)     # pszToc ("toc.hhc")
    struct.pack_into("<I", win_entry, 0x64, w_idx_off)     # pszIndex ("index.hhk")
    struct.pack_into("<I", win_entry, 0x68, w_def_off)     # pszFile ("index.htm")
    struct.pack_into("<I", win_entry, 0x6C, w_home_off)    # pszHome ("index.htm")
    struct.pack_into("<I", win_entry, 0x70, tb_buttons)    # fsToolBarFlags
    struct.pack_into("<I", win_entry, 0x74, 0)             # fNotExpanded (0 = show nav pane)
    struct.pack_into("<I", win_entry, 0x78, 0)             # curNavType (0 = Contents)
    struct.pack_into("<I", win_entry, 0x7C, 0)             # tabpos (0 = Top)

    windows_bin = struct.pack("<II", 1, 196) + bytes(win_entry)

    # /#SYSTEM
    def sys_rec(code: int, payload: bytes) -> bytes:
        return struct.pack("<HH", code, len(payload)) + payload

    sys_bin = bytearray(struct.pack("<I", 3))  # version 3
    sys_bin.extend(sys_rec(0, b"toc.hhc\x00"))
    sys_bin.extend(sys_rec(1, b"index.hhk\x00"))
    sys_bin.extend(sys_rec(2, DEFAULT_TOPIC.encode("utf-8") + b"\x00"))
    sys_bin.extend(sys_rec(3, HELP_TITLE.encode("utf-8") + b"\x00"))
    # Tag 4: LCID(4), DBCS(4), FTS(4=0 disabled), KLinks(4=0), ALinks(4=0), FILETIME(8), ...
    sys_bin.extend(sys_rec(4, struct.pack("<IIIIIQII", 0x0409, 0, 0, 0, 0, 0, 0, 0)))
    sys_bin.extend(sys_rec(5, WINDOW_NAME.encode("utf-8") + b"\x00"))
    sys_bin.extend(sys_rec(6, b"ntcode\x00"))
    sys_bin.extend(sys_rec(9, b"NTcode CHM Compiler 1.0\x00"))

    return {
        "/#SYSTEM": bytes(sys_bin),
        "/#STRINGS": strings.bytes(),
        "/#WINDOWS": windows_bin,
        "/#URLSTR": bytes(urlstr),
        "/#URLTBL": bytes(urltbl),
        "/#TOPICS": bytes(topics_bin),
    }


def build_pmgl_chunks(entries: List[Tuple[str, int, int, int]]) -> Tuple[List[bytes], int]:
    """Pack sorted (name, section, offset, length) entries into 4096-byte PMGL leaf chunks."""
    CHUNK_SIZE = 4096
    PMGL_HDR_SIZE = 20
    QUICKREF_DENSITY = 2
    quickref_step = 1 + (1 << QUICKREF_DENSITY)  # 5 when density == 2

    chunks: List[bytes] = []
    idx = 0
    while idx < len(entries):
        buf = bytearray(CHUNK_SIZE)
        pos = PMGL_HDR_SIZE
        qr_offsets: List[int] = []
        count_in_chunk = 0

        while idx < len(entries):
            name, sec, off, length = entries[idx]
            nb = name.encode("utf-8")
            rec = encint(len(nb)) + nb + encint(sec) + encint(off) + encint(length)
            need_qr = count_in_chunk > 0 and count_in_chunk % quickref_step == 0
            next_qr_count = len(qr_offsets) + (1 if need_qr else 0)
            footer_need = 2 + next_qr_count * 2
            if pos + len(rec) + footer_need > CHUNK_SIZE:
                if count_in_chunk == 0:
                    raise ValueError(f"CHM directory entry too large for chunk: {name}")
                break
            if need_qr:
                qr_offsets.append(pos - PMGL_HDR_SIZE)
            buf[pos:pos + len(rec)] = rec
            pos += len(rec)
            count_in_chunk += 1
            idx += 1

        # Quickref footer grows backward from end of chunk: [..., qr1, qr0, num_entries]
        footer_pos = CHUNK_SIZE - 2
        struct.pack_into("<H", buf, footer_pos, count_in_chunk)
        for qoff in qr_offsets:
            footer_pos -= 2
            struct.pack_into("<H", buf, footer_pos, qoff)

        # In itss.dll / chmlib, entries_end = CHUNK_SIZE - free_space (must include footer)
        free_space = CHUNK_SIZE - pos
        chunks.append((buf, free_space, entries[idx - count_in_chunk][0]))

    # Finalize PMGL headers with prev/next links
    out_chunks: List[bytes] = []
    n = len(chunks)
    for ci, (buf, free_space, _first) in enumerate(chunks):
        prev_c = ci - 1 if ci > 0 else -1
        next_c = ci + 1 if ci + 1 < n else -1
        struct.pack_into("<4sIIii", buf, 0, b"PMGL", free_space, 0, prev_c, next_c)
        out_chunks.append(bytes(buf))
    return out_chunks, n


def build_chm(help_dir: str, out_path: str) -> List[Tuple[str, bytes]]:
    # Collect static docs/help files
    files: dict[str, bytes] = {}
    topics: List[Tuple[str, str]] = []

    for fname in sorted(os.listdir(help_dir)):
        fpath = os.path.join(help_dir, fname)
        if not os.path.isfile(fpath):
            continue
        with open(fpath, "rb") as f:
            data = f.read()
        files[f"/{fname}"] = data
        if fname.lower().endswith((".htm", ".html")):
            text = data.decode("utf-8", errors="ignore")
            title = fname
            lo = text.lower()
            s = lo.find("<title>")
            e = lo.find("</title>")
            if s != -1 and e != -1 and e > s + 7:
                title = text[s + 7:e].strip().replace("&amp;", "&")
            topics.append((fname, title))

    if not topics:
        raise RuntimeError(f"No .htm topics found in {help_dir}")

    # Put DEFAULT_TOPIC first in topics list
    topics.sort(key=lambda t: (0 if t[0] == DEFAULT_TOPIC else 1, t[0]))

    files["/toc.hhc"] = build_toc_hhc()
    files["/index.hhk"] = build_index_hhk()
    files["::DataSpace/NameList"] = build_namelist()
    files.update(build_system_and_metadata(topics))

    # Build uncompressed Section 0 data blob & directory entries
    sec0 = bytearray()
    entries: List[Tuple[str, int, int, int]] = []
    # Root directory entry (length=0, offset=0)
    entries.append(("/", 0, 0, 0))
    for name in sorted(files.keys(), key=lambda s: s.lower()):
        data = files[name]
        entries.append((name, 0, len(sec0), len(data)))
        sec0.extend(data)

    # Sort directory entries case-insensitively (standard ITSF requirement)
    entries.sort(key=lambda e: e[0].lower())

    pmgl_chunks, n_chunks = build_pmgl_chunks(entries)
    dir_chunks = bytearray()
    for ch in pmgl_chunks:
        dir_chunks.extend(ch)

    # If multiple PMGL leaf chunks ever exist, append a PMGI index chunk
    root_idx = -1
    if n_chunks > 1:
        pmgi = bytearray(4096)
        ppos = 8
        for ci, ch in enumerate(pmgl_chunks):
            # Extract first entry name from leaf chunk
            nlen, npos = decint(ch, 20)
            fname = ch[npos:npos + nlen]
            rec = encint(nlen) + fname + encint(ci)
            pmgi[ppos:ppos + len(rec)] = rec
            ppos += len(rec)
        fpos = 4096 - 2
        struct.pack_into("<H", pmgi, fpos, n_chunks)
        struct.pack_into("<4sI", pmgi, 0, b"PMGI", 4096 - ppos)
        dir_chunks.extend(pmgi)
        root_idx = n_chunks

    total_chunks = len(dir_chunks) // 4096

    # ITSP header (0x54 bytes)
    itsp = bytearray(0x54)
    struct.pack_into("<4sIIIIIIiiiII", itsp, 0,
                     b"ITSP",
                     1,             # version
                     0x54,          # header_len
                     0x0A,          # unknown_0c
                     4096,          # dir_chunk_size
                     2,             # quick_ref_density
                     1 if n_chunks == 1 else 2,  # index_depth
                     root_idx,      # index_root (-1 when depth==1)
                     0,             # first_pmgl_chunk
                     n_chunks - 1,  # last_pmgl_chunk
                     0xFFFFFFFF,    # unknown_28
                     total_chunks)  # num_dir_chunks
    struct.pack_into("<I", itsp, 0x30, 0x0409)  # language_id
    itsp[0x34:0x44] = GUID_DIR_HDR
    struct.pack_into("<I", itsp, 0x44, 0x54)
    struct.pack_into("<III", itsp, 0x48, 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF)

    # Assemble ITSF v3 file
    hdr_len = 0x60
    hdr_tbl_off = hdr_len
    hdr_tbl_len = 0x18
    dir_off = hdr_tbl_off + hdr_tbl_len
    dir_len = len(itsp) + len(dir_chunks)
    content_off = dir_off + dir_len
    total_len = content_off + len(sec0)

    itsf = bytearray(0x60)
    struct.pack_into("<4sIIIII", itsf, 0x00, b"ITSF", 3, 0x60, 1, 0, 0x0409)
    itsf[0x18:0x28] = GUID_ITSF_FILES
    itsf[0x28:0x38] = GUID_ITSP_FILES
    struct.pack_into("<QQQQ", itsf, 0x38, hdr_tbl_off, hdr_tbl_len, dir_off, dir_len)
    struct.pack_into("<Q", itsf, 0x58, content_off)

    # Header Section 0 table (0x18 bytes): unk(4)=0x01FE, zero(4)=0, file_size(8), zero(8)
    sec_tbl = struct.pack("<IIQQ", 0x01FE, 0, total_len, 0)

    os.makedirs(os.path.dirname(os.path.abspath(out_path)), exist_ok=True)
    with open(out_path, "wb") as f:
        f.write(itsf)
        f.write(sec_tbl)
        f.write(itsp)
        f.write(dir_chunks)
        f.write(sec0)

    return [(k, v) for k, v in sorted(files.items(), key=lambda x: x[0].lower())]


def verify_chm(chm_path: str, expected_files: List[Tuple[str, bytes]]) -> None:
    with open(chm_path, "rb") as f:
        data = f.read()

    sig, ver, hdr_len, _unk, _ts, lang = struct.unpack_from("<4sIIIII", data, 0x00)
    assert sig == b"ITSF" and ver == 3 and hdr_len == 0x60, f"Bad ITSF header: {sig} v{ver} len={hdr_len}"
    tbl_off, tbl_len, dir_off, dir_len = struct.unpack_from("<QQQQ", data, 0x38)
    content_off, = struct.unpack_from("<Q", data, 0x58)
    assert tbl_off == 0x60 and tbl_len == 0x18, "Bad section table offset/len"
    _unk_t, _zero, file_size, _z2 = struct.unpack_from("<IIQQ", data, tbl_off)
    assert _unk_t == 0x01FE and _zero == 0 and file_size == len(data), f"Bad section 0 table: {_unk_t:#x} size={file_size} != {len(data)}"
    assert dir_off == 0x78 and content_off == dir_off + dir_len, "Bad content offset"

    itsp_sig, itsp_ver, itsp_hlen, _u, chunk_sz, _qrd, _depth, _root, first_pmgl, last_pmgl, _u2, num_chunks = struct.unpack_from(
        "<4sIIIIIIiiiII", data, dir_off
    )
    assert itsp_sig == b"ITSP" and itsp_ver == 1 and itsp_hlen == 0x54 and chunk_sz == 4096, "Bad ITSP header"

    found = {}
    prev_name = None
    quickref_step = 1 + (1 << _qrd)
    for ci in range(first_pmgl, last_pmgl + 1):
        base = dir_off + 0x54 + ci * 4096
        chunk = data[base:base + 4096]
        csig, free_sp, _ql, _prev, _next = struct.unpack_from("<4sIIii", chunk, 0)
        assert csig == b"PMGL", f"Chunk {ci} bad sig {csig}"
        num_entries, = struct.unpack_from("<H", chunk, 4096 - 2)
        pos = 20
        entry_offsets: List[int] = []
        for _ in range(num_entries):
            entry_offsets.append(pos - 20)
            nlen, pos = decint(chunk, pos)
            name = chunk[pos:pos + nlen].decode("utf-8")
            pos += nlen
            sec, pos = decint(chunk, pos)
            off, pos = decint(chunk, pos)
            length, pos = decint(chunk, pos)
            if prev_name is not None:
                assert prev_name.lower() <= name.lower(), f"Unsorted: {prev_name} > {name}"
            prev_name = name
            assert sec == 0, f"Unexpected section {sec} for {name}"
            if name != "/":
                found[name] = data[content_off + off:content_off + off + length]
        assert 4096 - free_sp == pos, f"Chunk {ci} PMGL free_space mismatch: 4096 - {free_sp} != {pos}"
        exp_qr_count = (num_entries - 1) // quickref_step if num_entries > 0 else 0
        footer_need = 2 + exp_qr_count * 2
        assert pos + footer_need <= 4096, f"Chunk {ci} PMGL entries collide with quickref footer"
        for k in range(exp_qr_count):
            qr_off, = struct.unpack_from("<H", chunk, 4096 - 4 - k * 2)
            exp_off = entry_offsets[(k + 1) * quickref_step]
            assert qr_off == exp_off, f"Chunk {ci} quickref[{k}] mismatch: {qr_off} != {exp_off}"

    assert len(found) == len(expected_files), f"Entry count mismatch: {len(found)} vs {len(expected_files)}"
    for name, exp_bytes in expected_files:
        assert name in found, f"Missing entry {name}"
        assert found[name] == exp_bytes, f"Content mismatch for {name}"

    def read_cstr(pool: bytes, off: int, label: str) -> str:
        assert 0 <= off < len(pool), f"{label} offset {off} out of bounds (len={len(pool)})"
        nul = pool.find(b"\x00", off)
        assert nul != -1, f"{label} string at {off} is not NUL-terminated"
        return pool[off:nul].decode("utf-8")

    # Validate /#STRINGS & /#WINDOWS (HH_WINTYPE 196-byte layout)
    strings = found["/#STRINGS"]
    windows = found["/#WINDOWS"]
    assert len(windows) == 8 + 196, f"Unexpected /#WINDOWS length: {len(windows)}"
    w_count, w_size = struct.unpack_from("<II", windows, 0)
    assert (w_count, w_size) == (1, 196), f"Bad /#WINDOWS header: count={w_count} size={w_size}"
    we = windows[8:]
    cb_struct, = struct.unpack_from("<I", we, 0x00)
    fs_valid, fs_props = struct.unpack_from("<II", we, 0x0C)
    i_nav_width, = struct.unpack_from("<I", we, 0x4C)
    fs_tb_flags, = struct.unpack_from("<I", we, 0x70)
    assert cb_struct == 196, f"Bad cbStruct: {cb_struct}"
    assert i_nav_width == 230, f"Bad iNavWidth: {i_nav_width}"
    assert fs_valid == 0x2772, f"Bad fsValidMembers: {fs_valid:#x}"
    assert fs_props == 0x00043120, f"Bad fsWinProperties: {fs_props:#x}"
    assert fs_tb_flags == 0x0000384E, f"Bad fsToolBarFlags: {fs_tb_flags:#x}"
    for field_off, expected, label in [
        (0x08, WINDOW_NAME, "pszType"),
        (0x14, HELP_TITLE, "pszCaption"),
        (0x60, "toc.hhc", "pszToc"),
        (0x64, "index.hhk", "pszIndex"),
        (0x68, DEFAULT_TOPIC, "pszFile"),
        (0x6C, DEFAULT_TOPIC, "pszHome"),
    ]:
        str_off, = struct.unpack_from("<I", we, field_off)
        got = read_cstr(strings, str_off, f"#WINDOWS.{label}")
        assert got == expected, f"#WINDOWS.{label} mismatch: {got!r} != {expected!r}"

    # Validate /#TOPICS, /#URLTBL, and /#URLSTR
    topics_bin = found["/#TOPICS"]
    urltbl = found["/#URLTBL"]
    urlstr = found["/#URLSTR"]
    assert len(topics_bin) > 0 and len(topics_bin) % 16 == 0, f"Bad /#TOPICS len: {len(topics_bin)}"
    assert len(urltbl) > 0 and len(urltbl) % 12 == 0, f"Bad /#URLTBL len: {len(urltbl)}"
    for i in range(0, len(topics_bin), 16):
        _toc_idx, title_off, urltbl_off, vis, _unk = struct.unpack_from("<IIIHH", topics_bin, i)
        assert vis == 6, f"#TOPICS[{i // 16}] unexpected visibility: {vis}"
        read_cstr(strings, title_off, f"#TOPICS[{i // 16}].title")
        assert 0 <= urltbl_off <= len(urltbl) - 12 and urltbl_off % 12 == 0, (
            f"#TOPICS[{i // 16}] bad urltbl_off: {urltbl_off}"
        )
        _u0, _tidx, urlstr_off = struct.unpack_from("<III", urltbl, urltbl_off)
        assert 0 <= urlstr_off <= len(urlstr) - 9, f"#URLTBL[{urltbl_off // 12}] bad urlstr_off: {urlstr_off}"
        url = read_cstr(urlstr, urlstr_off + 8, f"#URLSTR[{urlstr_off}]")
        assert f"/{url}" in found, f"#URLSTR target /{url} missing from CHM entries"

    print(f"CHM Verify PASS: {chm_path} ({len(data)} bytes, {len(found)} entries, {num_chunks} dir chunk(s))")


def main() -> int:
    ap = argparse.ArgumentParser(description="Build NTcode ITSF v3 .chm help file")
    ap.add_argument("--src", default="docs/help", help="Source HTML help directory")
    ap.add_argument("--out", default="build/ntcode.chm", help="Output .chm path")
    ap.add_argument("--verify", action="store_true", help="Verify generated .chm structure and byte roundtrip")
    args = ap.parse_args()

    entries = build_chm(args.src, args.out)
    print(f"Generated {args.out} ({os.path.getsize(args.out)} bytes, {len(entries)} files)")
    if args.verify:
        verify_chm(args.out, entries)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
