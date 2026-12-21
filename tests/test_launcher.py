from __future__ import annotations

import hashlib
import io
import json
import sys
import tempfile
import unittest
import urllib.error
from contextlib import nullcontext
from pathlib import Path
from unittest.mock import Mock, patch
from zipfile import ZipFile

from test_installer import _create_mock_gta

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))

import ivcoop_installer as installer  # noqa: E402
import ivcoop_launcher as launcher  # noqa: E402
import ivcoop_dependencies as dependencies  # noqa: E402
import ivcoop_selfupdate as selfupdate  # noqa: E402
import ivcoop_update as updater  # noqa: E402
import publish_update as publisher  # noqa: E402
from ivcoop_installer import uninstall_mod  # noqa: E402


class LauncherTests(unittest.TestCase):
    def setUp(self) -> None:
        root = Path(self.enterContext(tempfile.TemporaryDirectory()))
        self.game = _create_mock_gta(root / "GTA IV")
        self.exe = self.game / "PlayGTAIV.exe"
        self.exe.write_bytes(b"MZ launcher stub")
        self.plugin = self.game / updater.PLUGIN
        self.plugin.parent.mkdir()
        self.fusionfix = self.plugin.parent / "GTAIV.EFLC.FusionFix.asi"
        self.fusionfix.write_bytes(b"FusionFix")
        (self.game / "dinput8.dll").write_bytes(b"Existing loader")
        self.runtime_dir = root / "SysWOW64"
        self.runtime_dir.mkdir()
        for name in dependencies.VC_RUNTIME_DLLS:
            (self.runtime_dir / name).write_bytes(b"Visual C++ x86")
        self.runtime_registered = self.enterContext(patch.object(dependencies, "is_vcredist_x86_installed", return_value=True))
        self.enterContext(patch.object(dependencies, "x86_system_directory", return_value=self.runtime_dir))
        self.enterContext(patch.object(dependencies, "is_x86_dll", side_effect=self._mock_pe))
        self.asi_source = root / "built.asi"
        self.private_key = root / "test-private.pem"
        self.public_key = root / "test-public.pem"
        self.out = root / "feed"
        publisher.generate_keys(self.private_key, self.public_key)
        self.url = "https://updates.example.test/beta/latest.json"
        self.config = root / "update.local.json"
        self.config.write_text(json.dumps({"feed_url": self.url, "public_key": str(self.public_key)}), encoding="utf-8")
        self.files: dict[str, bytes] = {}
        self.fetch = self.enterContext(patch.object(updater, "fetch", side_effect=lambda url, limit: self.files[url.rsplit("/", 1)[-1]]))
        self.enterContext(patch.object(updater, "get_exe_file_version", return_value="1.2.0.59"))
        self.running = self.enterContext(patch.object(updater, "is_gtaiv_running", return_value=False))
        self.enterContext(patch.object(launcher, "is_gtaiv_running", return_value=False))
        self.enterContext(patch.object(launcher, "launch_lock", side_effect=nullcontext))
        self.manifest = installer.load_manifest()
        self.manifest["save_paths"] = []
        self.enterContext(patch.object(launcher, "load_manifest", return_value=self.manifest))
        self.artifacts: dict[str, bytes] = {}
        self.download = self.enterContext(patch.object(installer, "download_file", side_effect=self.download_dependency))

    @staticmethod
    def _mock_pe(path: Path, required_export: bytes | None = None) -> bool:
        binary_types = {b"InitializeASI": b"FusionFix", b"IsUltimateASILoader": b"Existing loader", None: b"Visual C++ x86"}
        return path.is_file() and path.read_bytes() == binary_types[required_export]

    def publish(self, revision: int, binary: bytes, **options) -> str:
        self.asi_source.write_bytes(binary)
        out = options.pop("out", self.out)
        asset, manifest = publisher.prepare_release(self.asi_source, self.private_key, out, f"0.1.{revision}", revision,
                                                    require_build_marker=False, **options)
        self.files[asset.name] = asset.read_bytes()
        self.files[manifest.name] = manifest.read_bytes()
        return asset.name

    def update(self) -> str:
        return updater.update_before_launch(self.game, self.url, self.public_key, ["1.2.0.59"], Mock())

    def download_dependency(self, url: str, path: Path) -> Path:
        path.write_bytes(self.artifacts[url])
        return path

    def add_artifact(self, dep_id: str, data: bytes) -> str:
        dep = next(dep for dep in self.manifest["dependencies"] if dep["id"] == dep_id)
        dep["sha256"] = hashlib.sha256(data).hexdigest()
        self.artifacts[dep["download_url"]] = data
        return dep["download_url"]

    def add_archive(self, dep_id: str, files: dict[str, bytes]) -> str:
        buffer = io.BytesIO()
        with ZipFile(buffer, "w") as archive:
            for name, data in files.items():
                archive.writestr(name, data)
        return self.add_artifact(dep_id, buffer.getvalue())

    def test_publisher_requires_build_marker_for_the_published_version(self) -> None:
        self.asi_source.write_bytes(b"MZ-test-build IVCOOP_BUILD:0.1.5:rev5\0 tail")
        publisher.prepare_release(self.asi_source, self.private_key, self.out, "0.1.5", 5)
        with self.assertRaises(ValueError):  # built as rev 5, published as rev 6: the game would show the wrong version
            publisher.prepare_release(self.asi_source, self.private_key, self.out, "0.1.6", 6)

    def test_clean_install_reuses_bundled_loader_and_validates_runtime_before_opening(self) -> None:
        self.fusionfix.unlink()
        (self.game / "dinput8.dll").unlink()
        self.runtime_registered.return_value = False
        settings = self.plugin.parent / "FusionFix.ini"
        settings.write_bytes(b"custom settings")
        fusion_url = self.add_archive("fusionfix", {
            f"plugins/{self.fusionfix.name}": b"FusionFix", "plugins/FusionFix.ini": b"defaults",
            "dinput8.dll": b"Existing loader",
        })
        runtime_url = self.add_artifact("vcredist_x86", b"Pinned Microsoft installer fixture")
        self.publish(1, b"MZ signed update")

        def run_runtime(path, arguments):
            self.fetch.assert_not_called()
            self.assertEqual(path.read_bytes(), b"Pinned Microsoft installer fixture")
            self.assertEqual(arguments, ["/install", "/quiet", "/norestart"])
            self.runtime_registered.return_value = True
            return 0

        def launch(game, command):
            self.assertTrue(self.runtime_registered())
            self.assertTrue(self.fusionfix.is_file())
            self.assertEqual(self.plugin.read_bytes(), b"MZ signed update")

        args = ["--config", str(self.config), "--game-dir", str(self.game)]
        with patch.object(launcher, "run_runtime_installer", side_effect=run_runtime) as runtime, \
                patch.object(launcher, "launch_game", side_effect=launch) as start:
            self.assertEqual(launcher.main(args), 0)
            runtime.assert_called_once()
            start.assert_called_once()
            self.assertEqual(launcher.main([*args, "--update-only"]), 0)
        self.assertEqual([call.args[0] for call in self.download.call_args_list], [fusion_url, runtime_url])
        uninstall_mod(self.game, skip_process_check=True)
        self.assertFalse(self.fusionfix.exists())
        self.assertFalse((self.game / "dinput8.dll").exists())
        self.assertEqual(settings.read_bytes(), b"custom settings")

    def test_downloads_standalone_loader_when_fusionfix_is_already_present(self) -> None:
        (self.game / "dinput8.dll").unlink()
        self.add_archive("ultimate_asi_loader", {"dinput8.dll": b"Existing loader"})
        self.publish(1, b"MZ signed update")
        self.assertEqual(launcher.main(["--config", str(self.config), "--game-dir", str(self.game), "--update-only"]), 0)
        self.download.assert_called_once()
        self.assertEqual((self.game / "dinput8.dll").read_bytes(), b"Existing loader")

    def test_dependency_checksum_failure_leaves_game_untouched(self) -> None:
        (self.game / "dinput8.dll").unlink()
        url = self.add_archive("ultimate_asi_loader", {"dinput8.dll": b"Existing loader"})
        self.artifacts[url] = b"modified download"
        errors = []
        with patch.object(launcher, "launch_game") as start:
            self.assertEqual(launcher.main(["--config", str(self.config), "--game-dir", str(self.game)],
                                           error_cb=errors.append), 1)
        start.assert_not_called()
        self.fetch.assert_not_called()
        self.assertFalse((self.game / "dinput8.dll").exists())
        self.assertIn("Ultimate ASI Loader", errors[0])

    def test_runtime_installer_success_still_requires_registry_and_dll_validation(self) -> None:
        self.runtime_registered.return_value = False
        self.add_artifact("vcredist_x86", b"Pinned Microsoft installer fixture")
        with patch.object(launcher, "run_runtime_installer", return_value=0) as runtime, \
                patch.object(launcher, "launch_game") as start:
            self.assertEqual(launcher.main(["--config", str(self.config), "--game-dir", str(self.game)], error_cb=Mock()), 1)
        runtime.assert_called_once()
        start.assert_not_called()
        self.fetch.assert_not_called()

    def test_updates_before_opening_game_and_skips_unchanged_download(self) -> None:
        self.plugin.write_bytes(b"MZ existing plugin")
        self.publish(1, b"MZ signed update")

        def launch(game, command):
            self.assertEqual(game, self.game)
            self.assertEqual(command, [str(self.exe), "-windowed"])
            self.assertEqual(self.plugin.read_bytes(), b"MZ signed update")

        with patch.object(launcher, "launch_game", side_effect=launch) as start:
            result = launcher.main(["--config", str(self.config), "--", str(self.exe), "-windowed"])
        self.assertEqual(result, 0)
        start.assert_called_once()
        self.assertEqual((self.game / "dinput8.dll").read_bytes(), b"Existing loader")
        self.assertEqual((self.plugin.parent / "GTAIV.EFLC.FusionFix.asi").read_bytes(), b"FusionFix")

        self.fetch.reset_mock()
        self.assertEqual(self.update(), "0.1.1")
        self.fetch.assert_called_once_with(self.url, updater.MAX_MANIFEST_BYTES)

    def test_saves_are_backed_up_before_launch_and_failure_blocks_the_game(self) -> None:
        self.plugin.write_bytes(b"MZ existing plugin")
        self.publish(1, b"MZ signed update")
        saves = self.game.parent / "savegames"
        saves.mkdir()
        (saves / "SGTA40001").write_bytes(b"save")
        self.manifest["save_paths"] = [str(saves)]
        backups = self.game.parent / "session_backups"
        real_snapshot = launcher.snapshot_saves

        def snapshot_and_check(manifest):
            return real_snapshot(manifest, root=backups)

        with patch.object(launcher, "snapshot_saves", side_effect=snapshot_and_check), \
                patch.object(launcher, "launch_game") as start:
            self.assertEqual(launcher.main(["--config", str(self.config), "--game-dir", str(self.game)]), 0)
        start.assert_called_once()
        copies = list(backups.glob("*/savegames/SGTA40001"))
        self.assertEqual(len(copies), 1)
        self.assertEqual(copies[0].read_bytes(), b"save")

        errors = []
        with patch.object(launcher, "snapshot_saves", side_effect=PermissionError("denied")), \
                patch.object(launcher, "launch_game") as start:
            self.assertEqual(launcher.main(["--config", str(self.config), "--game-dir", str(self.game)],
                                           error_cb=errors.append), 1)
        start.assert_not_called()  # rule 6: no backup, no co-op session
        self.assertEqual(len(errors), 1)

    def test_integrity_failure_preserves_plugin_and_blocks_launch(self) -> None:
        self.plugin.write_bytes(b"MZ existing plugin")
        asset = self.publish(1, b"MZ good")
        self.files[asset] = b"MZ different"
        with patch.object(launcher, "launch_game") as start:
            result = launcher.main(["--config", str(self.config), "--game-dir", str(self.game)])
        self.assertEqual(result, 1)
        start.assert_not_called()
        self.assertEqual(self.plugin.read_bytes(), b"MZ existing plugin")

    def test_missing_dependencies_block_download_and_launch(self) -> None:
        self.fusionfix.unlink()
        (self.game / "dinput8.dll").write_bytes(b"Unrelated x86 proxy")
        self.runtime_registered.return_value = False
        errors: list[str] = []
        with patch.object(launcher, "launch_game") as start:
            result = launcher.main(["--config", str(self.config), "--game-dir", str(self.game), "--lang", "en-US"],
                                   error_cb=errors.append)
        self.assertEqual(result, 1)
        self.fetch.assert_not_called()
        start.assert_not_called()
        self.assertEqual(len(errors), 1)
        for name in ("GTA IV FusionFix", "Ultimate ASI Loader x86", "Visual C++ Redistributable v14 x86"):
            self.assertIn(name, errors[0])

    def test_duplicate_loaders_and_invalid_runtime_block_launch(self) -> None:
        (self.game / "winmm.dll").write_bytes(b"Existing loader")
        (self.game / "msvcp140_2.dll").write_bytes(b"Wrong architecture")
        errors: list[str] = []
        with patch.object(launcher, "launch_game") as start:
            result = launcher.main(["--config", str(self.config), "--game-dir", str(self.game), "--lang", "en-US"],
                                   error_cb=errors.append)
        self.assertEqual(result, 1)
        self.fetch.assert_not_called()
        start.assert_not_called()
        self.assertIn("dinput8.dll, winmm.dll", errors[0])
        self.assertIn("msvcp140_2.dll", errors[0])

    def test_rejects_old_and_unverified_manifests(self) -> None:
        self.publish(1, b"MZ version one")
        previous = self.files["latest.json"]
        self.publish(2, b"MZ version two")
        latest = json.loads(self.files["latest.json"])
        self.update()

        self.files["latest.json"] = previous
        with self.assertRaisesRegex(updater.UpdateError, "launcher.error.revision"):
            self.update()

        latest["payload"] = json.loads(previous)["payload"]
        self.files["latest.json"] = json.dumps(latest).encode()
        with self.assertRaisesRegex(updater.UpdateError, "launcher.error.signature"):
            self.update()
        self.assertEqual(self.plugin.read_bytes(), b"MZ version two")

    def test_replacement_failure_restores_record_and_leaves_old_plugin(self) -> None:
        self.publish(1, b"MZ version one")
        self.update()
        record = self.game / updater.BACKUP_DIR_NAME / updater.BACKUP_MANIFEST_NAME
        old_record = record.read_bytes()
        self.publish(2, b"MZ version two")
        atomic_write = updater.atomic_write

        def write(path, data):
            if path == self.plugin:
                raise OSError("Update replacement failed")
            atomic_write(path, data)

        with patch.object(updater, "atomic_write", side_effect=write), self.assertRaises(OSError):
            self.update()
        self.assertEqual(record.read_bytes(), old_record)
        self.assertEqual(self.plugin.read_bytes(), b"MZ version one")
        self.assertEqual(self.update(), "0.1.2")

    def test_game_running_blocks_check_and_download(self) -> None:
        self.running.return_value = True
        with self.assertRaisesRegex(updater.UpdateError, "installer.status.game_running"):
            self.update()
        self.fetch.assert_not_called()

    def test_uninstall_restores_original_after_multiple_updates(self) -> None:
        self.plugin.write_bytes(b"MZ original local plugin")
        self.publish(1, b"MZ version one")
        self.update()
        self.publish(2, b"MZ version two")
        self.update()
        uninstall_mod(self.game, skip_process_check=True)
        self.assertEqual(self.plugin.read_bytes(), b"MZ original local plugin")

    # ---- Launcher 2.0: several feeds, relay settings for the .asi, channels, self-update package ----

    def test_reads_v2_settings_and_still_accepts_1x_config(self) -> None:
        legacy = launcher.read_settings(self.config)
        self.assertEqual(legacy.feeds, [(self.url, None)])
        self.assertIsNone(legacy.relay)
        (self.config.parent / "ca.crt").write_text("ca")
        self.config.write_text(json.dumps({
            "feeds": [{"url": self.url}, {"url": "https://mirror.example.test/v2/latest.json", "ca_cert": "ca.crt"}],
            "public_key": str(self.public_key), "relay": "relay.example.test:7788",
        }), encoding="utf-8")
        settings = launcher.read_settings(self.config)
        self.assertEqual([url for url, _ in settings.feeds], [self.url, "https://mirror.example.test/v2/latest.json"])
        self.assertEqual(settings.feeds[1][1], (self.config.parent / "ca.crt").resolve())
        self.assertEqual(settings.relay, "relay.example.test:7788")

    def test_falls_back_to_the_mirror_when_the_first_feed_fails(self) -> None:
        self.publish(1, b"MZ mirrored")
        mirror = "https://mirror.example.test/v2/latest.json"

        def fetch(url, limit):
            if url.startswith("https://updates.example.test/"):
                raise urllib.error.URLError("offline")
            return self.files[url.rsplit("/", 1)[-1]]

        self.fetch.side_effect = fetch
        fetched = updater.fetch_from_feeds([(self.url, None), (mirror, None)], self.public_key, Mock())
        self.assertEqual(fetched.feed, mirror)
        self.assertEqual(updater.apply_release(self.game, fetched, ["1.2.0.59"], Mock()), "0.1.1")
        self.assertEqual(self.plugin.read_bytes(), b"MZ mirrored")
        # With every feed down, the last network error is reported.
        self.fetch.side_effect = lambda url, limit: (_ for _ in ()).throw(urllib.error.URLError("down"))
        with self.assertRaises(urllib.error.URLError):
            updater.fetch_from_feeds([(self.url, None), (mirror, None)], self.public_key, Mock())

    def test_launcher_writes_relay_settings_for_the_plugin_only_on_change(self) -> None:
        self.publish(1, b"MZ public build")
        settings_file = self.game / updater.LAUNCHER_SETTINGS
        updater.update_before_launch(self.game, self.url, self.public_key, ["1.2.0.59"], Mock(),
                                     relay="relay.example.test:7788", launcher_revision=2)
        self.assertEqual(settings_file.read_text(), "launcher=2\nrelay=relay.example.test:7788\n")
        stamp = settings_file.stat().st_mtime_ns
        updater.update_before_launch(self.game, self.url, self.public_key, ["1.2.0.59"], Mock(),
                                     relay="relay.example.test:7788", launcher_revision=2)
        self.assertEqual(settings_file.stat().st_mtime_ns, stamp)
        updater.update_before_launch(self.game, self.url, self.public_key, ["1.2.0.59"], Mock(), launcher_revision=2)
        self.assertEqual(settings_file.read_text(), "launcher=2\n")
        with self.assertRaisesRegex(updater.UpdateError, "launcher.error.config"):
            updater.update_before_launch(self.game, self.url, self.public_key, ["1.2.0.59"], Mock(),
                                         relay="bad host\nrelay=x", launcher_revision=2)
        uninstall_mod(self.game, skip_process_check=True)
        self.assertFalse(settings_file.exists())

    def test_switching_channel_accepts_the_same_revision_built_differently(self) -> None:
        self.publish(3, b"MZ proxmox build with relay")
        self.update()
        v2 = self.out.parent / "v2"
        self.publish(3, b"MZ public build", out=v2, channel="v2")
        self.assertEqual(self.update(), "0.1.3")
        self.assertEqual(self.plugin.read_bytes(), b"MZ public build")
        # Inside one channel, reusing a revision for different content is still refused.
        self.publish(3, b"MZ tampered", out=v2.parent / "v2-other", channel="v2")
        with self.assertRaisesRegex(updater.UpdateError, "launcher.error.revision"):
            self.update()
        # Going back down a revision on the other channel is refused too.
        self.publish(2, b"MZ old proxmox", out=self.out.parent / "old")
        with self.assertRaisesRegex(updater.UpdateError, "launcher.error.revision"):
            self.update()

    def test_manifest_carries_a_verified_launcher_package(self) -> None:
        package = self.out.parent / "launcher.zip"
        with ZipFile(package, "w") as archive:
            archive.writestr("IV-COOP/IV-COOP.exe", b"MZ new launcher")
        self.publish(4, b"MZ plugin", channel="v2", launcher_zip=package, launcher_revision=3, launcher_version="2.1")
        release = updater.decode_manifest(self.files["latest.json"], updater.load_public_key(self.public_key))
        self.assertEqual(release["launcher"]["revision"], 3)
        self.assertEqual(selfupdate.wanted(release, 2), release["launcher"])
        self.assertIsNone(selfupdate.wanted(release, 3))
        self.assertTrue((self.out / release["launcher"]["asset"]).is_file())

        launcher_dir = self.out.parent / "IV-COOP"
        launcher_dir.mkdir()
        data = package.read_bytes()
        staged = selfupdate.stage(release["launcher"], self.url, lambda url, limit: data, launcher_dir, Mock())
        self.assertEqual((staged / "IV-COOP.exe").read_bytes(), b"MZ new launcher")
        with self.assertRaisesRegex(selfupdate.SelfUpdateError, "launcher.error.launcher_artifact"):
            selfupdate.stage(release["launcher"], self.url, lambda url, limit: data + b"x", launcher_dir, Mock())


class SelfUpdateTests(unittest.TestCase):
    def setUp(self) -> None:
        self.root = Path(self.enterContext(tempfile.TemporaryDirectory()))

    @staticmethod
    def zip_of(files: dict[str, bytes]) -> bytes:
        buffer = io.BytesIO()
        with ZipFile(buffer, "w") as archive:
            for name, data in files.items():
                archive.writestr(name, data)
        return buffer.getvalue()

    def test_refuses_paths_outside_the_package(self) -> None:
        for bad in ("../evil.exe", "IV-COOP/../../evil.exe", "/abs/IV-COOP.exe", "other/IV-COOP.exe"):
            data = self.zip_of({"IV-COOP/IV-COOP.exe": b"MZ", bad: b"x"})
            with self.assertRaises(selfupdate.SelfUpdateError, msg=bad):
                selfupdate.extract_package(data, self.root / "staging")
        with self.assertRaises(selfupdate.SelfUpdateError):  # no executable
            selfupdate.extract_package(self.zip_of({"IV-COOP/readme.txt": b"x"}), self.root / "staging")

    def test_copy_keeps_local_config_and_trusted_key(self) -> None:
        source = selfupdate.extract_package(self.zip_of({
            "IV-COOP/IV-COOP.exe": b"MZ new", "IV-COOP/_internal/lib.dll": b"new lib",
            "IV-COOP/update.local.json": b"{public}", "IV-COOP/release-public.pem": b"other key",
        }), self.root / "staging")
        target = self.root / "install"
        (target / "_internal").mkdir(parents=True)
        (target / "IV-COOP.exe").write_bytes(b"MZ old")
        (target / "update.local.json").write_bytes(b"{private relay}")
        (target / "release-public.pem").write_bytes(b"trusted key")
        selfupdate.copy_package(source, target)
        self.assertEqual((target / "IV-COOP.exe").read_bytes(), b"MZ new")
        self.assertEqual((target / "_internal" / "lib.dll").read_bytes(), b"new lib")
        self.assertEqual((target / "update.local.json").read_bytes(), b"{private relay}")
        self.assertEqual((target / "release-public.pem").read_bytes(), b"trusted key")

