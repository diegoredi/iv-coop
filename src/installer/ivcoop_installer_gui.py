#!/usr/bin/env python3
"""Minimal Tkinter GUI wrapper for the IV-COOP Automatic Installer."""

from __future__ import annotations

import subprocess
import sys
import threading
import tkinter as tk
from pathlib import Path
from tkinter import filedialog, messagebox, ttk

from ivcoop_installer import (
    Locale,
    detect_gtaiv_installs,
    inspect_game_dir,
    install_or_update,
    load_manifest,
    uninstall_mod,
)


class InstallerApp(tk.Tk):
    def __init__(self) -> None:
        super().__init__()
        self.lang_var = tk.StringVar(value="pt-BR")
        self.loc = Locale(self.lang_var.get())
        self.manifest = load_manifest()
        self.game_dir_var = tk.StringVar()
        self.status_var = tk.StringVar(value=self.loc.t("installer.status.ready"))
        self.resolve_conflicts_var = tk.BooleanVar(value=True)

        self.title(self.loc.t("installer.title"))
        self.geometry("620x340")
        self.resizable(False, False)
        self._build_ui()
        self._auto_detect()

    def _build_ui(self) -> None:
        pad = {"padx": 12, "pady": 6}
        top = ttk.Frame(self)
        top.pack(fill="x", **pad)
        ttk.Label(top, text=self.loc.t("installer.game_dir")).pack(side="left")
        ttk.Combobox(top, textvariable=self.lang_var, values=["pt-BR", "en-US"], width=8, state="readonly").pack(side="right")

        row = ttk.Frame(self)
        row.pack(fill="x", **pad)
        ttk.Entry(row, textvariable=self.game_dir_var).pack(side="left", fill="x", expand=True)
        ttk.Button(row, text="...", width=4, command=self._browse).pack(side="left", padx=(6, 0))
        ttk.Button(row, text=self.loc.t("installer.detect"), command=self._auto_detect).pack(side="left", padx=(6, 0))

        self.info_text = tk.Text(self, height=7, state="disabled", wrap="word")
        self.info_text.pack(fill="x", **pad)

        ttk.Checkbutton(
            self,
            text="Mover mods conflitantes para backup (ivcoop_backup/quarantine)",
            variable=self.resolve_conflicts_var,
        ).pack(anchor="w", padx=12)

        self.progress = ttk.Progressbar(self, mode="determinate", maximum=100)
        self.progress.pack(fill="x", **pad)
        ttk.Label(self, textvariable=self.status_var).pack(anchor="w", padx=12)

        btns = ttk.Frame(self)
        btns.pack(fill="x", **pad)
        ttk.Button(btns, text=self.loc.t("installer.install"), command=lambda: self._run_async(self._do_install)).pack(side="left")
        ttk.Button(btns, text=self.loc.t("installer.uninstall"), command=lambda: self._run_async(self._do_uninstall)).pack(side="left", padx=8)
        ttk.Button(btns, text=self.loc.t("launcher.play"), command=self._play).pack(side="left")

    def _play(self) -> None:
        command = [sys.executable, str(Path(__file__).with_name("ivcoop_launcher.py")), "--lang", self.lang_var.get(), "--show-errors"]
        if self.game_dir_var.get().strip():
            command.extend(["--game-dir", self.game_dir_var.get().strip()])
        subprocess.Popen(command)

    def _set_info(self, text: str) -> None:
        self.info_text.configure(state="normal")
        self.info_text.delete("1.0", "end")
        self.info_text.insert("1.0", text)
        self.info_text.configure(state="disabled")

    def _browse(self) -> None:
        chosen = filedialog.askdirectory(title=self.loc.t("installer.game_dir"))
        if chosen:
            self.game_dir_var.set(chosen)
            self._refresh_report()

    def _auto_detect(self) -> None:
        found = detect_gtaiv_installs()
        if found:
            self.game_dir_var.set(str(found[0]))
        self._refresh_report()

    def _refresh_report(self) -> None:
        raw = self.game_dir_var.get().strip()
        if not raw:
            self._set_info("GTA IV not detected automatically. Select the folder containing GTAIV.exe.")
            return
        rep = inspect_game_dir(Path(raw), self.manifest)
        lines = [
            f"GTAIV.exe: {'OK' if rep.exe_found else 'MISSING'} | Versão: {rep.exe_version or 'N/A'} | Suportada: {rep.version_supported}",
            f"DLCs: TLAD={'OK' if rep.has_tlad else 'NO'}, TBoGT={'OK' if rep.has_tbogt else 'NO'}",
            f"FusionFix: {'OK' if rep.fusionfix_present else 'Será instalado'} | ASI Loaders: {', '.join(rep.asi_loaders_present) or 'Nenhum'}",
            f"VC++ x86: {'OK' if rep.vcredist_x86_installed else 'Será instalado'} | Conflitos: {len(rep.conflicts)}",
        ]
        for c in rep.conflicts:
            lines.append(f"  [{c.severity.upper()}] {self.loc.t(c.reason_key)}: {', '.join(c.files)}")
        self._set_info("\n".join(lines))

    def _run_async(self, fn) -> None:
        threading.Thread(target=fn, daemon=True).start()

    def _do_install(self) -> None:
        try:
            install_or_update(
                Path(self.game_dir_var.get()),
                manifest=self.manifest,
                resolve_conflicts=self.resolve_conflicts_var.get(),
                progress_cb=lambda msg, pct: self.after(0, lambda: (self.status_var.set(msg), self.progress.configure(value=pct))),
            )
            self.after(0, lambda: (self._refresh_report(), messagebox.showinfo("IV-COOP", self.loc.t("installer.status.done"))))
        except Exception as exc:  # noqa: BLE001
            self.after(0, lambda: messagebox.showerror("IV-COOP", str(exc)))

    def _do_uninstall(self) -> None:
        try:
            uninstall_mod(Path(self.game_dir_var.get()))
            self.after(0, lambda: (self._refresh_report(), messagebox.showinfo("IV-COOP", self.loc.t("installer.status.uninstalled"))))
        except Exception as exc:  # noqa: BLE001
            self.after(0, lambda: messagebox.showerror("IV-COOP", str(exc)))


if __name__ == "__main__":
    InstallerApp().mainloop()
