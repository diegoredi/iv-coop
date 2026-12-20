#!/usr/bin/env python3
"""IV-COOP Automatic Installer & Dependency Manager (CLI + core engine).

Handles:
- Auto-detection of GTA IV: Complete Edition (Steam, libraryfolders.vdf, Rockstar Launcher)
- GTAIV.exe FileVersion validation via Win32 version.dll
- Process check (GTAIV.exe running)
- VC++ x86 Redistributable registry check
- Conflict detection (legacy Liberty City Together coopnet.asi, duplicate ASI loaders, ScriptHook)
- Download (strict TLS) or offline-cache loading of FusionFix, Ultimate ASI Loader, VC++ x86, IV-COOP
- Mandatory SHA-256 verification (supports pinned hashes; refuses mismatches)
- FusionFix dinput8.dll deduplication (never installs duplicate ASI loaders)
- Reversible backup manifest (ivcoop_backup/), save-game backup, repair, and clean uninstall
"""

from __future__ import annotations

import argparse
import ctypes
import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
import urllib.error
import urllib.request
import zipfile
from dataclasses import dataclass, field
from datetime import datetime, timezone
from pathlib import Path
from typing import Callable, Optional

if os.name == "nt":
    import winreg
else:
    winreg = None  # type: ignore[assignment]

PROJECT_ROOT = Path(sys._MEIPASS) if getattr(sys, "frozen", False) else Path(__file__).resolve().parents[2]
DEFAULT_MANIFEST_PATH = PROJECT_ROOT / "data" / "installer" / "dependencies.json"
DEFAULT_LOCALES_DIR = PROJECT_ROOT / "data" / "locales"
BACKUP_DIR_NAME = "ivcoop_backup"
BACKUP_MANIFEST_NAME = "install_manifest.json"
QUARANTINE_DIR_NAME = "quarantine"
SAVES_BACKUP_DIR_NAME = "saves_backup"
GAME_BACKUP_DIR_NAME = "original_files"
ASI_PROXY_NAMES = ("dinput8.dll", "dsound.dll", "xlive.dll", "version.dll", "winmm.dll")
FUSIONFIX_NAME = "GTAIV.EFLC.FusionFix.asi"


@dataclass
class Conflict:
    rule_id: str
    severity: str  # "error" or "warning"
    reason_key: str
    files: list[str] = field(default_factory=list)


@dataclass
class InspectionReport:
    game_dir: Path
    exists: bool
    exe_found: bool
    exe_version: Optional[str]
    version_supported: bool
    game_running: bool
    has_tlad: bool
    has_tbogt: bool
    fusionfix_present: bool
    asi_loaders_present: list[str]
    vcredist_x86_installed: bool
    writable: bool
    conflicts: list[Conflict] = field(default_factory=list)


class Locale:
    def __init__(self, lang: str = "pt-BR", locales_dir: Path = DEFAULT_LOCALES_DIR) -> None:
        self.lang = lang
        self.data: dict[str, str] = {}
        path = locales_dir / f"{lang}.json"
        if not path.is_file():
            path = locales_dir / "en-US.json"
        if path.is_file():
            self.data = json.loads(path.read_text(encoding="utf-8"))

    def t(self, key: str, **kwargs: object) -> str:
        text = self.data.get(key, key)
        try:
            return text.format(**kwargs) if kwargs else text
        except KeyError:
            return text


def load_manifest(manifest_path: Path = DEFAULT_MANIFEST_PATH) -> dict:
    return json.loads(manifest_path.read_text(encoding="utf-8"))


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(65536), b""):
            h.update(chunk)
    return h.hexdigest().lower()


def verify_sha256(path: Path, expected_sha256: str, allow_unpinned: bool = False) -> bool:
    if not expected_sha256 or expected_sha256.upper() == "PIN_ON_RELEASE":
        if allow_unpinned:
            return True
        raise ValueError(f"Checksum not pinned for {path.name}; refusing unverified artifact (use --allow-unpinned for dev).")
    actual = sha256_file(path)
    if actual != expected_sha256.lower():
        raise ValueError(f"SHA-256 mismatch for {path.name}: expected {expected_sha256.lower()}, got {actual}")
    return True


def _parse_steam_library_folders(vdf_path: Path) -> list[Path]:
    if not vdf_path.is_file():
        return []
    text = vdf_path.read_text(encoding="utf-8", errors="ignore")
    matches = re.findall(r'"path"\s*"([^"]+)"', text)
    paths: list[Path] = []
    for raw in matches:
        normalized = raw.replace("\\\\", "\\")
        p = Path(normalized)
        if p.exists():
            paths.append(p)
    return paths


def _reg_read_value(hive_name: str, subkey: str, value_name: str) -> Optional[object]:
    if winreg is None:
        return None
    hive = winreg.HKEY_LOCAL_MACHINE if hive_name == "HKLM" else winreg.HKEY_CURRENT_USER
    for flags in (winreg.KEY_READ | winreg.KEY_WOW64_32KEY, winreg.KEY_READ | winreg.KEY_WOW64_64KEY, winreg.KEY_READ):
        try:
            with winreg.OpenKey(hive, subkey, 0, flags) as key:
                val, _ = winreg.QueryValueEx(key, value_name)
                return val
        except OSError:
            continue
    return None


def detect_gtaiv_installs() -> list[Path]:
    candidates: list[Path] = []

    # 1. Steam registry + libraryfolders.vdf
    steam_path_raw = _reg_read_value("HKCU", r"Software\Valve\Steam", "SteamPath")
    if not steam_path_raw:
        steam_path_raw = _reg_read_value("HKLM", r"SOFTWARE\WOW6432Node\Valve\Steam", "InstallPath")
    if isinstance(steam_path_raw, str):
        steam_root = Path(steam_path_raw)
        libraries = [steam_root] + _parse_steam_library_folders(steam_root / "steamapps" / "libraryfolders.vdf")
        for lib in libraries:
            for rel in (
                Path("steamapps/common/Grand Theft Auto IV/GTAIV"),
                Path("steamapps/common/Grand Theft Auto IV"),
            ):
                candidates.append(lib / rel)

    # 2. Rockstar Games Launcher registry
    for rgl_key in (
        r"SOFTWARE\WOW6432Node\Rockstar Games\Grand Theft Auto IV",
        r"SOFTWARE\WOW6432Node\Rockstar Games\GTAIV",
    ):
        val = _reg_read_value("HKLM", rgl_key, "InstallFolder")
        if isinstance(val, str):
            candidates.append(Path(val))
            candidates.append(Path(val) / "GTAIV")

    # 3. Common fallback paths
    for common in (
        r"C:\Program Files (x86)\Steam\steamapps\common\Grand Theft Auto IV\GTAIV",
        r"C:\Program Files\Rockstar Games\Grand Theft Auto IV\GTAIV",
        r"D:\SteamLibrary\steamapps\common\Grand Theft Auto IV\GTAIV",
    ):
        candidates.append(Path(common))

    found: list[Path] = []
    seen: set[str] = set()
    for path in candidates:
        exe = path / "GTAIV.exe"
        if exe.is_file():
            key = str(path.resolve()).lower()
            if key not in seen:
                seen.add(key)
                found.append(path.resolve())
    return found


def get_exe_file_version(exe_path: Path, *, allow_mock_marker: bool = True) -> Optional[str]:
    if not exe_path.is_file():
        return None
    # Support mock test marker file beside fake GTAIV.exe in unit tests
    mock_file = exe_path.with_suffix(".exe.version")
    if allow_mock_marker and mock_file.is_file():
        return mock_file.read_text(encoding="utf-8").strip()
    if os.name != "nt":
        return None
    try:
        version_dll = ctypes.windll.version
        size = version_dll.GetFileVersionInfoSizeW(str(exe_path), None)
        if not size:
            return None
        buf = ctypes.create_string_buffer(size)
        if not version_dll.GetFileVersionInfoW(str(exe_path), 0, size, buf):
            return None
        ptr = ctypes.c_void_p()
        length = ctypes.c_uint()
        if not version_dll.VerQueryValueW(buf, "\\", ctypes.byref(ptr), ctypes.byref(length)):
            return None
        if length.value < 52:
            return None
        # VS_FIXEDFILEINFO offsets: dwFileVersionMS at +8, dwFileVersionLS at +12
        raw = ctypes.string_at(ptr.value, 20)
        ms = int.from_bytes(raw[8:12], "little")
        ls = int.from_bytes(raw[12:16], "little")
        return f"{(ms >> 16) & 0xFFFF}.{ms & 0xFFFF}.{(ls >> 16) & 0xFFFF}.{ls & 0xFFFF}"
    except OSError:
        return None


def is_gtaiv_running() -> bool:
    if os.name != "nt":
        return False
    try:
        res = subprocess.run(
            ["tasklist", "/FI", "IMAGENAME eq GTAIV.exe", "/NH"],
            capture_output=True,
            text=True,
            timeout=5,
            check=False,
        )
        return "GTAIV.exe" in res.stdout
    except (OSError, subprocess.SubprocessError):
        return False


def is_vcredist_x86_installed(manifest: dict) -> bool:
    for dep in manifest.get("dependencies", []):
        if dep.get("id") == "vcredist_x86":
            rc = dep.get("registry_check", {})
            val = _reg_read_value(rc.get("hive", "HKLM"), rc.get("key", ""), rc.get("value", "Installed"))
            return val == rc.get("expected", 1)
    return False


def is_dir_writable(path: Path) -> bool:
    if not path.is_dir():
        return False
    probe = path / ".ivcoop_write_probe"
    try:
        probe.write_text("ok", encoding="utf-8")
        probe.unlink()
        return True
    except OSError:
        return False


def detect_conflicts(game_dir: Path, manifest: dict) -> list[Conflict]:
    conflicts: list[Conflict] = []
    for rule in manifest.get("conflict_rules", []):
        matched: list[str] = []
        if "patterns" in rule:
            for pat in rule["patterns"]:
                if (game_dir / pat).exists():
                    matched.append(pat.replace("\\", "/"))
            if matched:
                conflicts.append(Conflict(rule["id"], rule["severity"], rule["reason_key"], matched))
        elif "mutually_exclusive" in rule:
            present = [f for f in rule["mutually_exclusive"] if (game_dir / f).is_file()]
            if len(present) > 1:
                conflicts.append(Conflict(rule["id"], rule["severity"], rule["reason_key"], present))
    return conflicts


def find_asi_proxies(game_dir: Path) -> list[Path]:
    return [game_dir / name for name in ASI_PROXY_NAMES if (game_dir / name).is_file()]


def find_fusionfix_plugins(game_dir: Path) -> list[Path]:
    candidates = [game_dir / folder / FUSIONFIX_NAME for folder in ("plugins", "", "update")]
    return [path for path in candidates if path.is_file()]


def inspect_game_dir(game_dir: Path, manifest: Optional[dict] = None, skip_process_check: bool = False) -> InspectionReport:
    manifest = manifest or load_manifest()
    exe_path = game_dir / "GTAIV.exe"
    exe_ver = get_exe_file_version(exe_path)
    supported = manifest.get("supported_game_versions", [])
    loaders = [path.name for path in find_asi_proxies(game_dir)]
    fusionfix_present = bool(find_fusionfix_plugins(game_dir))
    return InspectionReport(
        game_dir=game_dir,
        exists=game_dir.is_dir(),
        exe_found=exe_path.is_file(),
        exe_version=exe_ver,
        version_supported=bool(exe_ver and exe_ver in supported),
        game_running=False if skip_process_check else is_gtaiv_running(),
        has_tlad=(game_dir / "TLAD").is_dir(),
        has_tbogt=(game_dir / "TBoGT").is_dir(),
        fusionfix_present=fusionfix_present,
        asi_loaders_present=loaders,
        vcredist_x86_installed=is_vcredist_x86_installed(manifest),
        writable=is_dir_writable(game_dir),
        conflicts=detect_conflicts(game_dir, manifest) if game_dir.is_dir() else [],
    )


def backup_file_if_needed(game_dir: Path, rel_path: str, backup_manifest: dict) -> None:
    src = game_dir / rel_path
    norm = rel_path.replace("\\", "/")
    if not src.is_file():
        if norm not in backup_manifest["created_files"] and norm not in backup_manifest["overwritten_files"]:
            backup_manifest["created_files"].append(norm)
        return
    if norm in backup_manifest["overwritten_files"]:
        return
    dst = game_dir / BACKUP_DIR_NAME / GAME_BACKUP_DIR_NAME / rel_path
    dst.parent.mkdir(parents=True, exist_ok=True)
    shutil.copy2(src, dst)
    backup_manifest["overwritten_files"].append(norm)


def documents_directory() -> Path:
    if os.name == "nt":
        path = ctypes.create_unicode_buffer(260)
        if ctypes.windll.shell32.SHGetFolderPathW(None, 5, None, 0, path) == 0:  # CSIDL_PERSONAL
            return Path(path.value)
    return Path.home() / "Documents"


def backup_saves(game_dir: Path, manifest: dict) -> list[str]:
    backed_up: list[str] = []
    dest_root = game_dir / BACKUP_DIR_NAME / SAVES_BACKUP_DIR_NAME
    for raw_path in manifest.get("save_paths", []):
        if raw_path.startswith("%DOCUMENTS%\\"):
            expanded = documents_directory() / raw_path.removeprefix("%DOCUMENTS%\\")
        else:
            expanded = Path(os.path.expandvars(raw_path))
        if expanded.is_dir():
            target = dest_root / expanded.name
            if target.exists():
                continue
            shutil.copytree(expanded, target, dirs_exist_ok=True)
            backed_up.append(str(expanded))
    return backed_up


def expand_save_path(raw_path: str) -> Path:
    if raw_path.startswith("%DOCUMENTS%\\"):
        return documents_directory() / raw_path.removeprefix("%DOCUMENTS%\\")
    return Path(os.path.expandvars(raw_path))


def default_session_backup_root() -> Path:
    local = os.environ.get("LOCALAPPDATA")
    return (Path(local) if local else Path.home() / "AppData" / "Local") / "IV-COOP" / "save_backups"


def snapshot_saves(manifest: dict, root: Path | None = None, keep: int = 5,
                   now: datetime | None = None) -> Path | None:
    """Copy every save folder before a co-op session (AGENTS rule 6), keeping the newest `keep` copies.

    Returns the snapshot folder, or None when there is nothing to back up. Errors propagate so the
    launcher does not start the game without a backup."""
    sources = [p for p in (expand_save_path(raw) for raw in manifest.get("save_paths", [])) if p.is_dir()]
    if not sources:
        return None
    root = root or default_session_backup_root()
    stamp = (now or datetime.now()).strftime("%Y%m%d-%H%M%S")
    target = root / stamp
    suffix = 1
    while target.exists():
        target = root / f"{stamp}-{suffix}"
        suffix += 1
    for source in sources:
        shutil.copytree(source, target / source.name)
    snapshots = sorted((p for p in root.iterdir() if p.is_dir()), key=lambda p: p.name)
    for old in snapshots[:-keep] if keep > 0 else []:
        shutil.rmtree(old, ignore_errors=True)
    return target


def quarantine_conflicts(game_dir: Path, conflicts: list[Conflict], backup_manifest: dict) -> list[str]:
    moved: list[str] = []
    q_root = game_dir / BACKUP_DIR_NAME / QUARANTINE_DIR_NAME
    for conflict in conflicts:
        if conflict.severity != "error":
            continue
        # For duplicate ASI loaders, keep dinput8.dll if present and quarantine others
        targets = conflict.files
        if conflict.rule_id == "duplicate_asi_loader" and "dinput8.dll" in conflict.files:
            targets = [f for f in conflict.files if f != "dinput8.dll"]
        for rel in targets:
            src = game_dir / rel
            if src.is_file():
                dst = q_root / rel
                dst.parent.mkdir(parents=True, exist_ok=True)
                shutil.move(str(src), str(dst))
                norm = rel.replace("\\", "/")
                if norm not in backup_manifest["quarantined_files"]:
                    backup_manifest["quarantined_files"].append(norm)
                moved.append(norm)
    return moved


def download_file(url: str, dest: Path, timeout_sec: int = 60, retries: int = 2) -> Path:
    dest.parent.mkdir(parents=True, exist_ok=True)
    last_err: Optional[Exception] = None
    for _ in range(retries + 1):
        try:
            req = urllib.request.Request(url, headers={"User-Agent": "IV-COOP-Installer/0.1"})
            with urllib.request.urlopen(req, timeout=timeout_sec) as resp, dest.open("wb") as out:
                if resp.status != 200:
                    raise urllib.error.HTTPError(url, resp.status, resp.reason, resp.headers, None)
                shutil.copyfileobj(resp, out)
            return dest
        except Exception as exc:  # noqa: BLE001
            last_err = exc
    raise RuntimeError(f"Failed to download {url}: {last_err}")


def safe_extract_zip(zip_path: Path, game_dir: Path, backup_manifest: dict, target_single: Optional[str] = None) -> list[str]:
    extracted: list[str] = []
    root_resolved = game_dir.resolve()
    with zipfile.ZipFile(zip_path, "r") as zf:
        for member in zf.infolist():
            if member.is_dir():
                continue
            member_name = member.filename.replace("\\", "/")
            if target_single:
                if Path(member_name).name.lower() != target_single.lower():
                    continue
                rel = target_single
            else:
                rel = member_name
            dest = (game_dir / rel).resolve()
            if not str(dest).startswith(str(root_resolved) + os.sep) and dest != root_resolved:
                raise ValueError(f"Refusing zip-slip entry: {member.filename}")
            backup_file_if_needed(game_dir, rel, backup_manifest)
            dest.parent.mkdir(parents=True, exist_ok=True)
            with zf.open(member, "r") as src, dest.open("wb") as out:
                shutil.copyfileobj(src, out)
            extracted.append(rel)
    return extracted


def resolve_artifact(
    dep: dict,
    offline_cache: Optional[Path],
    download_dir: Path,
    allow_unpinned: bool,
) -> Optional[Path]:
    asset_name = dep.get("asset_name") or (Path(dep.get("download_url", "")).name if dep.get("download_url") else "")
    if offline_cache and asset_name:
        cached = offline_cache / asset_name
        if cached.is_file():
            verify_sha256(cached, dep.get("sha256", ""), allow_unpinned=allow_unpinned)
            return cached
        if dep.get("source_type") == "local_or_release":
            return None
        raise FileNotFoundError(f"Offline cache missing {asset_name} in {offline_cache}")

    url = dep.get("download_url", "")
    if not url:
        return None
    dest = download_dir / (asset_name or f"{dep['id']}.bin")
    download_file(url, dest)
    verify_sha256(dest, dep.get("sha256", ""), allow_unpinned=allow_unpinned)
    return dest


def install_or_update(
    game_dir: Path,
    manifest: Optional[dict] = None,
    offline_cache: Optional[Path] = None,
    allow_unpinned: bool = False,
    resolve_conflicts: bool = False,
    skip_vcredist: bool = False,
    skip_process_check: bool = False,
    dry_run: bool = False,
    progress_cb: Optional[Callable[[str, int], None]] = None,
) -> dict:
    manifest = manifest or load_manifest()
    report = inspect_game_dir(game_dir, manifest, skip_process_check=skip_process_check)
    if not report.exe_found:
        raise FileNotFoundError(f"GTAIV.exe not found in {game_dir}")
    if report.game_running:
        raise RuntimeError("GTAIV.exe is currently running. Close it before installing.")
    if not report.version_supported:
        expected = ", ".join(manifest.get("supported_game_versions", []))
        raise RuntimeError(f"Unsupported GTAIV.exe version {report.exe_version!r} (expected: {expected})")
    if not report.writable:
        raise PermissionError(f"Directory is not writable: {game_dir}")

    error_conflicts = [c for c in report.conflicts if c.severity == "error"]
    if error_conflicts and not resolve_conflicts:
        details = ", ".join(f"{c.rule_id}: {c.files}" for c in error_conflicts)
        raise RuntimeError(f"Conflicting mods detected ({details}). Re-run with --resolve-conflicts to quarantine safely.")

    backup_root = game_dir / BACKUP_DIR_NAME
    manifest_file = backup_root / BACKUP_MANIFEST_NAME
    if manifest_file.is_file():
        backup_manifest = json.loads(manifest_file.read_text(encoding="utf-8"))
    else:
        backup_manifest = {
            "installed_at": datetime.now(timezone.utc).isoformat(),
            "mod_version": manifest.get("mod_version", "unknown"),
            "game_version": report.exe_version,
            "overwritten_files": [],
            "created_files": [],
            "quarantined_files": [],
            "installed_deps": [],
            "saves_backed_up": [],
        }

    summary = {"dry_run": dry_run, "actions": [], "quarantined": [], "saves_backed_up": []}
    if dry_run:
        summary["actions"].append(f"Would install FusionFix, conditional Ultimate ASI Loader, VC++ x86, and IV-COOP into {game_dir}")
        return summary

    backup_root.mkdir(parents=True, exist_ok=True)
    if progress_cb:
        progress_cb("Backing up saves", 10)
    summary["saves_backed_up"] = backup_saves(game_dir, manifest)
    backup_manifest["saves_backed_up"] = summary["saves_backed_up"]

    if error_conflicts and resolve_conflicts:
        summary["quarantined"] = quarantine_conflicts(game_dir, error_conflicts, backup_manifest)

    cache_dir = PROJECT_ROOT / ".cache" / "installer"
    deps = manifest.get("dependencies", [])
    for idx, dep in enumerate(deps):
        dep_id = dep["id"]
        pct = 20 + int((idx + 1) / max(1, len(deps)) * 70)
        if progress_cb:
            progress_cb(f"Processing {dep['name']}", pct)

        # Deduplicate ASI loader if FusionFix (or user) already installed one
        skip_if_exists = dep.get("skip_if_file_exists", [])
        if skip_if_exists and any((game_dir / f).is_file() for f in skip_if_exists):
            summary["actions"].append(f"Skipped {dep_id} (ASI loader already present)")
            continue

        if dep_id == "vcredist_x86":
            if skip_vcredist or is_vcredist_x86_installed(manifest):
                summary["actions"].append("Skipped vcredist_x86 (already installed or skipped)")
                continue
            artifact = resolve_artifact(dep, offline_cache, cache_dir, allow_unpinned)
            if artifact:
                subprocess.run([str(artifact), *dep.get("silent_args", [])], check=True)
                summary["actions"].append("Installed vcredist_x86")
                backup_manifest["installed_deps"].append(dep_id)
            continue

        for rel_dir in dep.get("creates_dirs", []):
            (game_dir / rel_dir).mkdir(parents=True, exist_ok=True)

        artifact = resolve_artifact(dep, offline_cache, cache_dir, allow_unpinned)
        if artifact is None:
            summary["actions"].append(f"Prepared directories for {dep_id} (no package archive supplied)")
            continue

        target_single = dep.get("target_file") if dep.get("install_mode") == "extract_single" else None
        files = safe_extract_zip(artifact, game_dir, backup_manifest, target_single=target_single)
        summary["actions"].append(f"Installed {dep_id} ({len(files)} files)")
        if dep_id not in backup_manifest["installed_deps"]:
            backup_manifest["installed_deps"].append(dep_id)

    backup_manifest["updated_at"] = datetime.now(timezone.utc).isoformat()
    manifest_file.write_text(json.dumps(backup_manifest, indent=2), encoding="utf-8")
    if progress_cb:
        progress_cb("Done", 100)
    return summary


def uninstall_mod(game_dir: Path, skip_process_check: bool = False) -> dict:
    if not skip_process_check and is_gtaiv_running():
        raise RuntimeError("GTAIV.exe is currently running. Close it before uninstalling.")
    backup_root = game_dir / BACKUP_DIR_NAME
    manifest_file = backup_root / BACKUP_MANIFEST_NAME
    if not manifest_file.is_file():
        raise FileNotFoundError(f"No IV-COOP backup manifest found at {manifest_file}")

    backup_manifest = json.loads(manifest_file.read_text(encoding="utf-8"))
    removed: list[str] = []
    restored: list[str] = []

    for rel in backup_manifest.get("created_files", []):
        p = game_dir / rel
        if p.is_file():
            p.unlink()
            removed.append(rel)

    for rel in backup_manifest.get("overwritten_files", []):
        src = backup_root / GAME_BACKUP_DIR_NAME / rel
        dst = game_dir / rel
        if src.is_file():
            dst.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(src, dst)
            restored.append(rel)

    for rel in backup_manifest.get("quarantined_files", []):
        src = backup_root / QUARANTINE_DIR_NAME / rel
        dst = game_dir / rel
        if src.is_file():
            dst.parent.mkdir(parents=True, exist_ok=True)
            shutil.move(str(src), str(dst))
            restored.append(rel)

    # Remove empty created directories (never remove user saves!)
    for d in ("coop/skins", "coop/voices", "coop", "data/ivcoop", "data", "plugins"):
        p = game_dir / d
        if p.is_dir() and not any(p.iterdir()):
            p.rmdir()

    manifest_file.unlink()
    return {"removed": removed, "restored": restored, "saves_preserved": True}


def check_latest_github_release(repo: str, timeout_sec: int = 8) -> Optional[str]:
    url = f"https://api.github.com/repos/{repo}/releases/latest"
    req = urllib.request.Request(url, headers={"User-Agent": "IV-COOP-Installer/0.1", "Accept": "application/vnd.github+json"})
    try:
        with urllib.request.urlopen(req, timeout=timeout_sec) as resp:
            payload = json.loads(resp.read().decode("utf-8"))
            return payload.get("tag_name")
    except (OSError, urllib.error.URLError, json.JSONDecodeError):
        return None


def main(argv: Optional[list[str]] = None) -> int:
    parser = argparse.ArgumentParser(description="IV-COOP Automatic Installer (FusionFix + Ultimate ASI Loader + VC++ x86)")
    parser.add_argument("--game-dir", type=Path, help="Path to GTA IV directory (containing GTAIV.exe)")
    parser.add_argument("--manifest", type=Path, default=DEFAULT_MANIFEST_PATH)
    parser.add_argument("--offline-cache", type=Path, help="Directory with pre-downloaded dependency archives")
    parser.add_argument("--lang", default="pt-BR", choices=["pt-BR", "en-US"])
    parser.add_argument("--inspect", action="store_true", help="Read-only inspection of the GTA IV folder")
    parser.add_argument("--dry-run", action="store_true", help="Simulate install without writing files")
    parser.add_argument("--resolve-conflicts", action="store_true", help="Quarantine conflicting mods to ivcoop_backup/")
    parser.add_argument("--allow-unpinned", action="store_true", help="Allow unpinned PIN_ON_RELEASE dev manifests")
    parser.add_argument("--skip-vcredist", action="store_true")
    parser.add_argument("--uninstall", action="store_true", help="Uninstall IV-COOP and restore backed-up files")
    parser.add_argument("--repair", action="store_true", help="Re-run install to repair missing/changed files")
    parser.add_argument("--silent", action="store_true", help="Minimal output")
    args = parser.parse_args(argv)

    loc = Locale(args.lang)
    manifest = load_manifest(args.manifest)

    game_dir = args.game_dir
    if game_dir is None:
        detected = detect_gtaiv_installs()
        if not detected:
            print("ERROR: GTA IV installation not found. Specify --game-dir.", file=sys.stderr)
            return 2
        game_dir = detected[0]

    if args.inspect:
        rep = inspect_game_dir(game_dir, manifest)
        print(json.dumps({
            "game_dir": str(rep.game_dir),
            "exe_found": rep.exe_found,
            "exe_version": rep.exe_version,
            "version_supported": rep.version_supported,
            "game_running": rep.game_running,
            "has_tlad": rep.has_tlad,
            "has_tbogt": rep.has_tbogt,
            "fusionfix_present": rep.fusionfix_present,
            "asi_loaders_present": rep.asi_loaders_present,
            "vcredist_x86_installed": rep.vcredist_x86_installed,
            "writable": rep.writable,
            "conflicts": [{"rule_id": c.rule_id, "severity": c.severity, "files": c.files} for c in rep.conflicts],
        }, indent=2))
        return 0

    if args.uninstall:
        res = uninstall_mod(game_dir)
        if not args.silent:
            print(loc.t("installer.status.uninstalled"))
            print(json.dumps(res, indent=2))
        return 0

    res = install_or_update(
        game_dir=game_dir,
        manifest=manifest,
        offline_cache=args.offline_cache,
        allow_unpinned=args.allow_unpinned,
        resolve_conflicts=args.resolve_conflicts,
        skip_vcredist=args.skip_vcredist,
        dry_run=args.dry_run,
        progress_cb=None if args.silent else (lambda msg, pct: print(f"[{pct:3d}%] {msg}")),
    )
    if not args.silent:
        if args.dry_run:
            print("[DRY-RUN] Nenhum arquivo foi modificado." if args.lang == "pt-BR" else "[DRY-RUN] No files were modified.")
        else:
            print(loc.t("installer.status.done"))
        print(json.dumps(res, indent=2))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
