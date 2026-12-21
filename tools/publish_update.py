#!/usr/bin/env python3
"""Prepare a signed release feed for a static HTTPS server."""

from __future__ import annotations

import argparse
import base64
import hashlib
import json
import os
import sys
from pathlib import Path

from cryptography.hazmat.primitives import serialization
from cryptography.hazmat.primitives.asymmetric.ed25519 import Ed25519PrivateKey

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "src" / "installer"))

from ivcoop_installer import load_manifest  # noqa: E402
from ivcoop_update import MAX_LAUNCHER_BYTES, MAX_PLUGIN_BYTES, atomic_write, decode_manifest  # noqa: E402


def generate_keys(private_path: Path, public_path: Path) -> None:
    if private_path.exists() or public_path.exists() or private_path.resolve() == public_path.resolve():
        raise FileExistsError("Choose two different, unused key paths.")
    key = Ed25519PrivateKey.generate()
    private_path.parent.mkdir(parents=True, exist_ok=True)
    public_path.parent.mkdir(parents=True, exist_ok=True)
    with os.fdopen(os.open(private_path, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600), "wb") as target:
        target.write(key.private_bytes(
            serialization.Encoding.PEM, serialization.PrivateFormat.PKCS8, serialization.NoEncryption(),
        ))
    with public_path.open("xb") as target:
        target.write(key.public_key().public_bytes(
            serialization.Encoding.PEM, serialization.PublicFormat.SubjectPublicKeyInfo,
        ))


def build_marker(version: str, revision: int) -> bytes:
    """Marker the client embeds (src/client/dllmain.cpp) so the version shown in game matches the feed."""
    return f"IVCOOP_BUILD:{version}:rev{revision}".encode("ascii") + b"\0"


def prepare_release(asi: Path, private_path: Path, out_dir: Path, version: str, revision: int,
                    *, require_build_marker: bool = True, channel: str | None = None,
                    launcher_zip: Path | None = None, launcher_revision: int | None = None,
                    launcher_version: str | None = None) -> tuple[Path, Path]:
    """Sign latest.json for one channel. channel=None is the 1.x Proxmox feed; "v2" is GitHub (+ mirror),
    which may also carry the launcher package for self-update."""
    key = serialization.load_pem_private_key(private_path.read_bytes(), password=None)
    if not isinstance(key, Ed25519PrivateKey):
        raise ValueError("Expected an Ed25519 private key.")
    binary = asi.read_bytes()
    if not binary.startswith(b"MZ") or len(binary) > MAX_PLUGIN_BYTES:
        raise ValueError("Expected a built ivcoop.asi binary.")
    if require_build_marker and build_marker(version, revision) not in binary:
        raise ValueError(
            f"{asi} was not built as {version} revision {revision}. Reconfigure with "
            f'-DIVCOOP_RELEASE_VERSION={version} -DIVCOOP_RELEASE_REVISION={revision} and rebuild.')
    digest = hashlib.sha256(binary).hexdigest()
    name = f"ivcoop-{revision}-{digest}.asi"
    release = {
        "schema_version": 1,
        "product": "ivcoop",
        "revision": revision,
        "version": version,
        "asset": name,
        "sha256": digest,
        "size": len(binary),
        "game_versions": load_manifest()["supported_game_versions"],
    }
    if channel:
        release["channel"] = channel
    launcher_data = None
    if launcher_zip is not None:
        launcher_data = launcher_zip.read_bytes()
        if not launcher_data.startswith(b"PK") or len(launcher_data) > MAX_LAUNCHER_BYTES or not launcher_revision:
            raise ValueError("Expected a launcher zip and its revision.")
        launcher_digest = hashlib.sha256(launcher_data).hexdigest()
        release["launcher"] = {
            "revision": launcher_revision,
            "version": launcher_version or str(launcher_revision),
            "asset": f"ivcoop-launcher-{launcher_revision}-{launcher_digest}.zip",
            "sha256": launcher_digest,
            "size": len(launcher_data),
        }
    payload = json.dumps(release, sort_keys=True, separators=(",", ":")).encode("utf-8")
    envelope = json.dumps({
        "payload": base64.b64encode(payload).decode("ascii"),
        "signature": base64.b64encode(key.sign(payload)).decode("ascii"),
    }, indent=2).encode("utf-8") + b"\n"
    decode_manifest(envelope, key.public_key())

    asset_path = out_dir / name
    latest_path = out_dir / "latest.json"
    if latest_path.is_file():
        old = decode_manifest(latest_path.read_bytes(), key.public_key())
        if old["revision"] >= revision and old != release:
            raise ValueError("Publish a revision greater than the current release's revision.")
    atomic_write(asset_path, binary)
    if launcher_data is not None:
        atomic_write(out_dir / release["launcher"]["asset"], launcher_data)
    atomic_write(latest_path, envelope)
    return asset_path, latest_path


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="command", required=True)
    keys = commands.add_parser("generate-key")
    keys.add_argument("--private-key", type=Path, required=True)
    keys.add_argument("--public-key", type=Path, required=True)
    build = commands.add_parser("prepare")
    build.add_argument("--private-key", type=Path, required=True)
    build.add_argument("--version", required=True)
    build.add_argument("--revision", type=int, required=True)
    build.add_argument("--out-dir", type=Path, required=True)
    build.add_argument("--asi", type=Path, default=ROOT / "build" / "win32-release" / "Release" / "ivcoop.asi")
    build.add_argument("--channel", help='omit for the 1.x Proxmox feed; "v2" for GitHub and its mirror')
    build.add_argument("--launcher-zip", type=Path, help="public launcher package offered for self-update")
    build.add_argument("--launcher-revision", type=int)
    build.add_argument("--launcher-version")
    args = parser.parse_args()
    if args.command == "generate-key":
        generate_keys(args.private_key, args.public_key)
        print(args.public_key)
    else:
        asset, manifest = prepare_release(args.asi, args.private_key, args.out_dir, args.version, args.revision,
                                          channel=args.channel, launcher_zip=args.launcher_zip,
                                          launcher_revision=args.launcher_revision,
                                          launcher_version=args.launcher_version)
        print(asset)
        print(manifest)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
