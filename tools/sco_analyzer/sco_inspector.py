#!/usr/bin/env python3
"""Read-only RAGE IMG v3 & SCO header inspector for GTA IV / TLAD / TBoGT.

Safely inspects script archive metadata without modifying any game files.
Note: GTA IV retail .img archives are AES-256 encrypted at the TOC level;
this inspector reports the header signature, encryption flag, version, and
entry count (and parses plain unencrypted TOCs when available).
"""

from __future__ import annotations

import argparse
import json
import struct
import sys
from pathlib import Path

IMG_V3_MAGIC = 0xA94E2A52
SCO_MAGIC_PLAIN = b"SCR\x00"


def inspect_img_header(path: Path) -> dict:
    with path.open("rb") as f:
        header = f.read(20)
    if len(header) < 20:
        return {"path": str(path), "valid": False, "reason": "file too small (<20 bytes)"}
    magic, version, num_items, table_size, table_item_size = struct.unpack("<5I", header)
    if magic == IMG_V3_MAGIC:
        return {
            "path": str(path),
            "valid": True,
            "format": "RAGE_IMG_V3_PLAIN",
            "version": version,
            "entry_count": num_items,
            "table_size_bytes": table_size,
            "table_item_size_bytes": table_item_size,
            "encrypted_toc": False,
        }
    return {
        "path": str(path),
        "valid": True,
        "format": "RAGE_IMG_V3_ENCRYPTED_OR_UNKNOWN",
        "raw_magic_hex": f"0x{magic:08X}",
        "size_bytes": path.stat().st_size,
        "encrypted_toc": True,
        "note": "Retail GTA IV IMG v3 headers are AES-encrypted; provide user-supplied key/export for TOC listing.",
    }


def inspect_sco_header(path: Path) -> dict:
    with path.open("rb") as f:
        header = f.read(24)
    if len(header) < 16:
        return {"path": str(path), "valid": False, "reason": "file too small"}
    magic = header[:4]
    if magic == SCO_MAGIC_PLAIN:
        code_size, static_count, global_count = struct.unpack("<3I", header[4:16])
        return {
            "path": str(path),
            "valid": True,
            "format": "SCO_PLAIN",
            "code_size_bytes": code_size,
            "static_count": static_count,
            "global_count": global_count,
        }
    return {
        "path": str(path),
        "valid": False,
        "raw_magic_hex": magic.hex().upper(),
        "reason": "unrecognized or encrypted SCO header",
    }


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="Read-only GTA IV IMG/SCO inspector")
    parser.add_argument("target", type=Path, help="Path to .img or .sco file (or GTA IV root directory)")
    args = parser.parse_args(argv)

    p = args.target
    results: list[dict] = []
    if p.is_dir():
        for rel in (
            "common/data/cdimages/script.img",
            "common/data/cdimages/script_network.img",
            "TLAD/common/data/cdimages/script.img",
            "TLAD/common/data/cdimages/script_network.img",
            "TBoGT/common/data/cdimages/script.img",
            "TBoGT/common/data/cdimages/script_network.img",
        ):
            candidate = p / rel
            if candidate.is_file():
                results.append(inspect_img_header(candidate))
    elif p.suffix.lower() == ".sco":
        results.append(inspect_sco_header(p))
    elif p.suffix.lower() == ".img":
        results.append(inspect_img_header(p))
    else:
        print(f"Unsupported file type: {p}", file=sys.stderr)
        return 2

    print(json.dumps(results, indent=2))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
