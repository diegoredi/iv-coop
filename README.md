# IV-COOP — Story Co-op for GTA IV (Base + TLAD + TBoGT)

*English · [Português](README.pt-BR.md)*

Open-source mod to play the story mode of **Grand Theft Auto IV: The Complete Edition (`1.2.0.59`)** cooperatively (**2 to 4 players**), including **The Lost and Damned (TLAD)** and **The Ballad of Gay Tony (TBoGT)**. It aims for feature parity with [`Karimov-Akbar/sa-coop`](https://github.com/Karimov-Akbar/sa-coop) and ships an **automatic installer** with **FusionFix**, **Ultimate ASI Loader** (no duplicates) and **Visual C++ x86**.

## Current status

The ENet transport, invite code, handshake and basic synchronization have been exercised in loopback with up to four participants. `ivcoop.asi` hooks the GTA IV Complete Edition 1.2.0.59 script tick and loads alongside FusionFix. The relay has already connected two players in game. Full validation of movement, vehicle boarding and the Phase 2 features is still pending. [Current state and latest checks](HANDOFF.md) (in Portuguese)

### Components
- **C++20 Feature-Sliced Design architecture (`src/`)** + **`CMakeLists.txt` / `CMakePresets.json` (Win32 x86)**:
  - `src/common/` — shared types, binary protocol (`ByteWriter`/`ByteReader`), **Invite Code** (Crockford Base32 + CRC-16), i18n, crash breadcrumb report.
  - `src/net/` — ENet UDP, LAN discovery and `SnapshotBuffer` with interpolation and bounded extrapolation.
  - `src/game/` — `EpisodeGuard` (`0=IV`, `1=TLAD`, `2=TBoGT`), RAGE bridge, and script-tick and native-lookup signatures for CE `1.2.0.59`.
  - `src/features/` — 10 isolated slices (`session`, `player_sync`, `vehicle_sync`, `world_sync`, `mission_sync`, `cutscene_sync`, `activities`, `skins`, `animations`, `comms`).
  - `src/ui/`, `src/client/`, `src/server/` — F9 menu drawn with the game's own text, `plugins/ivcoop.asi` and a single-port UDP relay. Beta builds include the relay and offer a direct connection as a fallback. [Relay setup](docs/RELAY.md)
- **Manifests (`data/`)**: `episodes/{iv,tlad,tbogt}.json`, `cutscenes/{schema,default_fallback}.json`, `protocol/packets.json`, `locales/{pt-BR,en-US}.json` and `installer/dependencies.json`.
- **Automatic installer (`src/installer/`)** — CLI + Tkinter GUI (`launch_installer.bat`):
  - Detects GTA IV through Steam (`libraryfolders.vdf`), the Rockstar Games Launcher and the Windows Registry (read-only).
  - Official downloads verified with **SHA-256** (or an offline cache), `dinput8.dll` de-duplication after FusionFix, `VC++ x86` check, conflict detection/quarantine (`coopnet.asi`, duplicate loaders, legacy `ScriptHook`), reversible backup (`ivcoop_backup/`) and uninstall that keeps saves.
- **Tooling (`tools/`)**: `fsd_check.py`, `sco_analyzer/sco_inspector.py`, `package_release.py` and `check_env.ps1`.
- **Automated tests (`tests/`)** — serialization, interpolation, ENet integration with 2–4 players, version/episode rejection, late join and seats. The Python suite covers the installer and repository integrity.

## Phase 1 manual test

1. On each machine, use the Win32 build of `ivcoop.asi` as `plugins/ivcoop.asi` with Ultimate ASI Loader and load the same episode in GTA IV CE `1.2.0.59`.
2. On the host, open **F9**, press **1** to create the session, wait for the relay confirmation and press **5** to copy the code. On the partner's PC, copy the code to the clipboard, open **F9** and press **2**. On a LAN, F9 shows the host and how many players are in. If there is more than one compatible session, press **8** to pick one by name or address and **3** to join the one shown. After disconnecting, **F9 → 7** rejoins the last session that accepted you, while it stays open. If the host recreates the session, use the new invite. The default session port is UDP `7788` and discovery uses UDP `7789`.
3. Check the player list and the remote characters walking, running, turning and stopping. After a far respawn or a long pause in updates, check that the replica resumes at the new position without replaying old ones. If one machine pauses the game, check on resume that stale positions were dropped and vehicle entries and exits stay consistent. To test vehicles, one player drives a `TAXI` or `TAXI2`. Another player walks up to the replica, uses **F9 → 6** to take a free seat and gets out with the normal game control. Check boarding and exiting on both screens. Use **F9 → 4** to disconnect and check that the remote characters are removed.
4. Ask the driver to abandon the taxi while the passenger is still on board. Check that the vehicle stops at the same position for the host and the passenger, and that the passenger can get out. Repeat with the driver disconnecting while the host stays in the session. In another test, disconnect with **F9 → 4** while riding as a passenger of a replica and check that the player gets out before it disappears. Repeat in IV, TLAD and TBoGT, including an attempt across different episodes to check that the handshake is rejected.
5. With three players, let one drive and have the other two try to take the same seat at almost the same time. Check that the host keeps one passenger in that seat and that the other can board a free one. To test late join, leave a passenger in the stopped taxi with no driver and check that whoever joins the session later sees the vehicle and its occupant.

Through the relay, players use the relay server's UDP port `7788` without forwarding ports on their own routers. To choose the address announced in a direct session over a VPN or another interface, use `IVCOOP_IPV4`. `IVCOOP_LANG=pt-BR` selects Portuguese and `IVCOOP_NAME` sets your name in the session.

## Update before starting GTA IV

Open `IV-COOP.exe` from the separate launcher package to play. It identifies the GTA IV version and downloads missing dependencies from their official sources, verified with SHA-256. If FusionFix already installs the x86 Ultimate ASI Loader, the launcher reuses that copy. Windows may ask permission to install Visual C++ x86 or to write to the game folder. After checking the dependencies, the launcher updates `plugins/ivcoop.asi` when needed and starts GTA IV through the official Steam or Rockstar flow. If there is a conflict or an install fails, it shows the reason and does not start the game.

[HTTPS update server and Steam Play button setup](docs/AUTOUPDATE.md)

## Useful commands
```powershell
# Check the environment and inspect GTA IV (read-only)
powershell -ExecutionPolicy Bypass -File tools\check_env.ps1

# Check FSD rules and run the unit tests
python -m pip install -r src/installer/requirements-launcher.txt
python tools\fsd_check.py
python -m unittest discover -s tests -v

# Visual Studio 2022 Build Tools with C++ x86 and CMake 3.24+
cmake --preset win32-release
cmake --build --preset win32-release
ctest --preset win32-release

# Open the graphical installer (GUI)
src\installer\launch_installer.bat

# Run the installer in inspect / dry-run mode (changes no files)
python src\installer\ivcoop_installer.py --inspect
python src\installer\ivcoop_installer.py --dry-run

# Build a clean release package (no third-party binaries)
python tools\package_release.py --version 0.1.0-dev
```

## Master prompt & agents
Most project documents are in Portuguese.
- [`HANDOFF.md`](./HANDOFF.md) — current state, the last step done by an AI agent and open items (every agent reads it before and updates it after each task).
- [`MASTER_PROMPT.md`](./MASTER_PROMPT.md) — full specification and roadmap (Phases 0 to 6).
- [`AGENTS.md`](./AGENTS.md) — global workspace rules.
- [`docs/FEATURE_PARITY_MATRIX.md`](./docs/FEATURE_PARITY_MATRIX.md) — full `sa-coop` → `iv-coop` parity.
- [`agents/`](./agents/) — 8 specialist agents + [`antigravity_definitions.json`](./agents/antigravity_definitions.json).
- [`.agents/skills/gtaiv-coop-dev/SKILL.md`](./.agents/skills/gtaiv-coop-dev/SKILL.md) — Antigravity workflow skill.

## Contributing
Contributions are welcome: see [`CONTRIBUTING.md`](CONTRIBUTING.md). In-game test reports with the `ivcoop.log` from both PCs help a lot. Issues and pull requests in English or Portuguese are fine.

## License
Released under the [MIT License](LICENSE).

*IV-COOP is a fan project, not affiliated with Rockstar Games or Take-Two Interactive. Grand Theft Auto IV is a trademark of its respective owners; you need a legitimate copy of the game. This repository contains no game files and no third-party binaries.*
