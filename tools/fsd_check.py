#!/usr/bin/env python3
"""Feature-Sliced Design (FSD) & RAGE safety linter for IV-COOP.

Rules enforced:
1. Layer direction: common <- (net, game) <- features <- ui <- (client, server)
2. Slices under src/features/<slice>/ MUST NOT include headers from another slice.
3. Hardcoded memory addresses/offsets (0x[0-9A-Fa-f]{6,}) are forbidden outside src/game/signatures/.
"""

from __future__ import annotations

import re
import sys
from pathlib import Path

LAYER_ORDER = {
    "common": 0,
    "net": 1,
    "game": 1,
    "features": 2,
    "ui": 3,
    "client": 4,
    "server": 4,
}

INCLUDE_RE = re.compile(r'^\s*#\s*include\s+"([^"]+)"', re.MULTILINE)
HEX_ADDR_RE = re.compile(r"\b0x[0-9A-Fa-f]{6,}\b")


def classify_file(rel: Path) -> tuple[str | None, str | None]:
    parts = rel.parts
    if len(parts) < 2 or parts[0] != "src":
        return None, None
    layer = parts[1]
    if layer not in LAYER_ORDER:
        return None, None
    slice_name = parts[2] if layer == "features" and len(parts) >= 4 else None
    return layer, slice_name


def check_repo(root: Path) -> list[str]:
    errors: list[str] = []
    src_dir = root / "src"
    if not src_dir.is_dir():
        return [f"Missing src/ directory under {root}"]

    for path in sorted(src_dir.rglob("*")):
        if path.suffix.lower() not in {".hpp", ".h", ".cpp"}:
            continue
        rel = path.relative_to(root)
        layer, slice_name = classify_file(rel)
        if layer is None:
            continue
        text = path.read_text(encoding="utf-8", errors="ignore")

        # 1 & 2. Check includes
        for match in INCLUDE_RE.finditer(text):
            inc = match.group(1).replace("\\", "/")
            inc_parts = Path(inc).parts
            if not inc_parts:
                continue
            target_layer = inc_parts[0]
            if target_layer in LAYER_ORDER:
                if LAYER_ORDER[target_layer] > LAYER_ORDER[layer]:
                    errors.append(
                        f"{rel.as_posix()}: forbidden upward include '{inc}' ({layer} -> {target_layer})"
                    )
                if layer == "features" and target_layer == "features" and len(inc_parts) >= 2:
                    target_slice = inc_parts[1]
                    if slice_name and target_slice != slice_name:
                        errors.append(
                            f"{rel.as_posix()}: forbidden cross-slice include '{inc}' ({slice_name} -> {target_slice})"
                        )

        # 3. Forbid hardcoded 24-bit/32-bit hex addresses outside src/game/signatures/
        is_sig_dir = "src/game/signatures/" in rel.as_posix()
        if not is_sig_dir:
            for line_no, line in enumerate(text.splitlines(), start=1):
                stripped = line.strip()
                if stripped.startswith("//"):
                    continue
                for hex_match in HEX_ADDR_RE.finditer(stripped):
                    errors.append(
                        f"{rel.as_posix()}:{line_no}: forbidden hardcoded address '{hex_match.group(0)}' outside src/game/signatures/"
                    )

    return errors


def main() -> int:
    root = Path(sys.argv[1]).resolve() if len(sys.argv) > 1 else Path(__file__).resolve().parents[1]
    errors = check_repo(root)
    if errors:
        print(f"FSD check FAILED ({len(errors)} violation(s)):")
        for err in errors:
            print(f"  - {err}")
        return 1
    print("FSD check PASSED (0 violations).")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
