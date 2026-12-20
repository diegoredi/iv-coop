#!/usr/bin/env python3
"""Packages an IV-COOP distribution archive without bundling third-party binaries."""

from __future__ import annotations

import argparse
import hashlib
import json
import zipfile
from pathlib import Path

FORBIDDEN_NAMES = {
    "dinput8.dll",
    "dsound.dll",
    "xlive.dll",
    "gtaiv.eflc.fusionfix.asi",
    "vc_redist.x86.exe",
    "coopnet.asi",
}


def sha256_bytes(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest().lower()


def build_release(root: Path, version: str, out_dir: Path) -> Path:
    out_dir.mkdir(parents=True, exist_ok=True)
    archive = out_dir / f"ivcoop-{version}.zip"
    included: list[dict] = []

    with zipfile.ZipFile(archive, "w", compression=zipfile.ZIP_DEFLATED) as zf:
        for folder in ("data", "src/installer", "docs"):
            base = root / folder
            if not base.is_dir():
                continue
            for path in sorted(base.rglob("*")):
                if (not path.is_file() or "__pycache__" in path.parts or path.name.endswith(".local.json")
                        or path.suffix.lower() in {".pem", ".key"}):
                    continue
                if path.name.lower() in FORBIDDEN_NAMES:
                    raise RuntimeError(f"Refusing to bundle forbidden third-party binary: {path}")
                rel = path.relative_to(root).as_posix()
                data = path.read_bytes()
                zf.writestr(rel, data)
                included.append({"path": rel, "sha256": sha256_bytes(data), "size": len(data)})

        for root_file in ("README.md", "MASTER_PROMPT.md"):
            p = root / root_file
            if p.is_file():
                data = p.read_bytes()
                zf.writestr(root_file, data)
                included.append({"path": root_file, "sha256": sha256_bytes(data), "size": len(data)})

        # Include built ivcoop.asi if compiled locally
        asi = root / "build" / "win32-release" / "Release" / "ivcoop.asi"
        if asi.is_file():
            data = asi.read_bytes()
            zf.writestr("plugins/ivcoop.asi", data)
            included.append({"path": "plugins/ivcoop.asi", "sha256": sha256_bytes(data), "size": len(data)})

    archive_sha = hashlib.sha256(archive.read_bytes()).hexdigest().lower()
    manifest = {"version": version, "archive": archive.name, "sha256": archive_sha, "files": included}
    (out_dir / f"ivcoop-{version}.manifest.json").write_text(json.dumps(manifest, indent=2), encoding="utf-8")
    return archive


def main() -> int:
    parser = argparse.ArgumentParser(description="Package IV-COOP release bundle")
    parser.add_argument("--version", default="0.1.0-dev")
    parser.add_argument("--out-dir", type=Path, default=Path("dist"))
    args = parser.parse_args()
    root = Path(__file__).resolve().parents[1]
    archive = build_release(root, args.version, root / args.out_dir)
    print(f"Created release archive: {archive}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
