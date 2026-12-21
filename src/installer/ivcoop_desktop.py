"""The standalone Windows entry point for playing IV-COOP."""

from __future__ import annotations

import queue
import sys
import threading
import tkinter as tk
from tkinter import ttk

from ivcoop_installer import Locale
from ivcoop_launcher import main as update_and_play


class LauncherWindow(tk.Tk):
    def __init__(self, args: list[str]) -> None:
        super().__init__()
        self.args = args
        self.text = Locale()
        self.events: queue.SimpleQueue[tuple[str, str]] = queue.SimpleQueue()
        self.updating = False
        self.title(self.text.t("launcher.play"))
        self.resizable(False, False)
        self.protocol("WM_DELETE_WINDOW", self.close_when_idle)

        panel = ttk.Frame(self, padding=20)
        panel.pack(fill="both", expand=True)
        ttk.Label(panel, text=self.text.t("app.title"), font=("Segoe UI", 16, "bold")).pack(anchor="w")
        self.status = ttk.Label(panel, wraplength=420)
        self.status.pack(anchor="w", fill="x", pady=(12, 14))
        self.progress = ttk.Progressbar(panel, mode="indeterminate", length=420)
        self.progress.pack(fill="x")
        self.retry = ttk.Button(panel, text=self.text.t("launcher.retry"), command=self.start)
        self.after(100, self.start)
        self.after(50, self.drain_events)

    def start(self) -> None:
        self.updating = True
        self.retry.pack_forget()
        self.status.configure(text=self.text.t("launcher.status.checking"))
        self.progress.start(10)
        threading.Thread(target=self.update, daemon=True).start()

    def update(self) -> None:
        try:
            status = update_and_play(
                self.args,
                status_cb=lambda message: self.events.put(("status", message)),
                error_cb=lambda message: self.events.put(("error", message)),
            )
        except Exception as exc:
            self.events.put(("error", self.text.t("launcher.error.system", detail=exc)))
            return
        if status == 0:
            self.events.put(("done", ""))

    def drain_events(self) -> None:
        while not self.events.empty():
            event, message = self.events.get_nowait()
            if event == "done":
                self.destroy()
                return
            self.status.configure(text=message)
            if event == "error":
                self.updating = False
                self.progress.stop()
                self.retry.pack(anchor="e", pady=(12, 0))
        self.after(50, self.drain_events)

    def close_when_idle(self) -> None:
        if not self.updating:
            self.destroy()


if __name__ == "__main__":
    args = sys.argv[1:]
    if args[:1] == ["--finish-update"]:  # second half of a self-update (see ivcoop_selfupdate)
        from ivcoop_selfupdate import finish
        raise SystemExit(finish(args[1:]))
    if "--update-only" in args or "--help" in args or "-h" in args:
        raise SystemExit(update_and_play(args))
    LauncherWindow(args).mainloop()
