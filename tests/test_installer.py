from __future__ import annotations

import hashlib
import json
import sys
import tempfile
import unittest
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "src" / "installer"))

import ivcoop_installer as inst  # noqa: E402


def _make_zip(path: Path, files: dict[str, bytes]) -> str:
    with zipfile.ZipFile(path, "w") as zf:
        for name, data in files.items():
            zf.writestr(name, data)
    return hashlib.sha256(path.read_bytes()).hexdigest().lower()


def _create_mock_gta(base: Path, version: str = "1.2.0.59") -> Path:
    (base / "TLAD").mkdir(parents=True)
    (base / "TBoGT").mkdir(parents=True)
    (base / "GTAIV.exe").write_bytes(b"MZ_MOCK")
    (base / "GTAIV.exe.version").write_text(version, encoding="utf-8")
    (base / "binkw32.dll").write_bytes(b"ORIGINAL_BINK")
    return base


class InstallerTests(unittest.TestCase):
    def _build_cache_and_manifest(self, cache_dir: Path) -> dict:
        ff_zip = cache_dir / "GTAIV.EFLC.FusionFix.zip"
        ff_sha = _make_zip(ff_zip, {
            "dinput8.dll": b"FUSIONFIX_ASI_LOADER",
            "plugins/GTAIV.EFLC.FusionFix.asi": b"FUSIONFIX_ASI",
        })
        ual_zip = cache_dir / "Ultimate-ASI-Loader-NoPDB.zip"
        ual_sha = _make_zip(ual_zip, {"dinput8.dll": b"SEPARATE_UAL"})
        mod_zip = cache_dir / "ivcoop-test.zip"
        mod_sha = _make_zip(mod_zip, {"plugins/ivcoop.asi": b"IVCOOP_ASI"})

        return {
            "schema_version": 1,
            "mod_version": "0.1.0-test",
            "supported_game_versions": ["1.2.0.59"],
            "dependencies": [
                {
                    "id": "fusionfix",
                    "name": "FusionFix",
                    "required": True,
                    "source_type": "github_release",
                    "asset_name": "GTAIV.EFLC.FusionFix.zip",
                    "sha256": ff_sha,
                    "install_mode": "extract_root",
                },
                {
                    "id": "ultimate_asi_loader",
                    "name": "Ultimate ASI Loader",
                    "required": True,
                    "skip_if_file_exists": ["dinput8.dll", "version.dll", "winmm.dll"],
                    "source_type": "github_release",
                    "asset_name": "Ultimate-ASI-Loader-NoPDB.zip",
                    "sha256": ual_sha,
                    "install_mode": "extract_single",
                    "target_file": "dinput8.dll",
                },
                {
                    "id": "ivcoop",
                    "name": "IV-COOP",
                    "required": True,
                    "source_type": "local_or_release",
                    "asset_name": "ivcoop-test.zip",
                    "sha256": mod_sha,
                    "install_mode": "extract_root",
                    "creates_dirs": ["plugins", "coop/skins", "coop/voices", "data/ivcoop"],
                },
            ],
            "conflict_rules": [
                {
                    "id": "legacy_lct",
                    "patterns": ["plugins/coopnet.asi"],
                    "severity": "error",
                    "reason_key": "installer.conflict.legacy_lct",
                },
                {
                    "id": "duplicate_asi_loader",
                    "mutually_exclusive": ["dinput8.dll", "dsound.dll", "xlive.dll"],
                    "severity": "error",
                    "reason_key": "installer.conflict.duplicate_loader",
                },
            ],
            "save_paths": [],
        }

    def test_clean_install_deduplicates_asi_loader_and_uninstalls(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            t = Path(tmp)
            game = _create_mock_gta(t / "gta")
            cache = t / "cache"
            cache.mkdir()
            manifest = self._build_cache_and_manifest(cache)

            res = inst.install_or_update(game, manifest=manifest, offline_cache=cache, skip_vcredist=True, skip_process_check=True)
            self.assertTrue(any("Skipped ultimate_asi_loader" in a for a in res["actions"]))
            self.assertEqual((game / "dinput8.dll").read_bytes(), b"FUSIONFIX_ASI_LOADER")
            self.assertTrue((game / "plugins" / "GTAIV.EFLC.FusionFix.asi").is_file())
            self.assertTrue((game / "plugins" / "ivcoop.asi").is_file())
            self.assertTrue((game / "coop" / "skins").is_dir())
            self.assertTrue((game / "coop" / "voices").is_dir())

            # Uninstall restores clean vanilla state
            u = inst.uninstall_mod(game, skip_process_check=True)
            self.assertTrue(u["saves_preserved"])
            self.assertFalse((game / "dinput8.dll").exists())
            self.assertFalse((game / "plugins" / "ivcoop.asi").exists())
            self.assertTrue((game / "GTAIV.exe").is_file())

    def test_sha256_mismatch_rejected(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            t = Path(tmp)
            game = _create_mock_gta(t / "gta")
            cache = t / "cache"
            cache.mkdir()
            manifest = self._build_cache_and_manifest(cache)
            manifest["dependencies"][0]["sha256"] = "0" * 64

            with self.assertRaises(ValueError):
                inst.install_or_update(game, manifest=manifest, offline_cache=cache, skip_vcredist=True, skip_process_check=True)
            self.assertFalse((game / "dinput8.dll").exists())

    def test_conflict_detection_quarantine_and_restore(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            t = Path(tmp)
            game = _create_mock_gta(t / "gta")
            (game / "plugins").mkdir()
            (game / "plugins" / "coopnet.asi").write_bytes(b"OLD_LCT")
            (game / "dinput8.dll").write_bytes(b"USER_DINPUT8")
            (game / "dsound.dll").write_bytes(b"CONFLICT_DSOUND")

            cache = t / "cache"
            cache.mkdir()
            manifest = self._build_cache_and_manifest(cache)

            # Without resolve_conflicts -> fails safely
            with self.assertRaises(RuntimeError):
                inst.install_or_update(game, manifest=manifest, offline_cache=cache, resolve_conflicts=False, skip_vcredist=True, skip_process_check=True)

            # With resolve_conflicts -> quarantines old LCT & dsound.dll, keeps backup of dinput8.dll
            res = inst.install_or_update(game, manifest=manifest, offline_cache=cache, resolve_conflicts=True, skip_vcredist=True, skip_process_check=True)
            self.assertIn("plugins/coopnet.asi", res["quarantined"])
            self.assertIn("dsound.dll", res["quarantined"])
            self.assertFalse((game / "plugins" / "coopnet.asi").exists())

            # Uninstall restores user's original files exactly
            inst.uninstall_mod(game, skip_process_check=True)
            self.assertEqual((game / "plugins" / "coopnet.asi").read_bytes(), b"OLD_LCT")
            self.assertEqual((game / "dinput8.dll").read_bytes(), b"USER_DINPUT8")
            self.assertEqual((game / "dsound.dll").read_bytes(), b"CONFLICT_DSOUND")

    def test_unsupported_version_rejected(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            t = Path(tmp)
            game = _create_mock_gta(t / "gta", version="1.0.7.0")
            cache = t / "cache"
            cache.mkdir()
            manifest = self._build_cache_and_manifest(cache)
            with self.assertRaises(RuntimeError):
                inst.install_or_update(game, manifest=manifest, offline_cache=cache, skip_vcredist=True, skip_process_check=True)

    def test_zip_slip_rejected(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            t = Path(tmp)
            game = _create_mock_gta(t / "gta")
            bad_zip = t / "bad.zip"
            _make_zip(bad_zip, {"../escaped.dll": b"EVIL"})
            backup_manifest = {"overwritten_files": [], "created_files": [], "quarantined_files": []}
            with self.assertRaises(ValueError):
                inst.safe_extract_zip(bad_zip, game, backup_manifest)
            self.assertFalse((t / "escaped.dll").exists())



class SessionSaveBackupTests(unittest.TestCase):
    def test_snapshot_copies_saves_and_keeps_the_newest(self) -> None:
        from datetime import datetime
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            saves = root / "savegames"
            saves.mkdir()
            (saves / "SGTA40001").write_bytes(b"v1")
            backups = root / "backups"
            manifest = {"save_paths": [str(saves), str(root / "missing")]}
            first = inst.snapshot_saves(manifest, root=backups, keep=2, now=datetime(2026, 1, 1, 10, 0, 0))
            self.assertEqual((first / "savegames" / "SGTA40001").read_bytes(), b"v1")
            (saves / "SGTA40001").write_bytes(b"v2")
            inst.snapshot_saves(manifest, root=backups, keep=2, now=datetime(2026, 1, 1, 11, 0, 0))
            same_second = inst.snapshot_saves(manifest, root=backups, keep=2, now=datetime(2026, 1, 1, 11, 0, 0))
            self.assertTrue(same_second.name.endswith("-1"))  # never overwrites a snapshot
            kept = sorted(p.name for p in backups.iterdir())
            self.assertEqual(len(kept), 2)
            self.assertNotIn("20260101-100000", kept)  # oldest pruned
            self.assertIsNone(inst.snapshot_saves({"save_paths": [str(root / "missing")]}, root=backups))

if __name__ == "__main__":
    unittest.main()
