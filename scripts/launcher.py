#!/usr/bin/env python3
"""The DDR Ultramix launcher: play the game, install its downloadable songs,
or build it, from one window.

    launch-desktop.cmd                     (Windows: double-click it)
    sh launch-desktop.sh                   (Linux)
    py -3 scripts/launcher.py              (either, from a terminal)

It shows whether the game is built, whether its files are in place and how
many downloadable song packs are installed, and offers:

  Play                          starts build/Release/ddr_ultramix_recomp.exe
                                (build/ddr_ultramix_recomp on Linux) and closes
  Install downloadable songs    opens scripts/install_dlc.py's window
  Build the game / Build again  runs build-desktop.cmd in its own console
                                (Linux: says to run sh build-desktop.sh)

The status is read again whenever the installer or the build finishes.
Nothing here changes the game or its settings by itself.
"""

import os
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
WINDOWS = os.name == "nt"
EXE = (ROOT / "build" / "Release" / "ddr_ultramix_recomp.exe" if WINDOWS
       else ROOT / "build" / "ddr_ultramix_recomp")

sys.path.insert(0, str(Path(__file__).resolve().parent))
import install_dlc  # noqa: E402  (the E: drive and the installed packs)


def status():
    """(built, files found, packs, songs), read fresh."""
    drive = install_dlc.e_drive()
    files = (drive / "default.xbe").is_file()
    packs = install_dlc.installed_packs(install_dlc.content_dir(drive))
    songs = sum(len(install_dlc.pack_songs(p)) for p in packs)
    return EXE.is_file(), files, drive, len(packs), songs


def gui_python():
    """The Python to run the other windows with: pythonw on Windows, so no
    console opens beside them."""
    exe = Path(sys.executable)
    if WINDOWS and exe.name.lower() == "python.exe" and (exe.parent / "pythonw.exe").is_file():
        return str(exe.parent / "pythonw.exe")
    return sys.executable


def main():
    import tkinter as tk
    from tkinter import messagebox, ttk

    root = tk.Tk()
    root.title("DDR Ultramix")
    root.resizable(False, False)
    pad = {"padx": 14, "pady": 3}

    ttk.Label(root, text="Dance Dance Revolution Ultramix",
              font=("TkDefaultFont", 14, "bold")).grid(row=0, column=0, columnspan=2,
                                                       sticky="w", padx=14, pady=(14, 8))
    rows = {}
    for i, name in enumerate(("Game", "Game files", "Downloadable songs")):
        ttk.Label(root, text=name + ":").grid(row=1 + i, column=0, sticky="nw", **pad)
        rows[name] = ttk.Label(root, wraplength=420, justify="left")
        rows[name].grid(row=1 + i, column=1, sticky="w", **pad)

    buttons = ttk.Frame(root)
    buttons.grid(row=4, column=0, columnspan=2, sticky="ew", padx=10, pady=(12, 14))
    play_btn = ttk.Button(buttons, text="Play", width=14)
    dlc_btn = ttk.Button(buttons, text="Install downloadable songs...")
    build_btn = ttk.Button(buttons, text="Build the game")
    close_btn = ttk.Button(buttons, text="Close", command=root.destroy)
    for i, b in enumerate((play_btn, dlc_btn, build_btn, close_btn)):
        b.grid(row=0, column=i, padx=4)

    busy = {"proc": None}

    def refresh():
        built, files, drive, packs, songs = status()
        rows["Game"].config(text="built" if built else
                            "not built yet: press Build the game (it needs your disc image in rom/)")
        rows["Game files"].config(text=f"found in {drive}" if files else
                                  "not in place yet: building puts them in game/, or the game "
                                  "asks for your disc image or game folder when it first starts")
        rows["Downloadable songs"].config(
            text=(f"{packs} pack(s) installed, {songs} song(s)" if packs else "none installed")
            + ("" if files else " (install them after the game files are in place)"))
        idle = busy["proc"] is None
        play_btn.config(state="normal" if built and idle else "disabled")
        dlc_btn.config(state="normal" if files and idle else "disabled")
        build_btn.config(text="Build again" if built else "Build the game",
                         state="normal" if idle else "disabled")
        (play_btn if built else build_btn).focus_set()

    def wait_for(proc):
        busy["proc"] = proc
        refresh()

        def poll():
            if proc.poll() is None:
                root.after(500, poll)
            else:
                busy["proc"] = None
                refresh()
        root.after(500, poll)

    def play():
        flags = 0x00000008 if WINDOWS else 0          # DETACHED_PROCESS
        try:
            subprocess.Popen([str(EXE)], cwd=str(EXE.parent), creationflags=flags,
                             stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL,
                             stderr=subprocess.DEVNULL, close_fds=True)
        except OSError as e:
            messagebox.showerror("DDR Ultramix", f"Could not start the game:\n{e}")
            return
        root.destroy()

    def install_songs():
        try:
            wait_for(subprocess.Popen([gui_python(), str(ROOT / "scripts" / "install_dlc.py")],
                                      cwd=str(ROOT)))
        except OSError as e:
            messagebox.showerror("DDR Ultramix", f"Could not open the installer:\n{e}")

    def build():
        if not WINDOWS:
            messagebox.showinfo("DDR Ultramix", "Run this in a terminal in the game's folder:\n\n"
                                                "    sh build-desktop.sh")
            return
        try:
            wait_for(subprocess.Popen(["cmd", "/c", str(ROOT / "build-desktop.cmd")], cwd=str(ROOT),
                                      creationflags=subprocess.CREATE_NEW_CONSOLE))
        except OSError as e:
            messagebox.showerror("DDR Ultramix", f"Could not start the build:\n{e}")

    play_btn.config(command=play)
    dlc_btn.config(command=install_songs)
    build_btn.config(command=build)
    root.bind("<Return>", lambda _e: (play() if busy["proc"] is None and EXE.is_file() else None))
    root.bind("<Escape>", lambda _e: root.destroy())
    refresh()
    root.mainloop()


if __name__ == "__main__":
    main()
