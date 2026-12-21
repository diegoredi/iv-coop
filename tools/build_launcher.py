#!/usr/bin/env python3
"""Bundle the Windows launcher and one trusted update feed configuration."""

from __future__ import annotations

import argparse
import re
import subprocess
import sys
from pathlib import Path
from zipfile import ZIP_DEFLATED, ZipFile

ROOT = Path(__file__).resolve().parents[1]
NAME = "IV-COOP"
CLIENT_FILES = ("update.local.json", "release-public.pem")
OPTIONAL_CLIENT_FILES = ("ivcoop-ca.crt",)  # only for a mirror with its own HTTPS authority


def launcher_version() -> tuple[int, str]:
    """LAUNCHER_REVISION / LAUNCHER_VERSION from the launcher source (without importing it)."""
    text = (ROOT / "src/installer/ivcoop_launcher.py").read_text(encoding="utf-8")
    revision = int(re.search(r"^LAUNCHER_REVISION = (\d+)$", text, re.M).group(1))
    version = re.search(r'^LAUNCHER_VERSION = "([0-9.]+)"$', text, re.M).group(1)
    return revision, version


def write_version_file(path: Path) -> None:
    """Windows version resource: an executable without one is a common antivirus heuristic signal."""
    revision, version = launcher_version()
    parts = [int(p) for p in version.split(".")][:3]
    numbers = tuple(parts + [0] * (3 - len(parts)) + [revision])
    strings = {
        "CompanyName": "IV-COOP project",
        "FileDescription": "IV-COOP launcher (updates the GTA IV co-op mod and starts the game)",
        "FileVersion": f"{version}.{revision}",
        "InternalName": NAME,
        "LegalCopyright": "MIT License, IV-COOP contributors",
        "OriginalFilename": f"{NAME}.exe",
        "ProductName": "IV-COOP",
        "ProductVersion": version,
    }
    entries = ",\n".join(f"        StringStruct({k!r}, {v!r})" for k, v in strings.items())
    path.write_text(f"""VSVersionInfo(
  ffi=FixedFileInfo(filevers={numbers}, prodvers={numbers}, mask=0x3f, flags=0x0, OS=0x40004,
                    fileType=0x1, subtype=0x0, date=(0, 0)),
  kids=[
    StringFileInfo([StringTable('040904B0', [
{entries}
    ])]),
    VarFileInfo([VarStruct('Translation', [1033, 1200])])
  ]
)
""", encoding="utf-8")


def build(client_dir: Path, archive: Path) -> None:
    """client_dir holds the configuration bundled with this package. The public package (GitHub) carries a
    config without any server address; the private one adds the mirror and the relay. Self-update keeps
    the player's own config, so both packages share the same program files."""
    for name in CLIENT_FILES:
        if not (client_dir / name).is_file():
            raise FileNotFoundError(client_dir / name)

    work = ROOT / ".cache" / "launcher-build"
    staging = work / "bundle"
    work.mkdir(parents=True, exist_ok=True)
    version_file = work / "version_info.txt"
    write_version_file(version_file)
    # Build with a PyInstaller whose bootloader was compiled locally (see docs/AUTOUPDATE.md): the stock
    # prebuilt bootloader is shared by countless unrelated programs and trips antivirus ML heuristics.
    subprocess.run([
        sys.executable, "-m", "PyInstaller", "--onedir", "--windowed", "--noconfirm", "--noupx", "--name", NAME,
        "--version-file", str(version_file),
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
