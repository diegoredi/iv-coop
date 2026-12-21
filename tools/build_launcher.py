#!/usr/bin/env python3
"""Bundle the Windows launcher and one trusted update feed configuration."""

from __future__ import annotations

import argparse
import subprocess
import sys
from pathlib import Path
from zipfile import ZIP_DEFLATED, ZipFile

ROOT = Path(__file__).resolve().parents[1]
NAME = "IV-COOP"
CLIENT_FILES = ("update.local.json", "release-public.pem")
OPTIONAL_CLIENT_FILES = ("ivcoop-ca.crt",)  # only for a mirror with its own HTTPS authority


def build(client_dir: Path, archive: Path) -> None:
    """client_dir holds the configuration bundled with this package. The public package (GitHub) carries a
    config without any server address; the private one adds the mirror and the relay. Self-update keeps
    the player's own config, so both packages share the same program files."""
    for name in CLIENT_FILES:
        if not (client_dir / name).is_file():
            raise FileNotFoundError(client_dir / name)

    work = ROOT / ".cache" / "launcher-build"
    staging = work / "bundle"
    subprocess.run([
        sys.executable, "-m", "PyInstaller", "--onedir", "--windowed", "--noconfirm", "--name", NAME,
        "--distpath", str(staging), "--workpath", str(work / "work"), "--specpath", str(work),
        "--add-data", f"{ROOT / 'data/locales'}:data/locales",
        "--add-data", f"{ROOT / 'data/installer/dependencies.json'}:data/installer",
        "--copy-metadata", "cryptography", "--copy-metadata", "pefile",
        str(ROOT / "src/installer/ivcoop_desktop.py"),
    ], check=True)

    archive.parent.mkdir(parents=True, exist_ok=True)
    bundle = staging / NAME
    with ZipFile(archive, "w", compression=ZIP_DEFLATED) as package:
        for file in sorted(bundle.rglob("*")):
            if file.is_file():
                package.write(file, file.relative_to(staging).as_posix())
        for name in (*CLIENT_FILES, *OPTIONAL_CLIENT_FILES):
            if (client_dir / name).is_file():
                package.write(client_dir / name, f"{NAME}/{name}")
        python_license = Path(sys.base_prefix) / "LICENSE.txt"
        if python_license.is_file():
            package.write(python_license, f"{NAME}/licenses/Python.txt")
        package.write(ROOT / "docs/AUTOUPDATE.md", f"{NAME}/AUTOUPDATE.md")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--client-dir", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    build(args.client_dir, args.output)
    print(args.output.resolve())
