"""Check and install the Windows dependencies used by the co-op plugin."""

from __future__ import annotations

import json
import os
import tempfile
import zipfile
from dataclasses import dataclass
from pathlib import Path

import pefile

from ivcoop_installer import (
    BACKUP_DIR_NAME,
    BACKUP_MANIFEST_NAME,
    FUSIONFIX_NAME,
    SAVES_BACKUP_DIR_NAME,
    Locale,
    backup_saves,
    detect_conflicts,
    find_asi_proxies,
    find_fusionfix_plugins,
    is_vcredist_x86_installed,
    resolve_artifact,
    safe_extract_zip,
)
from ivcoop_update import UpdateError, atomic_write, validate_game

VC_RUNTIME_DLLS = ("msvcp140.dll", "msvcp140_2.dll", "vcruntime140.dll")


@dataclass(frozen=True)
class DependencyIssue:
    message: str
    install_id: str | None = None


def is_x86_dll(path: Path, required_export: bytes | None = None) -> bool:
    try:
        with pefile.PE(str(path), fast_load=True) as image:
            if (image.FILE_HEADER.Machine != pefile.MACHINE_TYPE["IMAGE_FILE_MACHINE_I386"]
                    or not image.is_dll()):
                return False
            if required_export is None:
                return True
            image.parse_data_directories(directories=[pefile.DIRECTORY_ENTRY["IMAGE_DIRECTORY_ENTRY_EXPORT"]])
            exports = getattr(image, "DIRECTORY_ENTRY_EXPORT", None)
            return exports is not None and any(symbol.name == required_export for symbol in exports.symbols)
    except (OSError, pefile.PEFormatError):
        return False


def x86_system_directory() -> Path:
    windows = Path(os.environ.get("SystemRoot", r"C:\Windows"))
    wow64 = windows / "SysWOW64"
    return wow64 if wow64.is_dir() else windows / "System32"


def missing_runtime_dlls(game_dir: Path) -> list[str]:
    system = x86_system_directory()
    missing = []
    for name in VC_RUNTIME_DLLS:
        local_dll = game_dir / name
        path = local_dll if local_dll.is_file() else system / name
        if not is_x86_dll(path):
            missing.append(name)
    return missing


def dependency_issues(game_dir: Path, manifest: dict, locale: Locale) -> list[DependencyIssue]:
    issues = []
    required = {dep["id"] for dep in manifest["dependencies"] if dep.get("required")}

    if "fusionfix" in required:
        candidates = find_fusionfix_plugins(game_dir)
        if not candidates:
            issues.append(DependencyIssue(locale.t("launcher.dependency.fusionfix"), "fusionfix"))
        elif not any(is_x86_dll(path, b"InitializeASI") for path in candidates):
            issues.append(DependencyIssue(locale.t("launcher.dependency.fusionfix_invalid")))

    conflicts = [conflict for conflict in detect_conflicts(game_dir, manifest) if conflict.severity == "error"]
    if "ultimate_asi_loader" in required:
        candidates = find_asi_proxies(game_dir)
        loaders = [path.name for path in candidates if is_x86_dll(path, b"IsUltimateASILoader")]
        if not loaders:
            if candidates:
                issues.append(DependencyIssue(locale.t("launcher.dependency.asi_loader_conflict",
                                                       files=", ".join(path.name for path in candidates))))
            else:
                issues.append(DependencyIssue(locale.t("launcher.dependency.asi_loader"), "ultimate_asi_loader"))
        if len(loaders) > 1 and not any(c.rule_id == "duplicate_asi_loader" for c in conflicts):
            issues.append(DependencyIssue(locale.t("launcher.dependency.asi_loader_duplicate", files=", ".join(loaders))))

    if "vcredist_x86" in required:
        missing = missing_runtime_dlls(game_dir)
        local_conflicts = [name for name in missing if (game_dir / name).exists()]
        if local_conflicts:
            issues.append(DependencyIssue(locale.t("launcher.dependency.vcredist_local", files=", ".join(local_conflicts))))
        elif not is_vcredist_x86_installed(manifest):
            issues.append(DependencyIssue(locale.t("launcher.dependency.vcredist"), "vcredist_x86"))
        else:
            if missing:
                issues.append(DependencyIssue(locale.t("launcher.dependency.vcredist_files", files=", ".join(missing)),
                                              "vcredist_x86"))

    for conflict in conflicts:
        issues.append(DependencyIssue(f"{locale.t(conflict.reason_key)} ({', '.join(conflict.files)})"))
    return issues


def require_no_issues(issues: list[DependencyIssue]) -> None:
    if issues:
        raise UpdateError("launcher.error.dependencies", items="\n".join(f"• {issue.message}" for issue in issues))


def install_archive(game_dir: Path, manifest: dict, dep: dict, archive: Path, staging: Path) -> None:
    dep_id = dep["id"]
    is_loader = dep_id == "ultimate_asi_loader"
    proxy = dep["target_file"] if is_loader else dep["provides_asi_loader"]
    plugin = proxy if is_loader else f"plugins/{FUSIONFIX_NAME}"
    try:
        files = safe_extract_zip(archive, staging, {"created_files": [], "overwritten_files": []},
                                 target_single=proxy if is_loader else None)
    except (ValueError, zipfile.BadZipFile) as exc:
        raise UpdateError("launcher.error.dependency_artifact", name=dep["name"]) from exc
    if not is_x86_dll(staging / plugin, b"IsUltimateASILoader" if is_loader else b"InitializeASI"):
        raise UpdateError("launcher.error.dependency_artifact", name=dep["name"])

    if not is_loader and find_asi_proxies(game_dir):
        files = [name for name in files if name.casefold() != proxy.casefold()]
    elif not is_x86_dll(staging / proxy, b"IsUltimateASILoader"):
        raise UpdateError("launcher.error.dependency_artifact", name=dep["name"])

    # Put the dependency's detection marker last so an interrupted install can be retried.
    files = sorted(set(files), key=lambda name: (name.casefold() == plugin.casefold(), name))
    state_path = game_dir / BACKUP_DIR_NAME / BACKUP_MANIFEST_NAME
    if any(path.resolve() != path for path in [state_path, *(game_dir / name for name in files)]):
        raise UpdateError("launcher.error.path")
    new_files = [name for name in files if not (game_dir / name).exists()]
    old_state = state_path.read_bytes() if state_path.is_file() else None
    try:
        state = json.loads(old_state) if old_state is not None else {}
        for key in ("created_files", "overwritten_files", "quarantined_files", "installed_deps", "saves_backed_up"):
            if not isinstance(state.setdefault(key, []), list):
                raise ValueError(key)
    except (ValueError, AttributeError, TypeError) as exc:
        raise UpdateError("launcher.error.state") from exc

    originals = game_dir / BACKUP_DIR_NAME / SAVES_BACKUP_DIR_NAME
    if originals.resolve() != originals or (originals.exists() and any(p.resolve() != p for p in originals.iterdir())):
        raise UpdateError("launcher.error.path")
    state["saves_backed_up"].extend(backup_saves(game_dir, manifest))
    state["created_files"].extend(name for name in new_files if name not in state["created_files"]
                                  and name not in state["overwritten_files"])
    if dep_id not in state["installed_deps"]:
        state["installed_deps"].append(dep_id)
    atomic_write(state_path, json.dumps(state, indent=2).encode("utf-8"))
    installed = []
    try:
        for name in new_files:
            atomic_write(game_dir / name, (staging / name).read_bytes(), replace=False)
            installed.append(name)
    except OSError:
        for name in reversed(installed):
            (game_dir / name).unlink(missing_ok=True)
        if old_state is None:
            state_path.unlink(missing_ok=True)
        else:
            atomic_write(state_path, old_state)
        raise


def ensure_dependencies(game_dir: Path, manifest: dict, locale: Locale, progress, run_runtime) -> None:
    progress("launcher.status.dependencies")
    issues = dependency_issues(game_dir, manifest, locale)
    for dep in manifest["dependencies"]:
        if any(issue.install_id is None for issue in issues):
            break
        if not any(issue.install_id == dep["id"] for issue in issues):
            continue
        progress("launcher.status.dependency_download", name=dep["name"])
        with tempfile.TemporaryDirectory(prefix="ivcoop-dependency-") as directory:
            work = Path(directory)
            try:
                artifact = resolve_artifact(dep, None, work, allow_unpinned=False)
            except RuntimeError as exc:
                raise UpdateError("launcher.error.dependency_download", name=dep["name"]) from exc
            except ValueError as exc:
                raise UpdateError("launcher.error.dependency_artifact", name=dep["name"]) from exc
            if artifact is None:
                raise UpdateError("launcher.error.dependency_artifact", name=dep["name"])
            validate_game(game_dir, manifest["supported_game_versions"])
            progress("launcher.status.dependency_install", name=dep["name"])
            if dep["id"] == "vcredist_x86":
                arguments = list(dep["silent_args"])
                if is_vcredist_x86_installed(manifest):
                    arguments[0] = "/repair"
                status = run_runtime(artifact, arguments)
                if status in (1641, 3010):
                    raise UpdateError("launcher.error.dependency_restart")
                if status != 0:
                    raise UpdateError("launcher.error.dependency_exit", name=dep["name"], code=status)
            else:
                install_archive(game_dir, manifest, dep, artifact, work / "files")
        issues = dependency_issues(game_dir, manifest, locale)
        if any(issue.install_id == dep["id"] for issue in issues):
            break
    require_no_issues(issues)
