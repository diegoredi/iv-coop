"""Verify and apply the IV-COOP release advertised by an HTTPS update feed."""

from __future__ import annotations

import base64
import json
import os
import re
import ssl
import tempfile
import urllib.error
import urllib.request
from dataclasses import dataclass
from datetime import datetime, timezone
from functools import partial
from pathlib import Path
from typing import Callable
from urllib.parse import urljoin, urlsplit

from cryptography.exceptions import InvalidSignature, UnsupportedAlgorithm
from cryptography.hazmat.primitives import serialization
from cryptography.hazmat.primitives.asymmetric.ed25519 import Ed25519PublicKey

from ivcoop_installer import (
    BACKUP_DIR_NAME,
    BACKUP_MANIFEST_NAME,
    backup_file_if_needed,
    get_exe_file_version,
    is_gtaiv_running,
    sha256_file,
    verify_sha256,
)

PLUGIN = "plugins/ivcoop.asi"
# Written for the .asi on every start by launcher 2.0+: its revision and the relay from its local config.
LAUNCHER_SETTINGS = "plugins/ivcoop-launcher.txt"
MAX_MANIFEST_BYTES = 32 * 1024
MAX_PLUGIN_BYTES = 32 * 1024 * 1024
MAX_LAUNCHER_BYTES = 128 * 1024 * 1024
RELAY_PATTERN = r"(off|[A-Za-z0-9.-]{1,100}(:[0-9]{1,5})?)"


class UpdateError(Exception):
    def __init__(self, key: str, **details: object) -> None:
        super().__init__(key)
        self.key = key
        self.details = details


def require_https(url: str) -> str:
    try:
        parsed = urlsplit(url)
    except ValueError as exc:
        raise UpdateError("launcher.error.https") from exc
    if parsed.scheme != "https" or not parsed.hostname or parsed.username or parsed.password or parsed.fragment:
        raise UpdateError("launcher.error.https")
    return url


class HttpsRedirect(urllib.request.HTTPRedirectHandler):
    def redirect_request(self, req, fp, code, msg, headers, newurl):
        require_https(newurl)
        return super().redirect_request(req, fp, code, msg, headers, newurl)


def fetch(url: str, limit: int, *, tls: ssl.SSLContext | None = None) -> bytes:
    req = urllib.request.Request(require_https(url), headers={"User-Agent": "IV-COOP Launcher", "Cache-Control": "no-cache"})
    opener = urllib.request.build_opener(HttpsRedirect(), urllib.request.HTTPSHandler(context=tls))
    with opener.open(req, timeout=12) as response:
        data = response.read(limit + 1)
    if len(data) > limit:
        raise UpdateError("launcher.error.size")
    return data


def decode_manifest(envelope: bytes, public_key: Ed25519PublicKey) -> dict:
    try:
        wrapper = json.loads(envelope)
        payload = base64.b64decode(wrapper["payload"], validate=True)
        signature = base64.b64decode(wrapper["signature"], validate=True)
        public_key.verify(signature, payload)
        release = json.loads(payload)
        if (
            release["schema_version"] != 1
            or release["product"] != "ivcoop"
            or type(release["revision"]) is not int
            or release["revision"] < 1
            or not re.fullmatch(r"[0-9][A-Za-z0-9._-]{0,79}", release["version"])
            or not re.fullmatch(r"ivcoop-[a-z0-9-]{1,80}\.asi", release["asset"])
            or not re.fullmatch(r"[a-f0-9]{64}", release["sha256"])
            or type(release["size"]) is not int
            or not 0 < release["size"] <= MAX_PLUGIN_BYTES
            or not isinstance(release["game_versions"], list)
            or not release["game_versions"]
            or not all(re.fullmatch(r"\d+\.\d+\.\d+\.\d+", version) for version in release["game_versions"])
        ):
            raise ValueError("Invalid release fields")
        # Optional fields (ignored by launcher 1.x): the release channel and the launcher package.
        if "channel" in release and not re.fullmatch(r"[a-z0-9]{1,16}", str(release["channel"])):
            raise ValueError("Invalid channel")
        if "launcher" in release:
            package = release["launcher"]
            if (
                type(package["revision"]) is not int
                or package["revision"] < 1
                or not re.fullmatch(r"[0-9][A-Za-z0-9._-]{0,39}", package["version"])
                or not re.fullmatch(r"ivcoop-launcher-[0-9]{1,6}-[a-f0-9]{64}\.zip", package["asset"])
                or not re.fullmatch(r"[a-f0-9]{64}", package["sha256"])
                or type(package["size"]) is not int
                or not 0 < package["size"] <= MAX_LAUNCHER_BYTES
            ):
                raise ValueError("Invalid launcher fields")
        return release
    except InvalidSignature as exc:
        raise UpdateError("launcher.error.signature") from exc
    except (KeyError, TypeError, ValueError) as exc:
        raise UpdateError("launcher.error.manifest") from exc


def atomic_write(path: Path, data: bytes, *, replace: bool = True) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    # The temporary file lives beside the destination so os.replace stays atomic.
    with tempfile.NamedTemporaryFile(dir=path.parent, delete=False, suffix=".tmp") as stream:
        temporary = Path(stream.name)
        try:
            stream.write(data)
            stream.flush()
            os.fsync(stream.fileno())
        except BaseException:
            stream.close()
            temporary.unlink(missing_ok=True)
            raise
    try:
        if replace:
            os.replace(temporary, path)
        elif os.name == "nt":
            os.rename(temporary, path)  # Windows refuses an existing destination.
        else:
            os.link(temporary, path)
    finally:
        temporary.unlink(missing_ok=True)


def validate_game(game_dir: Path, supported_versions: list[str]) -> str:
    if is_gtaiv_running():
        raise UpdateError("installer.status.game_running")

    game_version = get_exe_file_version(game_dir / "GTAIV.exe", allow_mock_marker=False)
    if game_version not in supported_versions:
        raise UpdateError("installer.status.unsupported_version", version=game_version, expected=", ".join(supported_versions))
    return game_version


@dataclass
class FetchedRelease:
    release: dict
    envelope: bytes
    feed: str
    download: Callable[[str, int], bytes]
    public_key: Ed25519PublicKey


# Failures worth trying the next feed for (network, TLS, a broken or tampered copy on one mirror).
FEED_FALLBACK_ERRORS = ("launcher.error.signature", "launcher.error.manifest", "launcher.error.size",
                        "launcher.error.https", "launcher.error.ca")


def load_public_key(key_path: Path) -> Ed25519PublicKey:
    try:
        public_key = serialization.load_pem_public_key(key_path.read_bytes())
        if not isinstance(public_key, Ed25519PublicKey):
            raise ValueError("Invalid key type")
    except (OSError, ValueError, TypeError, UnsupportedAlgorithm) as exc:
        raise UpdateError("launcher.error.key") from exc
    return public_key


def fetch_release(feed: str, public_key: Ed25519PublicKey, *, ca_cert: Path | None = None) -> FetchedRelease:
    download = fetch
    if ca_cert is not None:
        try:
            tls = ssl.create_default_context(cafile=str(ca_cert))
        except (OSError, ValueError) as exc:
            raise UpdateError("launcher.error.ca") from exc
        download = partial(fetch, tls=tls)
    envelope = download(feed, MAX_MANIFEST_BYTES)
    return FetchedRelease(decode_manifest(envelope, public_key), envelope, feed, download, public_key)


def fetch_from_feeds(feeds: list[tuple[str, Path | None]], key_path: Path, progress) -> FetchedRelease:
    """The first feed that answers with a valid signed manifest (GitHub first, a mirror as fallback)."""
    public_key = load_public_key(key_path)
    progress("launcher.status.checking")
    last: BaseException | None = None
    for feed, ca_cert in feeds:
        try:
            return fetch_release(feed, public_key, ca_cert=ca_cert)
        except UpdateError as exc:
            if exc.key not in FEED_FALLBACK_ERRORS:
                raise
            last = exc
        except (urllib.error.URLError, TimeoutError, ConnectionError, ssl.SSLError) as exc:
            last = exc
    if last is None:
        raise UpdateError("launcher.error.config", path="update.local.json")
    raise last


def write_launcher_settings(game_dir: Path, state: dict, launcher_revision: int, relay: str | None) -> bool:
    """Tell the .asi which launcher started it and the relay from the local config. Writes only on change."""
    path = game_dir / LAUNCHER_SETTINGS
    if path.resolve() != path:
        raise UpdateError("launcher.error.path")
    text = f"launcher={launcher_revision}\n" + (f"relay={relay}\n" if relay else "")
    if path.is_file() and path.read_text(encoding="utf-8", errors="replace") == text:
        return False
    if LAUNCHER_SETTINGS not in state["created_files"] and LAUNCHER_SETTINGS not in state["overwritten_files"]:
        backup_file_if_needed(game_dir, LAUNCHER_SETTINGS, state)
    atomic_write(path, text.encode("utf-8"))
    return True


def update_before_launch(
    game_dir: Path, feed: str, key_path: Path, supported_versions: list[str], progress, *, ca_cert: Path | None = None,
    relay: str | None = None, launcher_revision: int | None = None,
) -> str:
    validate_game(game_dir, supported_versions)
    fetched = fetch_from_feeds([(feed, ca_cert)], key_path, progress)
    return apply_release(game_dir, fetched, supported_versions, progress, relay=relay,
                         launcher_revision=launcher_revision)


def apply_release(
    game_dir: Path, fetched: FetchedRelease, supported_versions: list[str], progress, *,
    relay: str | None = None, launcher_revision: int | None = None,
) -> str:
    game_version = validate_game(game_dir, supported_versions)
    if relay is not None and not re.fullmatch(RELAY_PATTERN, relay):
        raise UpdateError("launcher.error.config", path=LAUNCHER_SETTINGS)
    public_key, release, feed, download = fetched.public_key, fetched.release, fetched.feed, fetched.download
    signed_record = json.loads(fetched.envelope)
    if game_version not in release["game_versions"]:
        raise UpdateError("launcher.error.incompatible", version=game_version)

    game_dir = game_dir.resolve()
    plugin = game_dir / PLUGIN
    backups = game_dir / BACKUP_DIR_NAME
    state_path = backups / BACKUP_MANIFEST_NAME
    previous_plugin = backups / "previous_ivcoop.asi"
    # Refuse redirected paths before writing, including when the launcher has elevated privileges.
    original_plugin = backups / "original_files" / PLUGIN
    if any(p.resolve() != p for p in (plugin, state_path, previous_plugin, original_plugin)):
        raise UpdateError("launcher.error.path")
    old_state = state_path.read_bytes() if state_path.is_file() else None
    try:
        state = json.loads(old_state) if old_state is not None else {
            "created_files": [], "overwritten_files": [], "quarantined_files": [],
            "installed_deps": [], "saves_backed_up": [],
        }
        installed = state.get("signed_update")
        if installed is not None:
            current = decode_manifest(json.dumps(installed).encode("utf-8"), public_key)
            # Moving between channels (old Proxmox feed -> GitHub) may meet the same revision number built
            # differently (with or without a baked relay); a lower revision is still refused.
            same_channel = current.get("channel") == release.get("channel")
            if current["revision"] > release["revision"] or (
                same_channel and current["revision"] == release["revision"] and current != release
            ):
                raise UpdateError("launcher.error.revision")
    except (ValueError, AttributeError) as exc:
        raise UpdateError("launcher.error.state") from exc

    file_matches = plugin.is_file() and sha256_file(plugin) == release["sha256"]
    if file_matches and installed == signed_record:
        if launcher_revision is not None and write_launcher_settings(game_dir, state, launcher_revision, relay):
            atomic_write(state_path, json.dumps(state, indent=2).encode("utf-8"))
        progress("launcher.status.current", version=release["version"])
        return release["version"]

    if not file_matches:
        progress("launcher.status.downloading", version=release["version"])
        binary = download(urljoin(feed, release["asset"]), release["size"])
        if len(binary) != release["size"] or not binary.startswith(b"MZ"):
            raise UpdateError("launcher.error.artifact")
        with tempfile.TemporaryDirectory(prefix="ivcoop-download-") as directory:
            downloaded = Path(directory) / "ivcoop.asi"
            downloaded.write_bytes(binary)
            try:
                verify_sha256(downloaded, release["sha256"])
            except ValueError as exc:
                raise UpdateError("launcher.error.artifact") from exc
    else:
        binary = None

    if is_gtaiv_running():
        raise UpdateError("installer.status.game_running")

    if PLUGIN not in state["created_files"] and PLUGIN not in state["overwritten_files"]:
        backup_file_if_needed(game_dir, PLUGIN, state)
    if binary is not None and plugin.is_file():
        atomic_write(previous_plugin, plugin.read_bytes())
    if "ivcoop" not in state["installed_deps"]:
        state["installed_deps"].append("ivcoop")
    if launcher_revision is not None:
        write_launcher_settings(game_dir, state, launcher_revision, relay)
    state.update(
        signed_update=signed_record, mod_version=release["version"], game_version=game_version,
        updated_at=datetime.now(timezone.utc).isoformat(),
    )
    atomic_write(state_path, json.dumps(state, indent=2).encode("utf-8"))
    try:
        if binary is not None:
            atomic_write(plugin, binary)
    except OSError:
        if old_state is None:
            state_path.unlink(missing_ok=True)
        else:
            atomic_write(state_path, old_state)
        raise

    progress("launcher.status.updated", version=release["version"])
    return release["version"]
