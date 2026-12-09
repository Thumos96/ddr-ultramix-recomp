#!/usr/bin/env python3
"""Install DDR Ultramix's downloadable songs from your own DLC disc image.

    py -3 scripts/install_dlc.py                (a window: choose the disc, Install)
    py -3 scripts/install_dlc.py --iso "path/to/DDRU1 & DSU1 DLC Installer.iso"
    py -3 scripts/install_dlc.py --resign       (after adding or changing a console backup)
    py -3 scripts/install_dlc.py --list         (what is installed, and whether it is signed)

Double-clicking scripts/install_dlc.pyw opens the same window without a
console.

The preservation "DDRU1 & DSU1 DLC Installer" disc holds the Xbox Live song
packs for Dance Dance Revolution Ultramix in the console's own layout,
content/$c/4b4e0019<offer>/. On an Xbox its installer copies them to
E:\\TDATA\\4b4e0019\\$c\\ and signs each pack's ContentMeta.xbx for that console.
This does the same for the recompiled game:

  1. reads the disc image with recompose's tools.xiso (nothing is unpacked
     except the DDR Ultramix packs; Dancing Stage Unleashed's are skipped)
  2. copies each pack into the game's E: drive -- game/TDATA/4b4e0019/$c/,
     or the hdd_dir setting's folder when one is set
  3. signs each ContentMeta.xbx with the console the game runs as: its HDD
     key, from the console backup recompose finds (xboxbackup/ beside the
     game folder, console_dir, or console/ in the per-user folder), else the
     made-up console's key of all zeros

The game checks a pack before it lists its songs (XAPI, from the title's own
code): bytes 0-19 of ContentMeta.xbx must be

    HMAC-SHA1(K, file[0x14 : header size])     header size at 0x18
    K = HMAC-SHA1(HDD key, title ID as 4 little-endian bytes)

and a pack that fails is skipped without a word. A pack installed with one
key and played with another is skipped the same way: run --resign (the
window's "Sign again") after adding a console backup, or removing one.

Nothing is downloaded, nothing is written inside recompose or rom/, and the
packs stay in game/ (or hdd_dir), which git ignores. Use your own copy of
the disc.
"""

import argparse
import hashlib
import hmac
import os
import struct
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
TITLE_ID = 0x4B4E0019
TITLE_DIR = "4b4e0019"
WINDOWS = os.name == "nt"


class InstallError(Exception):
    pass


def fail(text):
    raise InstallError(text)


# Where the steps report: print on the command line, the window's log in it.
say = print


# ---------------------------------------------------------------- settings

def settings_file():
    """The game's settings file, as recompose names it (recomp_settings_path)."""
    env = os.environ.get("RECOMP_DISPLAY_CONFIG")
    if env:
        return Path(env)
    if WINDOWS:
        base = os.environ.get("APPDATA")
    elif sys.platform == "darwin":
        base = str(Path.home() / "Library" / "Application Support")
    else:
        base = os.environ.get("XDG_CONFIG_HOME") or str(Path.home() / ".config")
    return Path(base) / "xboxrecomp" / "titles" / f"{TITLE_ID:08X}.conf" if base else None


def setting(env_name, key):
    """The environment variable, else the settings file's `key = value`."""
    v = os.environ.get(env_name)
    if v:
        return v
    path = settings_file()
    if path and path.is_file():
        for line in path.read_text(encoding="utf-8", errors="replace").splitlines():
            line = line.strip()
            if line.startswith("#") or "=" not in line:
                continue
            k, _, val = line.partition("=")
            if k.strip() == key:
                return val.strip().strip('"')
    return None


def user_dir():
    """recompose's per-user folder (recomp_config_user_dir)."""
    if WINDOWS:
        base = os.environ.get("LOCALAPPDATA")
        return Path(base) / "xboxrecomp" if base else None
    if sys.platform == "darwin":
        return Path.home() / "Library" / "Application Support" / "xboxrecomp"
    base = os.environ.get("XDG_DATA_HOME") or str(Path.home() / ".local" / "share")
    return Path(base) / "xboxrecomp"


def e_drive():
    """The game's E: drive: hdd_dir when set, else the game folder -- the
    repository's game/, or the one the game's first start made beside the
    executable (build/Release/game) when only that one exists."""
    v = setting("RECOMP_HDD_DIR", "hdd_dir")
    if v:
        return Path(v)
    for d in (ROOT / "game", ROOT / "build" / "Release" / "game", ROOT / "build" / "game"):
        if (d / "default.xbe").is_file():
            return d
    return ROOT / "game"


# ------------------------------------------------------------ the HDD key

def parse_key(text):
    hexd = "".join(c for c in text if c in "0123456789abcdefABCDEF")
    return bytes.fromhex(hexd) if len(hexd) == 32 else None


def key_from_file(path, name=None):
    """A 32-hex-digit key, alone or as `name = ...` (keys.ini, hd_key.txt)."""
    if not path.is_file():
        return None
    for line in path.read_text(encoding="utf-8", errors="replace").splitlines():
        if name:
            k, sep, v = line.partition("=")
            if not sep or k.strip() != name:
                continue
            line = v
        key = parse_key(line)
        if key:
            return key
    return None


def console_dir():
    """The console backup recompose would use (xbox_console_id.c find_dir):
    a folder holding a 256-byte eeprom.bin, or None for the made-up console."""
    v = setting("RECOMP_CONSOLE_DIR", "console_dir")
    if v:
        if v.lower() in ("off", "0"):
            return None
        cands = [Path(v)]
    else:
        cands = [ROOT / "xboxbackup"]
        if user_dir():
            cands.append(user_dir() / "console")
    for d in cands:
        eeprom = d / "eeprom.bin"
        if eeprom.is_file() and eeprom.stat().st_size == 256:
            return d
    return None


def hd_key(explicit):
    """The key the game runs with, and where it came from."""
    if explicit:
        key = parse_key(explicit)
        if not key:
            fail("--hd-key needs 32 hex digits")
        return key, "--hd-key"
    d = console_dir()
    if not d:
        return bytes(16), "the made-up console (no console backup found): all zeros"
    env = os.environ.get("RECOMP_XBOX_HD_KEY")
    if env and parse_key(env):
        return parse_key(env), "RECOMP_XBOX_HD_KEY"
    if user_dir():
        key = key_from_file(user_dir() / "keys.ini", "hd_key")
        if key:
            return key, f"keys.ini ({user_dir()})"
    key = key_from_file(d / "hddinfo.txt", "XboxHDKey")
    if key:
        return key, f"{d / 'hddinfo.txt'}"
    key = key_from_file(d / "hd_key.txt")
    if key:
        return key, f"{d / 'hd_key.txt'}"
    say(f"  warning: the console backup in {d} has no HDD key (hddinfo.txt or hd_key.txt);\n"
        "  the game then runs with zeros, so the packs are signed with zeros")
    return bytes(16), "zeros (the console backup has no HDD key)"


# ---------------------------------------------------------------- signing

def signature(meta, key):
    hsize = struct.unpack_from("<I", meta, 0x18)[0]
    title = struct.unpack_from("<I", meta, 0x24)[0]
    k = hmac.new(key, struct.pack("<I", title), hashlib.sha1).digest()
    return hmac.new(k, bytes(meta[0x14:hsize]), hashlib.sha1).digest()


def check_meta(meta, where):
    if len(meta) < 0x88 or meta[0x14:0x18] != b"XCSF":
        fail(f"{where} is not a ContentMeta.xbx (no XCSF header)")
    hsize = struct.unpack_from("<I", meta, 0x18)[0]
    if not 0x88 <= hsize <= len(meta):
        fail(f"{where}: header size 0x{hsize:X} does not fit the file")


def sign_pack(pack, key):
    """Sign pack/ContentMeta.xbx in place. True when it changed."""
    path = pack / "ContentMeta.xbx"
    meta = bytearray(path.read_bytes())
    check_meta(meta, path)
    sig = signature(meta, key)
    if meta[:20] == sig:
        return False
    meta[:20] = sig
    path.write_bytes(meta)
    return True


def pack_songs(pack):
    return sorted(p.name for p in pack.iterdir() if p.is_dir())


def installed_packs(content):
    return sorted(p for p in content.iterdir()
                  if p.is_dir() and (p / "ContentMeta.xbx").is_file()) if content.is_dir() else []


def pack_signed(pack, key):
    meta = pack.joinpath("ContentMeta.xbx").read_bytes()
    return meta[:20] == signature(meta, key)


def content_dir(drive):
    return Path(drive) / "TDATA" / TITLE_DIR / "$c"


# ------------------------------------------------------------------ steps

def find_recompose(explicit):
    rc = Path(explicit or os.environ.get("RECOMPOSE_DIR") or ROOT / "recompose").resolve()
    if not (rc / "tools" / "xiso" / "xdvdfs.py").is_file():
        fail(f"recompose was not found at {rc} (its tools.xiso reads the disc image). "
             "Pass --recompose or set RECOMPOSE_DIR.")
    return rc


def install(iso, recompose, content, key, force, progress=None):
    """Copy and sign the disc's DDR Ultramix packs. progress(done, total) is
    called as files are copied. Returns the number of packs copied."""
    if str(recompose) not in sys.path:
        sys.path.insert(0, str(recompose))
    from tools.xiso.xdvdfs import Xiso, XisoError

    try:
        disc = Xiso(str(iso))
    except (OSError, XisoError) as e:
        fail(f"could not read {iso} as an Xbox disc image: {e}")
    copied = 0
    with disc:
        try:
            offers = [e for e in disc.listdir("content/$c") if e.is_dir]
        except XisoError:
            fail(f"{Path(iso).name} has no content/$c folder: not the DDR Ultramix DLC installer disc")
        ours = [e for e in offers if e.name.lower().startswith(TITLE_DIR)]
        if not ours:
            fail(f"{Path(iso).name} holds no packs for this game, the first DDR Ultramix "
                 f"(content/$c/{TITLE_DIR}...). It needs the \"DDRU1 & DSU1 DLC Installer\" disc.")

        # What will be copied, so the progress is in bytes of the whole job.
        jobs = []
        for offer in sorted(ours, key=lambda e: e.name.lower()):
            src = f"content/$c/{offer.name}"
            meta_entry = disc.find("ContentMeta.xbx", src)
            if not meta_entry:
                say(f"  {offer.name}: no ContentMeta.xbx on the disc; skipped")
                continue
            meta = bytearray(disc.read(meta_entry))
            check_meta(meta, f"{src}/ContentMeta.xbx")
            title = struct.unpack_from("<I", meta, 0x24)[0]
            if title != TITLE_ID:
                say(f"  {offer.name}: for title {title:08X}, not DDR Ultramix; skipped")
                continue
            dest = content / offer.name.lower()
            if dest.exists() and not force:
                changed = sign_pack(dest, key)
                say(f"  {offer.name}: already installed{' (signed again)' if changed else ''}")
                continue
            files = [(dirpath, entry) for dirpath, entry in disc.walk(src)
                     if entry.name.lower() != "thumbs.db"]   # Windows' thumbnail cache
            jobs.append((offer, src, dest, files))

        total = sum(entry.size for _, _, _, files in jobs for _, entry in files)
        done = 0
        if progress:
            progress(0, total)
        for offer, src, dest, files in jobs:
            for dirpath, entry in files:
                rel = dirpath[len(src):].strip("/")
                disc.extract(entry, str(dest / rel / entry.name))
                done += entry.size
                if progress:
                    progress(done, total)
            sign_pack(dest, key)
            copied += 1
            say(f"  {offer.name}: {len(files)} files, songs {' '.join(pack_songs(dest))}")
    return copied


def resign(content, key):
    for pack in installed_packs(content):
        changed = sign_pack(pack, key)
        say(f"  {pack.name}: {'signed' if changed else 'already signed for this key'}")


# ---------------------------------------------------------------- the window

def gui():
    import queue
    import threading
    import tkinter as tk
    from tkinter import filedialog, messagebox, ttk

    global say
    events = queue.Queue()

    def to_log(*parts, **_):
        events.put(("log", " ".join(str(p) for p in parts)))

    say = to_log

    root = tk.Tk()
    root.title("DDR Ultramix - install downloadable songs")
    root.minsize(640, 520)
    pad = {"padx": 10, "pady": 4}

    try:
        key, key_source = hd_key(None)
    except InstallError as e:
        messagebox.showerror("DDR Ultramix", str(e))
        return

    ttk.Label(root, wraplength=620, justify="left", text=(
        "Choose your copy of the DLC installer disc image (\"DDRU1 & DSU1 DLC Installer\"). "
        "Its DDR Ultramix song packs are copied to the game's E: drive and signed for the "
        "console the game runs as, so the songs appear in the game's song lists from its "
        "next start.")).grid(row=0, column=0, columnspan=3, sticky="w", **pad)

    iso_var = tk.StringVar()
    drive_var = tk.StringVar(value=str(e_drive()))

    ttk.Label(root, text="Disc image").grid(row=1, column=0, sticky="w", **pad)
    ttk.Entry(root, textvariable=iso_var).grid(row=1, column=1, sticky="ew", **pad)

    def pick_iso():
        p = filedialog.askopenfilename(
            parent=root, title="Choose the DLC installer disc image",
            filetypes=[("Xbox disc images", "*.iso *.xiso"), ("All files", "*.*")])
        if p:
            iso_var.set(p)

    ttk.Button(root, text="Browse...", command=pick_iso).grid(row=1, column=2, **pad)

    ttk.Label(root, text="Game folder (E: drive)").grid(row=2, column=0, sticky="w", **pad)
    ttk.Entry(root, textvariable=drive_var).grid(row=2, column=1, sticky="ew", **pad)

    def pick_drive():
        p = filedialog.askdirectory(parent=root, title="Choose the game folder (the one with default.xbe)",
                                    initialdir=drive_var.get() or str(ROOT))
        if p:
            drive_var.set(p)
            refresh()

    ttk.Button(root, text="Browse...", command=pick_drive).grid(row=2, column=2, **pad)

    ttk.Label(root, text="Signed for").grid(row=3, column=0, sticky="w", **pad)
    ttk.Label(root, text=key_source, wraplength=480, justify="left").grid(
        row=3, column=1, columnspan=2, sticky="w", **pad)

    buttons = ttk.Frame(root)
    buttons.grid(row=4, column=0, columnspan=3, sticky="ew", **pad)
    install_btn = ttk.Button(buttons, text="Install")
    install_btn.pack(side="left")
    resign_btn = ttk.Button(buttons, text="Sign again")
    resign_btn.pack(side="left", padx=8)
    bar = ttk.Progressbar(buttons, mode="determinate", maximum=1000)
    bar.pack(side="left", fill="x", expand=True, padx=8)

    ttk.Label(root, text="Installed packs").grid(row=5, column=0, columnspan=3, sticky="w", **pad)
    table = ttk.Treeview(root, columns=("songs", "state"), height=6)
    table.heading("#0", text="Pack")
    table.heading("songs", text="Songs")
    table.heading("state", text="Signed for this console")
    table.column("#0", width=170, stretch=False)
    table.column("songs", width=280)
    table.column("state", width=150, stretch=False)
    table.grid(row=6, column=0, columnspan=3, sticky="nsew", **pad)

    log = tk.Text(root, height=8, wrap="word", state="disabled", font="TkDefaultFont")
    log.grid(row=7, column=0, columnspan=3, sticky="nsew", **pad)

    ttk.Button(root, text="Close", command=root.destroy).grid(row=8, column=2, sticky="e", **pad)
    root.columnconfigure(1, weight=1)
    root.rowconfigure(6, weight=1)
    root.rowconfigure(7, weight=1)

    def write(text):
        log.configure(state="normal")
        log.insert("end", text + "\n")
        log.see("end")
        log.configure(state="disabled")

    def refresh():
        table.delete(*table.get_children())
        content = content_dir(drive_var.get())
        for pack in installed_packs(content):
            try:
                state = "yes" if pack_signed(pack, key) else "no (Sign again)"
            except (OSError, struct.error):
                state = "unreadable"
            table.insert("", "end", text=pack.name,
                         values=(" ".join(pack_songs(pack)), state))

    def busy(on):
        for b in (install_btn, resign_btn):
            b.configure(state="disabled" if on else "normal")

    def run(job):
        busy(True)

        def work():
            try:
                job()
                events.put(("ok", None))
            except InstallError as e:
                events.put(("error", str(e)))
            except Exception as e:          # an unexpected failure: shown, not lost
                events.put(("error", f"{type(e).__name__}: {e}"))

        threading.Thread(target=work, daemon=True).start()

    def drive_ok():
        drive = Path(drive_var.get())
        if not drive.is_dir():
            messagebox.showerror("DDR Ultramix", f"{drive} is not a folder.", parent=root)
            return None
        if not (drive / "default.xbe").is_file() and not (drive / "TDATA").is_dir():
            if not messagebox.askyesno(
                    "DDR Ultramix",
                    f"{drive} has no default.xbe, so it does not look like the game folder.\n\n"
                    "Install there anyway?", parent=root):
                return None
        return drive

    def do_install():
        iso = Path(iso_var.get())
        if not iso.is_file():
            messagebox.showerror("DDR Ultramix", "Choose the disc image first.", parent=root)
            return
        drive = drive_ok()
        if not drive:
            return
        try:
            recompose = find_recompose(None)
        except InstallError as e:
            messagebox.showerror("DDR Ultramix", str(e), parent=root)
            return
        write(f"Installing from {iso.name} to {drive}")

        def job():
            n = install(iso, recompose, content_dir(drive), key, False,
                        progress=lambda d, t: events.put(("progress", (d, t))))
            events.put(("log", f"{n} pack(s) copied. The songs are in the game's song lists "
                               "from its next start."))

        run(job)

    def do_resign():
        drive = drive_ok()
        if not drive:
            return
        write(f"Signing the packs in {drive} again")
        run(lambda: resign(content_dir(drive), key))

    install_btn.configure(command=do_install)
    resign_btn.configure(command=do_resign)

    def poll():
        try:
            while True:
                kind, data = events.get_nowait()
                if kind == "log":
                    write(data)
                elif kind == "progress":
                    d, t = data
                    bar["value"] = 1000 * d / t if t else 1000
                elif kind == "ok":
                    busy(False)
                    bar["value"] = 1000
                    refresh()
                elif kind == "error":
                    busy(False)
                    refresh()
                    write("error: " + data)
                    messagebox.showerror("DDR Ultramix", data, parent=root)
        except queue.Empty:
            pass
        root.after(100, poll)

    write(f"Signed for: {key_source}")
    refresh()
    poll()
    root.mainloop()


# ------------------------------------------------------------ command line

def main():
    if len(sys.argv) == 1:
        gui()
        return
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--iso", help="the DLC installer disc image")
    ap.add_argument("--resign", action="store_true",
                    help="sign the installed packs again (after adding or removing a console backup)")
    ap.add_argument("--list", action="store_true", help="list the installed packs and whether each is signed")
    ap.add_argument("--force", action="store_true", help="copy packs that are already installed again")
    ap.add_argument("--hd-key", help="sign with this HDD key (32 hex digits) instead of the one found")
    ap.add_argument("--recompose", help="another recompose checkout (default: recompose/, which scripts/build.py fetches)")
    args = ap.parse_args()
    if not (args.iso or args.resign or args.list):
        ap.error("give --iso, --resign or --list (or nothing, for the window)")

    try:
        drive = e_drive()
        content = content_dir(drive)
        key, source = hd_key(args.hd_key)
        print(f"E: drive   {drive}")
        print(f"HDD key    {source}")

        if args.iso:
            iso = Path(args.iso)
            if not iso.is_file():
                fail(f"{iso} was not found")
            if not (drive / "default.xbe").is_file() and not setting("RECOMP_HDD_DIR", "hdd_dir"):
                fail(f"{drive} has no default.xbe: run scripts/build.py first, so the game is in place")
            print(f"disc image {iso}\n")
            install(iso, find_recompose(args.recompose), content, key, args.force)
        elif args.resign:
            print()
            resign(content, key)

        packs = installed_packs(content)
        print(f"\n{len(packs)} pack(s) in {content}")
        for pack in packs:
            ok = pack_signed(pack, key)
            print(f"  {pack.name}  {'signed for this console' if ok else 'NOT signed for this console (--resign)'}"
                  f"  {' '.join(pack_songs(pack))}")
        if args.iso and packs:
            print("\nThe songs are in the game's song lists from its next start.")
    except InstallError as e:
        print(f"\nerror: {e}", file=sys.stderr, flush=True)
        sys.exit(1)


if __name__ == "__main__":
    main()
