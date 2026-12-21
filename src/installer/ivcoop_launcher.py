"""Check for an IV-COOP update, then start the official GTA IV launcher."""

from __future__ import annotations

import argparse
import ctypes
import json
import os
import subprocess
import sys
import tempfile
import urllib.error
from contextlib import contextmanager
from dataclasses import dataclass
from pathlib import Path
from typing import Callable

from ivcoop_installer import Locale, detect_gtaiv_installs, is_gtaiv_running, load_manifest, snapshot_saves

LAUNCHER_DIR = Path(sys.executable if getattr(sys, "frozen", False) else __file__).resolve().parent
CONFIG = LAUNCHER_DIR / "update.local.json"
STEAM_URI = "steam://rungameid/12210"
# Launcher 1.x (no self-update) is revision 1. Bump with every launcher package published in a manifest.
LAUNCHER_REVISION = 3
LAUNCHER_VERSION = "2.1"


@dataclass
class Settings:
    feeds: list[tuple[str, Path | None]]  # (manifest URL, HTTPS authority file or None for the system store)
    public_key: Path
    game_dir: Path | None
    relay: str | None


def read_settings(path: Path) -> Settings:
    """update.local.json: {"feeds": [{"url": ..., "ca_cert": ...}, ...], "public_key": ..., "relay": "host:port",
    "game_dir": ...}. The 1.x form {"feed_url": ..., "ca_cert": ...} is still accepted."""
    data = json.loads(path.read_text(encoding="utf-8"))
    base = path.resolve().parent
    entries = data["feeds"] if "feeds" in data else [{"url": data["feed_url"], "ca_cert": data.get("ca_cert")}]
    feeds: list[tuple[str, Path | None]] = []
    for entry in entries:
        url, ca = entry["url"], entry.get("ca_cert")
        if not isinstance(url, str) or not url or (ca is not None and not isinstance(ca, str)):
            raise ValueError(path)
        feeds.append((url, (base / ca).resolve() if ca else None))
    key = data["public_key"]
    game = data.get("game_dir")
    relay = data.get("relay")
    if not feeds or not isinstance(key, str) or not key or (relay is not None and not isinstance(relay, str)):
        raise ValueError(path)
    return Settings(feeds, (base / key).resolve(), (base / game).resolve() if game else None, relay or None)


def resolve_game_dir(game_dir: Path | None, command: list[str]) -> Path | None:
    if command:
        exe = Path(command[0]).resolve()
        if exe.name.casefold() not in {"playgtaiv.exe", "gtaiv.exe"} or not exe.is_file():
            return None
        if game_dir is not None and game_dir.resolve() != exe.parent:
            return None
        game_dir = exe.parent
    if game_dir is None:
        found = detect_gtaiv_installs()
        game_dir = found[0] if found else None
    return game_dir.resolve() if game_dir and (game_dir / "GTAIV.exe").is_file() else None


def launch_game(game_dir: Path, command: list[str]) -> None:
    frozen_windows = os.name == "nt" and getattr(sys, "frozen", False)
    if frozen_windows:
        # The packaged launcher has a private DLL directory. Its game and Steam
        # children must use the normal Windows DLL search order.
        ctypes.windll.kernel32.SetDllDirectoryW(None)
    try:
        if command:
            # Even when a shortcut supplies GTAIV.exe, let the official bootstrapper
            # start the game so Rockstar can pass through the signed-in profile.
            subprocess.Popen([str(game_dir / "PlayGTAIV.exe"), *command[1:]], cwd=game_dir)
        elif any(path.name.casefold() == "steamapps" for path in game_dir.parents):
            os.startfile(STEAM_URI)
        else:
            subprocess.Popen([str(game_dir / "PlayGTAIV.exe")], cwd=game_dir)
    finally:
        if frozen_windows:
            ctypes.windll.kernel32.SetDllDirectoryW(ctypes.c_wchar_p(sys._MEIPASS))


@contextmanager
def launch_lock():
    if os.name != "nt":
        yield
        return
    import msvcrt

    lock_path = Path(tempfile.gettempdir()) / "ivcoop-launcher.lock"
    with lock_path.open("a+b") as lock:
        lock.seek(0)
        msvcrt.locking(lock.fileno(), msvcrt.LK_NBLCK, 1)
        try:
            yield
        finally:
            lock.seek(0)
            msvcrt.locking(lock.fileno(), msvcrt.LK_UNLCK, 1)


def run_with_admin(executable: Path, arguments: list[str], *, show: int = 1) -> int:
    from ctypes import wintypes

    class ShellExecuteInfo(ctypes.Structure):
        _fields_ = [
            ("size", wintypes.DWORD), ("mask", wintypes.ULONG), ("window", wintypes.HWND),
            ("verb", wintypes.LPCWSTR), ("file", wintypes.LPCWSTR), ("parameters", wintypes.LPCWSTR),
            ("directory", wintypes.LPCWSTR), ("show", ctypes.c_int), ("instance", wintypes.HINSTANCE),
            ("id_list", ctypes.c_void_p), ("class_name", wintypes.LPCWSTR), ("class_key", wintypes.HKEY),
            ("hotkey", wintypes.DWORD), ("icon_or_monitor", wintypes.HANDLE), ("process", wintypes.HANDLE),
        ]

    shell = ctypes.WinDLL("shell32", use_last_error=True)
    kernel = ctypes.WinDLL("kernel32", use_last_error=True)
    shell.ShellExecuteExW.argtypes = [ctypes.POINTER(ShellExecuteInfo)]
    shell.ShellExecuteExW.restype = wintypes.BOOL
    kernel.WaitForSingleObject.argtypes = [wintypes.HANDLE, wintypes.DWORD]
    kernel.WaitForSingleObject.restype = wintypes.DWORD
    kernel.GetExitCodeProcess.argtypes = [wintypes.HANDLE, ctypes.POINTER(wintypes.DWORD)]
    kernel.GetExitCodeProcess.restype = wintypes.BOOL
    kernel.CloseHandle.argtypes = [wintypes.HANDLE]
    kernel.CloseHandle.restype = wintypes.BOOL

    info = ShellExecuteInfo()
    info.size = ctypes.sizeof(info)
    info.mask = 0x00000040  # SEE_MASK_NOCLOSEPROCESS
    info.verb = "runas"
    info.file = str(executable)
    info.parameters = subprocess.list2cmdline(arguments)
    info.show = show
    if not shell.ShellExecuteExW(ctypes.byref(info)):
        raise ctypes.WinError(ctypes.get_last_error())
    try:
        if kernel.WaitForSingleObject(info.process, 0xFFFFFFFF) != 0:
            raise ctypes.WinError(ctypes.get_last_error())
        status = wintypes.DWORD()
        if not kernel.GetExitCodeProcess(info.process, ctypes.byref(status)):
            raise ctypes.WinError(ctypes.get_last_error())
        return status.value
    finally:
        kernel.CloseHandle(info.process)


def run_elevated_update(game_dir: Path, config: Path, lang: str, show_errors: bool) -> None:
    worker = [] if getattr(sys, "frozen", False) else [str(Path(__file__).resolve())]
    worker.extend(["--config", str(config.resolve()), "--game-dir", str(game_dir), "--lang", lang,
                   "--update-only", "--elevated-worker"])
    if show_errors:
        worker.append("--show-errors")
    status = run_with_admin(Path(sys.executable), worker)
    if status != 0:
        raise PermissionError(status)


def run_runtime_installer(artifact: Path, arguments: list[str]) -> int:
    return run_with_admin(artifact, arguments, show=0)


def main(
    argv: list[str] | None = None, *, status_cb: Callable[[str], None] | None = None,
    error_cb: Callable[[str], None] | None = None,
) -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--config", type=Path, default=CONFIG)
    parser.add_argument("--game-dir", type=Path)
    parser.add_argument("--lang", default="pt-BR", choices=["pt-BR", "en-US"])
    parser.add_argument("--update-only", action="store_true")
    parser.add_argument("--show-errors", action="store_true", help=argparse.SUPPRESS)
    parser.add_argument("--elevated-worker", action="store_true", help=argparse.SUPPRESS)
    parser.add_argument("command", nargs=argparse.REMAINDER)
    args = parser.parse_args(argv)
    if args.elevated_worker and not args.update_only:
        parser.error("--elevated-worker requires --update-only")
    command = args.command[1:] if args.command[:1] == ["--"] else args.command
    locale = Locale(args.lang)

    def progress(key: str, **details: object) -> None:
        message = locale.t(key, **details)
        if status_cb is None:
            print(message, flush=True)
        else:
            status_cb(message)

    def fail(key: str, **details: object) -> int:
        message = locale.t(key, **details)
        if error_cb is not None:
            error_cb(message)
            return 1
        print(message, file=sys.stderr, flush=True)
        if os.name == "nt" and (command or args.show_errors):
            ctypes.windll.user32.MessageBoxW(None, message, "IV-COOP", 0x10)
        return 1

    try:
        import ivcoop_selfupdate as selfupdate
        from ivcoop_dependencies import dependency_issues, ensure_dependencies, require_no_issues
        from ivcoop_update import UpdateError, apply_release, fetch_from_feeds, validate_game
    except ImportError:
        return fail("launcher.error.requirements")

    try:
        settings = read_settings(args.config)
    except (OSError, ValueError, TypeError, KeyError, AttributeError):
        return fail("launcher.error.config", path=args.config.resolve())
    feed = settings.feeds[0][0]
    game_dir = resolve_game_dir(args.game_dir or settings.game_dir, command)
    if game_dir is None:
        return fail("launcher.error.game_dir")
    if selfupdate.is_packaged():
        selfupdate.cleanup(LAUNCHER_DIR)

    manifest = load_manifest()

    def prepare() -> bool:
        """Returns False when a new launcher was staged and takes over (this one must exit)."""
        validate_game(game_dir, manifest["supported_game_versions"])
        ensure_dependencies(game_dir, manifest, locale, progress, run_runtime_installer)
        fetched = fetch_from_feeds(settings.feeds, settings.public_key, progress)
        package = selfupdate.wanted(fetched.release, LAUNCHER_REVISION)
        if package and not args.elevated_worker and selfupdate.is_packaged():
            try:
                staged = selfupdate.stage(package, fetched.feed, fetched.download, LAUNCHER_DIR, progress)
            except selfupdate.SelfUpdateError as exc:
                progress("launcher.status.self_update_skipped", detail=locale.t(exc.key, **exc.details))
            else:
                progress("launcher.status.self_update_restart")
                selfupdate.start_finisher(staged, LAUNCHER_DIR, sys.argv[1:])
                return False
        apply_release(game_dir, fetched, manifest["supported_game_versions"], progress, relay=settings.relay,
                      launcher_revision=LAUNCHER_REVISION)
        return True

    try:
        if args.elevated_worker:
            prepare()
            return 0
        with launch_lock():
            try:
                if not prepare():
                    return 0
            except PermissionError:
                if os.name != "nt":
                    raise
                progress("launcher.status.elevation")
                run_elevated_update(game_dir, args.config, args.lang, show_errors=bool(error_cb or command or args.show_errors))
            if not args.update_only:
                if is_gtaiv_running():
                    raise UpdateError("installer.status.game_running")
                require_no_issues(dependency_issues(game_dir, manifest, locale))
                # Rule 6: never let a co-op session touch the single-player saves without a fresh copy.
                progress("launcher.status.save_backup")
                try:
                    snapshot_saves(manifest)
                except OSError as exc:
                    raise UpdateError("launcher.error.save_backup", detail=str(exc)) from exc
                progress("launcher.status.play")
                launch_game(game_dir, command)
    except UpdateError as exc:
        return fail(exc.key, **exc.details)
    except (urllib.error.URLError, TimeoutError):
        return fail("launcher.error.feed", feed=feed)
    except OSError as exc:
        return fail("launcher.error.system", detail=exc)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
