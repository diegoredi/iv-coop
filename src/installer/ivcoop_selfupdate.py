"""Self-update of the packaged launcher (2.0+) from the signed release manifest.

The running launcher downloads the package named in the manifest, checks its SHA-256 (the manifest itself
is signed), extracts it next to itself and starts the NEW executable with --finish-update. That process
waits for the old one to exit, copies the new files over it (never the local configuration or the trusted
key) and starts the updated launcher again with the original arguments.
"""

from __future__ import annotations

import ctypes
import hashlib
import io
import os
import shutil
import subprocess
import sys
import time
from pathlib import Path, PurePosixPath
from urllib.parse import urljoin
from zipfile import BadZipFile, ZipFile

PACKAGE_DIR = "IV-COOP"
EXECUTABLE = "IV-COOP.exe"
STAGING = ".update-staging"
# Kept from the local install: the player's settings (feeds, relay, game folder), the HTTPS authority of
# the mirror and the update signing key (an update must never replace its own trust anchor).
PROTECTED = frozenset({"update.local.json", "ivcoop-ca.crt", "release-public.pem"})


class SelfUpdateError(Exception):
    def __init__(self, key: str, **details: object) -> None:
        super().__init__(key)
        self.key = key
        self.details = details


def is_packaged() -> bool:
    return os.name == "nt" and bool(getattr(sys, "frozen", False))


def wanted(release: dict, current_revision: int) -> dict | None:
    package = release.get("launcher")
    return package if package and package["revision"] > current_revision else None


def extract_package(data: bytes, staging: Path) -> Path:
    """Extract the launcher zip, refusing absolute paths, '..' and anything outside IV-COOP/."""
    if staging.exists():
        shutil.rmtree(staging)
    staging.mkdir(parents=True)
    try:
        with ZipFile(io.BytesIO(data)) as archive:
            for member in archive.infolist():
                name = PurePosixPath(member.filename)
                if (name.is_absolute() or ".." in name.parts or not name.parts or name.parts[0] != PACKAGE_DIR
                        or "\\" in member.filename or ":" in member.filename):
                    raise SelfUpdateError("launcher.error.launcher_artifact")
                if member.is_dir():
                    continue
                target = staging.joinpath(*name.parts)
                target.parent.mkdir(parents=True, exist_ok=True)
                with archive.open(member) as source, target.open("wb") as out:
                    shutil.copyfileobj(source, out)
    except BadZipFile as exc:
        raise SelfUpdateError("launcher.error.launcher_artifact") from exc
    package = staging / PACKAGE_DIR
    if not (package / EXECUTABLE).is_file():
        raise SelfUpdateError("launcher.error.launcher_artifact")
    return package


def stage(package: dict, feed: str, download, launcher_dir: Path, progress) -> Path:
    """Download and extract the new launcher next to the current one. Returns the staged package folder."""
    probe = launcher_dir / ".write-test"
    try:
        probe.write_bytes(b"")
        probe.unlink()
    except OSError as exc:
        raise SelfUpdateError("launcher.status.self_update_skipped", detail=exc) from exc
    progress("launcher.status.self_update", version=package["version"])
    data = download(urljoin(feed, package["asset"]), package["size"])
    if len(data) != package["size"] or hashlib.sha256(data).hexdigest() != package["sha256"]:
        raise SelfUpdateError("launcher.error.launcher_artifact")
    return extract_package(data, launcher_dir / STAGING)


def start_finisher(staged: Path, launcher_dir: Path, argv: list[str]) -> None:
    flags = 0x00000008 | 0x00000200  # DETACHED_PROCESS | CREATE_NEW_PROCESS_GROUP
    subprocess.Popen([str(staged / EXECUTABLE), "--finish-update", str(launcher_dir), str(os.getpid()), "--", *argv],
                     cwd=staged, creationflags=flags, close_fds=True)


def wait_for_exit(pid: int, timeout_ms: int = 60000) -> None:
    if os.name != "nt":
        return
    synchronize = 0x00100000
    handle = ctypes.windll.kernel32.OpenProcess(synchronize, False, pid)
    if handle:
        try:
            ctypes.windll.kernel32.WaitForSingleObject(handle, timeout_ms)
        finally:
            ctypes.windll.kernel32.CloseHandle(handle)


def copy_package(source: Path, target: Path, *, attempts: int = 40, delay: float = 0.25) -> None:
    """Copy every file of the new package over the install, except the protected local files."""
    for file in sorted(source.rglob("*")):
        if not file.is_file():
            continue
        relative = file.relative_to(source)
        if len(relative.parts) == 1 and relative.name in PROTECTED:
            continue
        destination = target / relative
        destination.parent.mkdir(parents=True, exist_ok=True)
        for attempt in range(attempts):
            try:
                shutil.copy2(file, destination)
                break
            except PermissionError:  # the old process may still hold the file for a moment
                if attempt == attempts - 1:
                    raise
                time.sleep(delay)


def finish(argv: list[str]) -> int:
    """Entry for `IV-COOP.exe --finish-update <launcher_dir> <old_pid> -- <original arguments>`."""
    target, pid = Path(argv[0]), int(argv[1])
    rest = argv[3:] if argv[2:3] == ["--"] else argv[2:]
    wait_for_exit(pid)
    copy_package(Path(sys.executable).resolve().parent, target)
    subprocess.Popen([str(target / EXECUTABLE), *rest], cwd=target, close_fds=True)
    return 0


def cleanup(launcher_dir: Path) -> None:
    """Remove a finished staging folder (best effort: the finisher may still be closing)."""
    staging = launcher_dir / STAGING
    if staging.is_dir() and Path(sys.executable).resolve().parent != (staging / PACKAGE_DIR).resolve():
        shutil.rmtree(staging, ignore_errors=True)
