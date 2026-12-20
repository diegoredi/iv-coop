from __future__ import annotations

import json
import re
import struct
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
sys.path.insert(0, str(ROOT / "tools" / "sco_analyzer"))

import fsd_check  # noqa: E402
import package_release  # noqa: E402
import sco_inspector  # noqa: E402


class RepoIntegrityTests(unittest.TestCase):
    def test_repo_passes_fsd_check(self) -> None:
        errors = fsd_check.check_repo(ROOT)
        self.assertEqual(errors, [], f"FSD violations found: {errors}")

    def test_fsd_check_catches_cross_slice_and_hardcoded_offset(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            fake = Path(tmp)
            bad_a = fake / "src" / "features" / "alpha" / "a.cpp"
            bad_b = fake / "src" / "game" / "hook.cpp"
            bad_a.parent.mkdir(parents=True)
            bad_b.parent.mkdir(parents=True)
            bad_a.write_text('#include "features/beta/b.hpp"\n', encoding="utf-8")
            bad_b.write_text('#include "ui/overlay.hpp"\nuintptr_t p = 0x00DEADBEEF;\n', encoding="utf-8")
            errors = fsd_check.check_repo(fake)
            self.assertTrue(any("cross-slice" in e for e in errors))
            self.assertTrue(any("upward include" in e for e in errors))
            self.assertTrue(any("hardcoded address" in e for e in errors))

    def test_i18n_key_parity_ptbr_and_enus(self) -> None:
        pt = json.loads((ROOT / "data" / "locales" / "pt-BR.json").read_text(encoding="utf-8"))
        en = json.loads((ROOT / "data" / "locales" / "en-US.json").read_text(encoding="utf-8"))
        self.assertEqual(set(pt.keys()), set(en.keys()), "pt-BR and en-US locale keys must match exactly")

    def test_protocol_json_matches_cpp_enum(self) -> None:
        proto = json.loads((ROOT / "data" / "protocol" / "packets.json").read_text(encoding="utf-8"))
        hpp = (ROOT / "src" / "common" / "protocol" / "packet_types.hpp").read_text(encoding="utf-8")
        cpp_entries = {name: int(val) for name, val in re.findall(r"(\w+)\s*=\s*(\d+)", hpp)}
        for pkt in proto["packets"]:
            self.assertIn(pkt["name"], cpp_entries, f"Missing {pkt['name']} in packet_types.hpp")
            self.assertEqual(cpp_entries[pkt["name"]], pkt["id"], f"ID mismatch for {pkt['name']}")

    def test_episode_manifests_valid(self) -> None:
        expected = {"iv.json": 0, "tlad.json": 1, "tbogt.json": 2}
        for filename, ep_id in expected.items():
            data = json.loads((ROOT / "data" / "episodes" / filename).read_text(encoding="utf-8"))
            self.assertEqual(data["episode_id"], ep_id)
            self.assertGreater(len(data["weapons"]), 5)
            self.assertGreater(len(data["activities"]), 5)

    def test_sco_inspector_plain_headers(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            t = Path(tmp)
            img = t / "plain.img"
            img.write_bytes(struct.pack("<5I", sco_inspector.IMG_V3_MAGIC, 3, 42, 1024, 16))
            info = sco_inspector.inspect_img_header(img)
            self.assertEqual(info["format"], "RAGE_IMG_V3_PLAIN")
            self.assertEqual(info["entry_count"], 42)

            sco = t / "main.sco"
            sco.write_bytes(b"SCR\x00" + struct.pack("<3I", 256, 10, 4))
            sinfo = sco_inspector.inspect_sco_header(sco)
            self.assertTrue(sinfo["valid"])
            self.assertEqual(sinfo["code_size_bytes"], 256)

    def test_release_packager_builds_clean_bundle(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            out = Path(tmp)
            archive = package_release.build_release(ROOT, "0.1.0-test", out)
            self.assertTrue(archive.is_file())
            manifest = out / "ivcoop-0.1.0-test.manifest.json"
            self.assertTrue(manifest.is_file())
            mdata = json.loads(manifest.read_text(encoding="utf-8"))
            self.assertEqual(len(mdata["sha256"]), 64)


if __name__ == "__main__":
    unittest.main()
