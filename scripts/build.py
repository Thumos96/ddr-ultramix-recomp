#!/usr/bin/env python3
"""Build the DDR Ultramix executable from your own disc image, in one step.

    py -3 scripts/build.py                  (Windows; or double-click build-desktop.cmd)
    python3 scripts/build.py                (Linux; or sh build-desktop.sh)

    --iso PATH        the disc image (default: rom/game.iso, else the one .iso in rom/)
    --recompose PATH  another recompose checkout (default: recompose/, fetched the
                      first time; or RECOMPOSE_DIR)

What it does, each step skipped when its result is already there and current:

  1. checks the tools: Python with capstone, CMake, a compiler, Git. The
     first time it also fetches recompose into recompose/ (scripts/
     get_recompose.py: the public repository at a fixed commit, the
     libraries it builds with, and this game's patch to it, about 50 MB to
     download), and applies the patch again whenever it has changed
  2. checks the disc: its default.xbe must be the one this project was made
     from (SHA-1 below), so a different disc or region stops here
  3. extracts the disc into game/ (recompose's tools.xiso)
  4. names the statically linked XDK functions (XbSymbolDatabase, built
     once into build/xbsdb)
  5. recompiles the XBE to C (recompose's scripts/recompile.py)
  6. configures and builds with CMake: build/Release/ddr_ultramix_recomp.exe
     (Windows) or build/ddr_ultramix_recomp (Linux). The Vulkan renderer
     needs Microsoft's DXC in recompose/third_party/dxc; when it is not
     there this asks whether to fetch it (scripts/get_dxc.py: the official
     release, checked against its SHA-256), and without it builds Direct3D 11
     only.

    --vulkan          fetch DXC if it is missing, without asking
    --msvc            Windows: build with Microsoft's compiler even when Visual
                      Studio's own Clang is installed (it is used when it is
                      there: the recompiled game runs about a fifth faster)
    --no-vulkan       neither ask nor fetch; build without Vulkan if DXC is missing

Nothing else is downloaded, and nothing is written inside rom/ or, once
it is fetched and patched, recompose/ (but DXC, into its git-ignored
third_party/dxc). recompose/ is ignored by this repository's git.
Everything derived from the disc stays in game/ and build/, which git ignores.
"""

import argparse
import glob
import hashlib
import os
import shutil
import subprocess
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
TITLE = "DDR Ultramix"
TITLE_ID = "4B4E0019"
# default.xbe of Dance Dance Revolution Ultramix (USA), the image this project
# (its seeds, entry point and notes) was made from.
XBE_SHA1 = "1d6c5255031f9eb9fe8e83fe67020f4ed9d47db7"
# recompose commits this title needs (branch ddr-ultramix-fixes); without them
# it builds, but shows a black screen, no dancers and a controller pop-up.
RECOMPOSE_FIXES = {
    "9e10817": "black screen (screen-space w of +-inf)",
    "aed79ce": "\"reconnect the controller\" in Options (XInputGetDeviceDescription)",
    "fba4626": "missing dancers (program reloaded after its start)",
}
WINDOWS = os.name == "nt"
EXE = (ROOT / "build" / "Release" / "ddr_ultramix_recomp.exe" if WINDOWS
       else ROOT / "build" / "ddr_ultramix_recomp")


def step(n, text):
    print(f"\n=== {n}/6  {text}", flush=True)


def fail(text):
    print(f"\nerror: {text}", file=sys.stderr, flush=True)
    sys.exit(1)


def run(argv, cwd=None):
    print("  $ " + " ".join(f'"{a}"' if " " in str(a) else str(a) for a in argv), flush=True)
    r = subprocess.run([str(a) for a in argv], cwd=str(cwd) if cwd else None)
    if r.returncode != 0:
        fail(f"{Path(str(argv[0])).name} exited with {r.returncode} (see the output above)")


def sha1(path):
    h = hashlib.sha1()
    with open(path, "rb") as f:
        for block in iter(lambda: f.read(1 << 20), b""):
            h.update(block)
    return h.hexdigest()


def find_vs():
    """The newest Visual Studio (or Build Tools) with the C++ tools, or None."""
    vswhere = Path(os.environ.get("ProgramFiles(x86)", r"C:\Program Files (x86)"),
                   "Microsoft Visual Studio", "Installer", "vswhere.exe")
    if not vswhere.is_file():
        return None
    r = subprocess.run([str(vswhere), "-latest", "-products", "*", "-requires",
                        "Microsoft.VisualStudio.Component.VC.Tools.x86.x64",
                        "-property", "installationPath"], capture_output=True, text=True)
    return Path(r.stdout.strip().splitlines()[0]) if r.returncode == 0 and r.stdout.strip() else None


def find_cmake():
    """CMake on PATH, else the one Visual Studio (or its Build Tools) bundles."""
    found = shutil.which("cmake")
    if found or not WINDOWS:
        return found
    vs = find_vs()
    bundled = vs and vs / "Common7/IDE/CommonExtensions/Microsoft/CMake/CMake/bin/cmake.exe"
    return str(bundled) if bundled and bundled.is_file() else None


def has_clang_cl():
    """Whether Visual Studio has Clang and the MSBuild toolset that runs it: the
    components "C++ Clang Compiler for Windows" and "MSBuild support for LLVM
    (clang-cl) toolset"."""
    vs = find_vs()
    return bool(vs and (vs / "VC/Tools/Llvm/x64/bin/clang-cl.exe").is_file() and
                any(vs.glob("MSBuild/Microsoft/VC/*/Platforms/x64/PlatformToolsets/ClangCL")))


def find_iso(explicit):
    if explicit:
        p = Path(explicit)
        if not p.is_file():
            fail(f"no disc image at {p}")
        return p
    rom = ROOT / "rom"
    if (rom / "game.iso").is_file():
        return rom / "game.iso"
    isos = sorted(rom.glob("*.iso"))
    if len(isos) == 1:
        return isos[0]
    if len(isos) > 1:
        fail("more than one .iso in rom/: rename yours to rom/game.iso, or pass --iso")
    return None


def check_tools(args):
    step(1, "Checking the tools")
    try:
        import capstone  # noqa: F401  (the disassembler recompose's pipeline uses)
    except ImportError:
        fail("Python's capstone package is missing. Install it with:\n"
             f'    "{sys.executable}" -m pip install capstone')
    if sys.version_info < (3, 10):
        fail(f"Python 3.10 or newer is needed (this is {sys.version.split()[0]})")

    # MSBuild's file tracker writes logs ~150 characters below build/ (the
    # deepest is under build/xboxrecomp/third_party/miniupnp/...), and a path
    # past Windows' 260-character limit fails there with error FTK1011,
    # minutes into the build.
    if WINDOWS and len(str(ROOT)) > 90:
        fail(f"this folder's path is {len(str(ROOT))} characters long:\n  {ROOT}\n"
             "  The build's deepest files would pass Windows' 260-character limit (MSBuild\n"
             "  error FTK1011). Move the folder somewhere shorter, such as C:\\ddr-ultramix-recomp.")

    cmake = find_cmake()
    if not cmake:
        fail("CMake was not found. Install the Visual Studio Build Tools with "
             "\"Desktop development with C++\" (they include CMake), or CMake 3.20+.")

    explicit =args.recompose or os.environ.get("RECOMPOSE_DIR")
    recompose = Path(explicit or ROOT / "recompose").resolve()
    own = not explicit
    if own:
        # recompose/ is fetched (public repository + this game's patch) the
        # first time, and patched again when the patch has changed.
        sys.path.insert(0, str(ROOT / "scripts"))
        import get_recompose
        try:
            own = get_recompose.ensure(recompose) == "ready"
        except get_recompose.FetchError as e:
            fail(str(e))
    if not (recompose / "scripts" / "recompile.py").is_file():
        fail(f"recompose was not found at {recompose}. Pass --recompose or set RECOMPOSE_DIR, "
             "or leave both out to have recompose fetched into recompose/.")
    missing = []
    # recompose/ as get_recompose.py made it has the fixes (in its patch);
    # only another git checkout is asked whether its branch has them.
    for commit, what in (RECOMPOSE_FIXES.items() if not own and (recompose / ".git").exists() else ()):
        r = subprocess.run(["git", "-C", str(recompose), "merge-base", "--is-ancestor", commit, "HEAD"],
                           capture_output=True)
        if r.returncode != 0:
            missing.append(f"    {commit}  {what}")
    if missing:
        print("  warning: recompose's checked-out branch lacks fixes this game needs:\n"
              + "\n".join(missing)
              + "\n  It will build, but show those problems. Check out the branch "
                "ddr-ultramix-fixes in recompose.", flush=True)

    print(f"  Python   {sys.version.split()[0]} with capstone")
    print(f"  CMake    {cmake}")
    print(f"  recompose {recompose}")
    return recompose, cmake


def xbe_ok(xbe):
    return xbe.is_file() and sha1(xbe) == XBE_SHA1


def extract(args, recompose):
    step(2, "Checking the disc")
    game = ROOT / "game"
    xbe = game / "default.xbe"
    if xbe_ok(xbe):
        print("  game/ already holds this disc's files (default.xbe matches); not extracting again")
        return xbe
    if xbe.is_file():
        fail(f"game/default.xbe is from a different disc (SHA-1 {sha1(xbe)}).\n"
             "  Move game/ out of the way and run this again to extract your disc.")
    iso = find_iso(args.iso)
    if not iso:
        fail("no disc image found. Put your own copy of Dance Dance Revolution "
             "Ultramix (USA) in rom/ as rom/game.iso (see rom/README.md).")
    print(f"  disc image {iso}")
    probe = ROOT / "build" / "iso_check"
    probe.mkdir(parents=True, exist_ok=True)
    run([sys.executable, "-m", "tools.xiso", "get", iso, "default.xbe", "-o", str(probe) + os.sep],
        cwd=recompose)
    got = sha1(probe / "default.xbe")
    if got != XBE_SHA1:
        fail(f"this disc's default.xbe is not the one this project was made from:\n"
             f"  expected SHA-1 {XBE_SHA1}\n  found          {got}\n"
             "  It needs Dance Dance Revolution Ultramix (USA).")
    (probe / "default.xbe").unlink()

    step(3, "Extracting the disc into game/")
    run([sys.executable, "-m", "tools.xiso", "unpack", iso, "-o", game], cwd=recompose)
    if not xbe_ok(xbe):
        fail("extraction finished but game/default.xbe does not match; see the output above")
    return xbe


def xdk_symbols(recompose, cmake, xbe):
    step(4, "Naming the XDK functions (XbSymbolDatabase)")
    exe_name = "XbSymbolDatabaseCLI" + (".exe" if WINDOWS else "")
    cli = os.environ.get("XBSDB_CLI") or next(
        (p for p in glob.glob(str(ROOT / "build" / "xbsdb" / "**" / exe_name), recursive=True)
         if os.path.isfile(p)), None)
    if not cli:
        src = recompose / "third_party" / "XbSymbolDatabase"
        if not (src / "CMakeLists.txt").is_file():
            fail(f"{src} is missing. scripts/get_recompose.py fetches it; in a recompose\n"
                 "clone of your own run:\n"
                 "    git submodule update --init --depth 1 third_party/XbSymbolDatabase")
        out = ROOT / "build" / "xbsdb"
        run([cmake, "-S", src, "-B", out] + (["-A", "x64"] if WINDOWS else []))
        run([cmake, "--build", out, "--config", "Release", "--parallel"])
        cli = next((p for p in glob.glob(str(out / "**" / exe_name), recursive=True)
                    if os.path.isfile(p)), None)
        if not cli:
            fail("XbSymbolDatabase built, but its command-line tool was not found in build/xbsdb")
    argv = [sys.executable, "-m", "tools.xdk_symbols", xbe, "--cli", cli]
    extra = ROOT / "config" / "extra_symbols" / f"{TITLE_ID}.json"
    if extra.is_file():
        argv += ["--extra", extra]
    run(argv, cwd=recompose)


def recompile(recompose, xbe):
    step(5, "Recompiling the XBE to C")
    run([sys.executable, recompose / "scripts" / "recompile.py", xbe,
         "--work-dir", ROOT / "build" / "_pipeline", "--project", ROOT,
         "--game-name", TITLE], cwd=recompose)


def want_vulkan(recompose, args):
    """DXC present (fetched now if the player agrees): build the Vulkan renderer."""
    sys.path.insert(0, str(ROOT / "scripts"))
    import get_dxc
    if get_dxc.present(recompose):
        print("  DXC found: building the Vulkan renderer too", flush=True)
        return True
    if args.no_vulkan or not (WINDOWS or sys.platform.startswith("linux")):
        print("  DXC not found: Direct3D 11 only (scripts/get_dxc.py adds Vulkan)", flush=True)
        return False
    if not args.vulkan:
        if not sys.stdin.isatty():
            print("  DXC not found: Direct3D 11 only. Run scripts/get_dxc.py, or pass --vulkan, "
                  "to build the Vulkan renderer too.", flush=True)
            return False
        print("\n  The Vulkan renderer needs Microsoft's DXC shader compiler, which is not\n"
              f"  in this repository. Download it from GitHub ({get_dxc.ZIP_SIZE / 1e6:.1f} MB, "
              f"release {get_dxc.TAG})?\n"
              "  Without it the game builds with Direct3D 11 only.", flush=True)
        answer = input("  Download DXC? [Y/n] ").strip().lower()
        if answer not in ("", "y", "yes"):
            print("  Direct3D 11 only (scripts/get_dxc.py adds Vulkan later)", flush=True)
            return False
    try:
        get_dxc.install(recompose)
    except (OSError, RuntimeError) as e:
        print(f"  warning: DXC was not installed ({e}).\n  Building Direct3D 11 only.", flush=True)
        return False
    return get_dxc.present(recompose)


def build(recompose, cmake, args):
    step(6, "Building the executable")
    bdir = ROOT / "build"
    first = not (bdir / "CMakeCache.txt").is_file()
    argv = [cmake, "-S", ROOT, "-B", bdir, f"-DXBOXRECOMP_DIR={recompose.as_posix()}"]
    # Said every time: the option is cached, so DXC added after a first build
    # without it would otherwise never switch Vulkan on.
    if want_vulkan(recompose, args):
        argv += ["-DXBOXRECOMP_VULKAN=ON"]
    elif WINDOWS:
        argv += ["-DXBOXRECOMP_VULKAN=OFF"]
    if first:
        if WINDOWS:
            argv += ["-A", "x64"]            # the newest Visual Studio CMake knows
            # Only for a new build folder: CMake cannot change the compiler of
            # one it has configured. To change it, delete build/CMakeCache.txt
            # and build/CMakeFiles.
            if not args.msvc and has_clang_cl():
                argv += ["-T", "ClangCL"]
                print("  compiler: Visual Studio's Clang", flush=True)
        else:
            if shutil.which("ninja"):
                argv += ["-G", "Ninja"]
            argv += ["-DCMAKE_BUILD_TYPE=Release"]
    # Configured every time: it is quick, and it picks up generated files the
    # recompile added or removed.
    run(argv)
    run([cmake, "--build", bdir, "--config", "Release", "--parallel"])
    if not EXE.is_file():
        fail(f"the build finished but {EXE} is not there; see the output above")


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--iso", help="the disc image (default: rom/game.iso, else the one .iso in rom/)")
    ap.add_argument("--recompose", help="another recompose checkout (default: recompose/, which scripts/build.py fetches)")
    ap.add_argument("--vulkan", action="store_true",
                    help="fetch DXC for the Vulkan renderer if it is missing, without asking")
    ap.add_argument("--msvc", action="store_true",
                    help="Windows: use Microsoft's compiler even when Visual Studio's Clang is installed")
    ap.add_argument("--no-vulkan", action="store_true",
                    help="do not ask about or fetch DXC; without it, Direct3D 11 only")
    args = ap.parse_args()

    start = time.time()
    recompose, cmake = check_tools(args)
    xbe = extract(args, recompose)
    xdk_symbols(recompose, cmake, xbe)
    recompile(recompose, xbe)
    build(recompose, cmake, args)
    print(f"\nDone in {time.time() - start:.0f} s.\n  {EXE}\n"
          f"It finds the game in {ROOT / 'game'}. Start it from there, or double-click it.\n"
          "Downloadable songs, from your own DLC installer disc: double-click scripts\\install_dlc.pyw")


if __name__ == "__main__":
    main()
