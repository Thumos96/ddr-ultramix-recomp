# CLAUDE.md

This repository recompiles **Dance Dance Revolution Ultramix** (USA) for the
original Xbox into a native program with
**recompose** (a fork of DirectXbox-Recomp; its CMake targets, libraries and
settings folder are still called `xboxrecomp`). recompose is the toolkit: the
lifting pipeline and the C runtime. This repository holds only what belongs to
our title.

Everything below was checked against recompose's source on 2026-11-29. Where a
recompose tool contradicts its own docs, or writes into recompose when it
should not, that is said at the point where it matters (marked **⚠**).

---

## 1. Project architecture

### This title

From `tools.xbe_parser` and `tools.kernel_audit.coverage` on `game/default.xbe`:

| | |
|---|---|
| Title / ID | `DDRULTRAMIX`, title ID **`4B4E0019`** (config files are `config/<kind>/4B4E0019.json`) |
| XDK | **5659** for every linked library (XAPILIB, XMV, LIGHTGUN, D3D8, D3DX8, XGRAPHC, DSOUND, XBOXKRNL, UIX, XONLINES, XACTENG, XVOICE, LIBCP, LIBC). D3D8 is not LTCG. |
| Entry point | `0x0009EB61` (already set in `src/main.c`) |
| Kernel | 144 imports, **all handled** by recompose's bridge |
| XMV (video) | **Left to the title's own lifted decoder for now.** The dance backgrounds are XMV movies (`game/movies`, 312 files), and the lifted code plays them correctly. Six names were identified (2026-11-29) and kept as a reference in `docs/xmv-symbols-reference.json`, not in `config/extra_symbols/`. Binding them alone changes nothing: recompose's replacements hand any playback they did not create back to the XDK. The title creates its playbacks through `0x000D36E0` (6 arguments, callback-fed, like XGRA's `0x000D975A`), which nothing replaces. recompose's real player (`hle_xmv_play.c`, FFmpeg) is compiled out of this build because there are no FFmpeg headers. |
| Other XBEs on the disc | `downloader.xbe`, `update.xbe`, `dashupdate.xbe`: not part of the recompile |

### Layout

**recompose is fetched into `recompose/`, not stored in this repository**
(2026-12-08, the user's request: the bundled copy was ~200 MB, too big for
GitHub uploads). `recompose/` is git-ignored. `scripts/get_recompose.py`,
which `scripts/build.py` step 1 calls (after the path and CMake checks, so a
bad folder fails before the download), does it with Git:

1. `git init` + `fetch --depth 1` of `https://github.com/Joshspeakman/recompose`
   at `BASE` = `a59f743` (public `main`, "RECOMP_PRESENT_DUMP: say that a dump
   skews timing", 2026-11-28). It is the public twin of the local `2dd6026`
   that `ddr-ultramix-fixes` sits on; the two trees differ only in 3 lines,
   which the patch carries.
2. `git submodule update --init --depth 1` of only the libraries the build
   uses: SDL, Vulkan-Headers, volk, VulkanMemoryAllocator, XbSymbolDatabase,
   libsamplerate, miniupnp (not Cxbx-Reloaded, nxdk, xemu).
3. `git apply patches/recompose-ddr.patch`: every DDR change to recompose
   (49 files, ~300 KB: the three branch commits and all uncommitted work since).
   `*.patch -text` in `.gitattributes` keeps it byte-exact.
4. Writes `recompose/.ddr-patch` = the patch's SHA-256. On a later build a
   different hash means the patch changed: `build.py` resets recompose to
   `BASE` (`checkout -f`, `clean -fd`, which keeps ignored files such as DXC)
   and applies the new one. Standalone, `get_recompose.py` only warns about
   that unless given `--update`.

A `recompose/` that is not a git checkout, or `-DXBOXRECOMP_DIR` /
`--recompose` / `RECOMPOSE_DIR`, is used as it is. Tested 2026-12-08: the
fetch takes ~15 s, gives 175 MB on disk, and its 4,173 files match the
former bundled copy byte for byte (line endings aside); a fresh repository
copy fetched and built from the ISO.

- **Where recompose changes go:** edit files inside `recompose/` (a checkout
  made by `get_recompose.py`), then run `py -3 scripts/make_recompose_patch.py`.
  It diffs the work tree against `BASE` through a temporary index (recompose's
  own index untouched; new files included; submodules, ignored files and the
  marker left out), rewrites `patches/recompose-ddr.patch` and updates the
  marker. Commit the patch with the change. The maintainer's separate
  recompose developer checkout (local branch `ddr-ultramix-fixes`, never
  pushed) is not kept in step: carry a change across by hand if it should be
  in both. The rules for recompose still hold inside `recompose/`
  (nothing title-specific there). Moving to a newer recompose means changing
  `BASE`, re-making the patch against it, and fixing what no longer applies.
- **Not fetched:** `third_party/dxc` (Microsoft's DXC, ignored by recompose's
  `.gitignore`, so a re-patch keeps it; for the Vulkan renderer: without it
  the build is Direct3D 11 only).
  **Getting DXC (2026-12-08, the user's request):** `scripts/get_dxc.py`
  downloads the official `v1.10.2611/dxc_2026_11_26.zip` with urllib, refuses
  it unless size and SHA-256 match (32,522,444 bytes, `c3a3a2ae…f113`), and
  unpacks it into `recompose/third_party/dxc` (`--zip` takes one downloaded
  by hand; Linux runs recompose's `tools/linux/fetch_dxc.sh` for the same
  tag; macOS: the Vulkan SDK). `scripts/build.py` step 6 calls
  `want_vulkan`: DXC present → `-DXBOXRECOMP_VULKAN=ON`; missing → asks
  `[Y/n]` on a console (`--vulkan` fetches without asking, `--no-vulkan`
  never asks; no console → Direct3D 11 with a hint), and on Windows passes
  `OFF` when there is none, since the option is cached. The root `README.md`
  (new, for GitHub) documents both ways. Tested: a tampered zip refused with
  nothing unpacked; the real one unpacked and git-ignored; the release URL
  answers 200 with that length (HEAD only); the prompt's paths with the
  download stubbed; a fresh repository copy built with Vulkan on.

```
ddr-ultramix-recomp/        this repo
├── recompose/              the toolkit, fetched and patched (see above; git-ignored)
├── patches/recompose-ddr.patch   this game's changes to recompose
├── CLAUDE.md
├── CMakeLists.txt          from recompose/templates/new-game/CMakeLists.txt
├── src/
│   ├── main.c              from templates/new-game/src/main.c (entry point, XBE path)
│   ├── recomp_manual.c     our hand-written functions and hooks
│   └── recomp/gen/         GENERATED by the lift: never edit, never commit
├── config/                 our title's steering files (see "Where title data lives")
│   ├── seeds/<TITLEID>.json
│   ├── sections/<TITLEID>.json
│   ├── xbe_patches/<TITLEID>.json
│   └── extra_symbols/<TITLEID>.json
├── rom/game.iso            the disc image: never read, never commit
├── game/                   the extracted disc (default.xbe + data): never commit
└── build/                  CMake build tree + pipeline work dir: never commit
    └── _pipeline/          scripts/recompile.py --work-dir (disasm/, func_id/, recomp/)
```

Current state:
- **In place:** `CMakeLists.txt`, `src/main.c` and `src/recomp_manual.c` (from the template, with the title's values filled in), and `.gitignore` (the template's, plus `rom/`).
- **Extracted so far:** `game/` holds only `default.xbe` and `default_analysis.json`. The rest of the disc isn't extracted yet.
- **Not yet created:** `rom/`. The ISO was still outside the project, and `game/` was extracted from it directly.
- **Git:** this folder is a local git repository (`main`, first commit `6f82328`) with **no remote**. The user will create a GitHub repository only once everything is confirmed, so never add a remote or push without asking. `.gitignore` keeps out `rom/`, `game/`, `build/`, `src/recomp/gen/`, logs, captures (`*.d3dcap`), dumps (`*.bmp`, `*.raw`) and pipeline JSON beside an XBE.
- **recompose submodules:** initialised: XbSymbolDatabase, SDL, libsamplerate, Vulkan-Headers, volk, VulkanMemoryAllocator, miniupnp. Not initialised, because nothing here needs them: Cxbx-Reloaded, xemu, nxdk.

### What lives in recompose (toolkit, generic)

| Part | Where | Role |
|---|---|---|
| Pipeline driver | `recompose/scripts/recompile.py` | Runs the four stages in order |
| Stage 1 | `recompose/tools/xbe_parser` | Header, sections, kernel imports, library versions, writes the analysis JSON |
| Stage 2 | `recompose/tools/disasm` | Capstone disassembly, function detection, xrefs, strings |
| Stage 3 | `recompose/tools/func_id` | Sorts functions into CRT / RenderWare / XDK / game / stub |
| Stage 4 | `recompose/tools/recomp` | Lifts x86 to C: `recomp_NNNN.c`, `recomp_funcs.h`, `recomp_dispatch.c`, `recomp_hle.c` |
| XDK naming | `recompose/tools/xdk_symbols`, `tools/xdk_port_symbols` | Names statically linked XDK functions so HLE replaces them |
| Disc access | `recompose/tools/xiso` | Lists and extracts XDVDFS images |
| Bring-up helpers | `tools/kernel_audit`, `tools/seed_from_log`, `tools/recomp/icall_feedback.py`, `scripts/run_and_report.py`, `scripts/section_calls.py`, `scripts/stackwalk.py` | Coverage, seeds from runs, indirect-call feedback |
| Runtime headers | `recompose/templates/runtime/` | Register model (`g_cpu`), `MEM8/16/32`, `RECOMP_ICALL`. The lift copies them into `src/recomp/gen/` |
| C runtime | `recompose/src/` | `kernel` (kernel ordinals), `d3d` (D3D8 → D3D11 / Vulkan / Metal renderer), `hle` (XDK functions replaced by name: D3D8, DirectSound, XAPI…), `audio` + `apu` (DirectSound, MCPX APU), `nv2a`, `usb` + `input` (pads), `video` (FMV), `platform`, `host` (SDL3 window off Windows), `launcher`, `net`, `config` |
| Build glue | `recompose/CMakeLists.txt`, `recompose/cmake/*.cmake` | Builds the runtime libraries, the `xboxrecomp` umbrella target, lifted-code flags, optional prebuilt engine |

### What lives here (title-specific)

- `CMakeLists.txt`, `src/main.c` and `src/recomp_manual.c`, copied once from
  `recompose/templates/new-game/`.
- Our steering data under `config/`.
- The extracted disc in `game/`, the pipeline work directory and the build
  output in `build/`. All three are local only.

### Where recompose expects title data inside itself, and how we keep it here

| recompose convention | Who reads or writes it | How we keep it in this repo |
|---|---|---|
| `recompose/config/seeds/<TITLEID>.json` | `recompile.py` reads it; `tools.seed_from_log` writes it by default | `recompile.py --project <repo>` checks `<repo>/config/seeds/<TITLEID>.json` **first** (`config_file()` in recompile.py). For `seed_from_log`, always pass `--seeds <repo>/config/seeds/<TITLEID>.json`. |
| `recompose/config/sections/<TITLEID>.json` | `recompile.py` (passed to disasm as `--data-sections`) | Same project-first lookup: `<repo>/config/sections/<TITLEID>.json`. |
| `recompose/config/xbe_patches/<TITLEID>.json` | `recompile.py` | Same project-first lookup: `<repo>/config/xbe_patches/<TITLEID>.json`. Or pass `--xbe-patches FILE`. |
| `recompose/config/extra_symbols/<TITLEID>.json` | `tools.xdk_symbols` reads it; `tools.xdk_port_symbols` writes it | **Not** project-aware. Pass `--extra <repo>/config/extra_symbols/<TITLEID>.json` to `tools.xdk_symbols`. **⚠** `tools.xdk_port_symbols` has no output flag and always writes into recompose. Run it only with `--dry-run` (see 2.3). |
| `recompose/titles/<name>/` | `scripts/regen_title_main.py`, `check_title_boilerplate.py`, `compat_matrix.py`, `regress.py` | We are our own title project. **Do not run `regen_title_main.py`**: it writes `recompose/titles/<name>/src/main.c`. Set the `YOUR_GAME_*` defines in our `src/main.c` by hand (2.7). |
| `recompose/tools/*/output/` (shared stage outputs) | every stage, when no `--work-dir` is given | Always pass `--work-dir <repo>/build/_pipeline`. Without it, stages write into recompose, and two titles that are both `default.xbe` overwrite each other. |
| `recompose/tools/recomp/output/icall_*.json` | `tools.recomp.icall_feedback` defaults | Pass `--db` and `--sites-db` explicitly (2.6). |
| `recompose/tools/xbe_patch/output/` | the patched XBE copy, when no `--work-dir` is given | `--work-dir` moves it to `build/_pipeline/xbe_patched/`. |
| `recompose/third_party/XbSymbolDatabase/build/` | `tools.xdk_symbols` looks for the CLI there | Build it out of tree into `build/xbsdb/` and pass `--cli` or set `XBSDB_CLI` (2.3). |

Config files are named by the **title ID as eight uppercase hex digits with no
`0x`** (for example `4D530004.json`). `tools.xbe_parser` writes it in the analysis JSON
as `"title_id": "0x4D530004"`, so drop the prefix.

---

## One-step build from the disc

`build-desktop.cmd` (Windows; double-click it) or `sh build-desktop.sh` (Linux, untested) runs `scripts/build.py`. The player puts their own disc in `rom/` as `rom/game.iso` (see `rom/README.md`). The script then:

1. Checks the tools: Python 3.10+ with capstone; CMake (on PATH, else the copy bundled with Visual Studio, found by vswhere); on Windows it refuses a folder path over 90 characters, because MSBuild's tracker files under `build/` then pass the 260-character limit (error FTK1011, which a test in a deep folder hit). Then recompose: `recompose/`, fetched and patched by `get_recompose.py` the first time and re-patched when the patch changed (see Layout), or `--recompose` / `RECOMPOSE_DIR`. For another checkout that is a git repository it warns if it lacks the `ddr-ultramix-fixes` commits.
2. Checks the disc: `default.xbe` SHA-1 `1d6c5255031f9eb9fe8e83fe67020f4ed9d47db7`. If `game/` already holds it, extraction is skipped.
3. Extracts with `tools.xiso unpack` into `game/`.
4. Builds XbSymbolDatabase into `build/xbsdb` (once), then runs `tools.xdk_symbols`.
5. Runs `scripts/recompile.py --work-dir build/_pipeline --project .`.
6. Runs CMake: the first configure uses `-A x64` (the newest Visual Studio); every run then builds Release. Output: `build\Release\ddr_ultramix_recomp.exe`. This build has no `RECOMP_ABI_CHECK`, so its exe is about 17.5 MB, against 20.5 MB for the developer build configured with the check on.

Nothing is downloaded, and nothing is written inside recompose or `rom/`.

Tested 2026-11-29 from a clean copy of the project files:
- From the ISO: steps 1-5 ran, giving the same 439 symbols and 7,942/7,952 functions as the main build.
- The first attempt failed at step 6 only because of the deep test path (FTK1011).
- From a short path: the whole build took 122 s, the executable started, and frames were drawn.
- Not tested on Linux.

## 2. Exact pipeline and commands

### 2.0 Conventions for every command

- `py -3` is the Windows launcher; use `python3` on macOS and Linux.
- recompose's tools run as packages (`-m tools.<x>`), so **run them from inside
  `recompose/`** and pass **absolute paths**. Two reasons:
  1. Running `-m tools.x` from this repo would resolve `tools` against our
     tree first if we ever add a `tools/` folder.
  2. `recompile.py` starts every stage with `cwd=recompose/`. It resolves
     `xbe`, `--work-dir`, `--project` and `--json` itself, but **not**
     `--seeds`, `--hle-symbols`, `--gen-dir` or `--manual`. A relative path
     there is read relative to recompose.
- PowerShell preamble used below:

```powershell
$T = (Resolve-Path .).Path               # this repo's root
$R = (Resolve-Path ..\recompose).Path    # the toolkit, a sibling folder
Push-Location $R
# ... commands ...
Pop-Location
```

- Python 3.10+ with capstone: `py -3 -m pip install capstone`.

### 2.1 Extract `rom/game.iso` into `game/` (`tools.xiso`)

Subcommands, from `recompose/tools/xiso/__main__.py`: `ls ISO`, `get ISO NAME [-o OUT]`, `unpack ISO -o DIR`.

```powershell
py -3 -m tools.xiso ls "$T\rom\game.iso"                 # list only
py -3 -m tools.xiso unpack "$T\rom\game.iso" -o "$T\game"
```

After this, `game\default.xbe` sits beside the rest of the disc. The docs also
accept extract-xiso or xdvdfs. `tools.xiso` is the one recompose ships.

### 2.2 Title ID, XDK library versions, entry point (`tools.xbe_parser`)

Flags: `xbe_path`, `--json FILE`, `--extract-sections DIR`, `--quiet`.

```powershell
py -3 -m tools.xbe_parser "$T\game\default.xbe"                                  # prints a summary
py -3 -m tools.xbe_parser "$T\game\default.xbe" --json "$T\game\default_analysis.json"
```

The analysis JSON keys are `title`, `title_id`, `xdk_version`, `entry_point`,
`base_address`, `sections`, `libraries` (each `{name, version, flags}`) and
`kernel_imports`.

- **⚠** `xdk_version` is just the build number of the **first** library entry
  (`xbe.libraries[0].build`). Read the `libraries` list for the D3D8 / DSOUND /
  XAPI versions, which can differ.
- `recompile.py`'s parse stage writes this same file
  (`<xbe stem>_analysis.json` beside the XBE). Running the parser by hand is
  only needed before the first recompile.

### 2.3 Name the XDK functions (`tools.xdk_symbols`, then `tools.xdk_port_symbols` for gaps)

**Submodule.** `recompose/third_party/XbSymbolDatabase` is a submodule. It was
initialised on 2026-11-29 with the user's OK, so this step is done. Any further
submodule init changes recompose's checkout, so ask first:

```powershell
git -C $R submodule update --init --depth 1 third_party/XbSymbolDatabase
```

**Build the CLI out of tree** (recompose's README builds it into
`third_party/XbSymbolDatabase/build`; we build into our own `build/`):

```powershell
cmake -S "$R\third_party\XbSymbolDatabase" -B "$T\build\xbsdb"
cmake --build "$T\build\xbsdb" --config Release
$env:XBSDB_CLI = (Get-ChildItem "$T\build\xbsdb" -Recurse -Filter XbSymbolDatabaseCLI.exe | Select-Object -First 1).FullName
```

The tool finds the CLI from `--cli`, then `XBSDB_CLI`, then
`recompose/third_party/XbSymbolDatabase/build/**`. The executable is
`XbSymbolDatabaseCLI` (`.exe` on Windows).

**Run it.** Flags: `xbe`, `--cli PATH`, `--out FILE` (default
`<xbe stem>_xdk_symbols.json` beside the XBE), `--extra FILE`.

```powershell
py -3 -m tools.xdk_symbols "$T\game\default.xbe" --extra "$T\config\extra_symbols\<TITLEID>.json"
```

- The output goes to `game\default_xdk_symbols.json`, which `recompile.py`
  picks up on its own (or pass `--hle-symbols`).
- When `--extra` names a file that exists, it is used **instead of** recompose's
  `config/extra_symbols/<TITLEID>.json`, not as well.
- XbSymbolDatabase covers XDK builds 3911–5849 for D3D8, DirectSound and XAPI.
  It does **not** cover XMV (video), the networking library and others. Those
  need extra symbols.

**Our extra_symbols file must use this shape** (what `load_extra` reads, via
`data.get("symbols")`):

```json
{
  "_title": "<name> (0x<TITLEID>), XDK <build>",
  "_why": ["why these are needed"],
  "symbols": [
    {"name": "XMVPlaybackCreate", "address": 4475437, "library": "XMV",
     "kind": "function", "call": "stdcall", "stack_bytes": 12, "_note": "0x00444A2D, how it was found"}
  ]
}
```

`address` is a JSON integer, not a hex string.

**`tools.xdk_port_symbols`.** This copies symbols from another title built
against the same XDK, by unique byte signature. Flags: `--from XBE` (required,
the image where the names are known), `--to XBE` (required), `--library NAME`
(repeatable), `--bytes N` (default 48), `--dry-run`. `--from` needs a **second
game** whose names are known, such as one recompose already has extra_symbols
for. Without one this tool cannot help.

```powershell
py -3 -m tools.xdk_port_symbols --from "<other title>\default.xbe" --to "$T\game\default.xbe" --library XMV --dry-run
```

- **⚠ Always `--dry-run`.** It has no output option and writes
  `recompose/config/extra_symbols/<TITLEID>.json` itself.
- **⚠ Its output shape doesn't match what `tools.xdk_symbols` reads.** It writes a bare JSON **list**.
  When it merges into an existing `{"symbols": [...]}` file it iterates the
  dict's keys, so it throws the existing entries away. `tools.xdk_symbols` then calls
  `.get("symbols")` on a list and fails.
- Copy the printed `+ <name> 0x<addr>` lines into **our** file by hand, in the
  shape above (address as an integer). Then re-run `tools.xdk_symbols` and
  re-lift (`--from lift` is enough if disassembly is unchanged).

### 2.4 Parse → disasm → identify → lift (`scripts/recompile.py`)

```powershell
py -3 scripts/recompile.py "$T\game\default.xbe" --work-dir "$T\build\_pipeline" --project "$T" --game-name "<Nice Name>"
```

Flags that matter (all checked in `recompile.py`):

| Flag | Meaning |
|---|---|
| `--work-dir DIR` | Per-title `disasm/`, `func_id/`, `recomp/` (and `xbe_patched/`). **Always pass it.** |
| `--project DIR` | Generated sources go to `DIR/src/recomp/gen`. Functions defined in `DIR/src/recomp_manual.c` are not generated. `DIR/config/{seeds,sections,xbe_patches}/<TITLEID>.json` are preferred over recompose's. |
| `--from STAGE` | Start at `parse`, `disasm`, `identify` or `lift` and run the rest. It falls back to `parse` on its own if the XBE or patch file changed since the outputs were made (stamp in `<work>/disasm/image.json`). |
| `--only STAGE` | Run one stage. It refuses, rather than falls back, when the image changed. |
| `--all` | Lift everything, CRT and XDK included. The default is `--game-only`. Use `--all` only for a reason, such as an XDK function with no HLE that the title really runs. |
| `--seeds FILE` / `--no-seeds` | Override or disable the per-title seed file (absolute path). |
| `--xbe-patches FILE` / `--no-xbe-patches` | Override or disable the patch file. |
| `--hle-symbols FILE` | xdk_symbols JSON when it isn't beside the XBE. |
| `--split-cost N` (default 14000), `--split N`, `--split-lines N` | How the generated C is chunked. |
| `--jobs N` | Lift processes (default: one per CPU). The output is identical whatever N is. |
| `--trace-all-entries`, `--text-only`, `--json FILE`, `--dry-run`, `-v` | As named. `--text-only` is documented as wrong for titles that call into library sections. Don't use it. |

Typical re-runs:

```powershell
py -3 scripts/recompile.py "$T\game\default.xbe" --work-dir "$T\build\_pipeline" --project "$T" --from disasm   # after changing seeds or sections
py -3 scripts/recompile.py "$T\game\default.xbe" --work-dir "$T\build\_pipeline" --project "$T" --from lift     # after changing recomp_manual.c or extra symbols
py -3 scripts/recompile.py "$T\game\default.xbe" --work-dir "$T\build\_pipeline" --project "$T" --only lift --all
```

`--dry-run` prints the four stage command lines without running them. Use it
to check that every path resolves into this repo before a real run.

### 2.5 Kernel coverage (`tools.kernel_audit.coverage`)

```powershell
py -3 -m tools.kernel_audit.coverage "$T\game\default_analysis.json" --list
```

The input is the analysis JSON from 2.2 or 2.4. The output splits unrouted
imports into:

- A: an `xbox_*` function exists but needs a `bridge_` wrapper. This is **not** mechanical: check who owns the allocation and whether out-pointers carry guest VAs.
- B: data exports.
- C: no implementation at all.

`--list` also lists the ordinals already routed.

### 2.6 Feedback loops after a run (where they write)

- **Seeds from a run log** (thread start routines, indirect-call targets):

  ```powershell
  py -3 -m tools.seed_from_log "$T\build\run.log" "$T\game\default.xbe" --functions "$T\build\_pipeline\disasm\functions.json" --seeds "$T\config\seeds\<TITLEID>.json" --dry-run
  ```

  Always pass `--seeds`, because the default is `recompose/config/seeds/`. Drop
  `--dry-run` once the candidates look right, then `recompile.py --from disasm`.
- **Indirect-call feedback** (`tools/recomp/icall_feedback.py`, needs a build
  with `RECOMP_ICALL_FEEDBACK`). `--db` belongs to the top-level parser, so it
  comes before the subcommand:

  ```powershell
  py -3 -m tools.recomp.icall_feedback --db "$T\build\_pipeline\recomp\icall_targets.json" merge "$T\build\icall.txt" --sites-db "$T\build\_pipeline\recomp\icall_sites.json"
  ```

  `recompile.py --work-dir` already points the lift at
  `<work>/recomp/icall_sites.json`. To feed targets back as seeds, use
  `... icall_feedback --db <same> seeds --out <file> --xbe <xbe>` and keep any
  result we decide to commit in `config/seeds/<TITLEID>.json` with a `note`.
- **Run and summarise:** `py -3 scripts/run_and_report.py "$T\build\Release\<project>.exe"`
  (`--baseline <earlier .err>` to compare runs).

### 2.7 Configure and build the executable

**Our CMakeLists.txt** is the template's, with `project(ddr_ultramix_recomp C CXX)`
and `XBOXRECOMP_DIR` defaulting to `${CMAKE_CURRENT_SOURCE_DIR}/recompose` (the fetched copy).
Pass `-DXBOXRECOMP_DIR=<absolute path>` to use another toolkit checkout. The
executable is `ddr_ultramix_recomp`.

The template does `add_subdirectory(${XBOXRECOMP_DIR} ${CMAKE_BINARY_DIR}/xboxrecomp)`,
so the runtime is built **inside our build tree**, not inside recompose.

**Submodules the runtime build needs** (all initialised on 2026-11-29):

- `third_party/SDL`: falls back to a system SDL3 if absent.
- `third_party/libsamplerate`: the APU.
- For Vulkan: `third_party/Vulkan-Headers`, `third_party/volk` and `third_party/VulkanMemoryAllocator`.
- `third_party/miniupnp`: optional. Without it, System Link can't open router ports.

`imgui` and `stb` are vendored and tracked. Command:
`git -C $R submodule update --init --depth 1 third_party/SDL third_party/libsamplerate third_party/Vulkan-Headers third_party/volk third_party/VulkanMemoryAllocator third_party/miniupnp`.

**Game data path.** `src/main.c` sets `YOUR_GAME_ENTRY_POINT 0x0009EB61` and
`YOUR_GAME_DIR "..\\..\\game"` (`YOUR_GAME_XBE_PATH` and `YOUR_GAME_XBE_NAME` to match).
`find_game()` in main.c looks in this order, and the working directory doesn't matter:

1. `RECOMP_GAME_DIR`, if set.
2. `<exe dir>\game`.
3. `<exe dir>\YOUR_GAME_DIR`: `build\Release\..\..\game` for Visual Studio.
4. The same one level up: `build\..\game` for Ninja.

Backslashes are converted on POSIX (`xbox_path_normalize`).

**Renderer backend.**

Build time, in `recompose/src/d3d/CMakeLists.txt`:

- `XBOXRECOMP_VULKAN` (ON by default only when the Vulkan-Headers, volk and
  VMA submodules **and** DXC's `dxcapi.h` are found).
- `XBOXRECOMP_METAL` (macOS, ON by default when SPIRV-Cross from the Vulkan SDK is found).
- `XBOXRECOMP_DXC_INCLUDE=<dir>` points at DXC's headers.

D3D11 is always built on Windows.

Run time:

- The env var `RECOMP_D3D8_BACKEND` (`d3d11`, `vulkan`, `metal`, `moltenvk`, `auto`) or `renderer = …` in the settings file picks the backend.
- Defaults (`rhi.c`): D3D11 on Windows; Metal on macOS when built with Metal, otherwise Vulkan (MoltenVK); Vulkan on Linux.
- **⚠** README.md and GETTING_STARTED.md say macOS runs "Vulkan on MoltenVK". The code defaults to Metal whenever `XBOXRECOMP_METAL` was built, and then needs `RECOMP_D3D8_BACKEND=moltenvk` to get MoltenVK.

**⚠ DXC on Windows.** README.md says the LunarG Vulkan SDK provides DXC.
On Windows, CMake searches **only** `recompose/third_party/dxc/inc` ("Windows keeps
to the drop") and does not look at `$VULKAN_SDK`. So a Windows Vulkan build needs
`-DXBOXRECOMP_DXC_INCLUDE="$env:VULKAN_SDK\Include\dxc"` (path not verified on
this machine). Placing a DXC drop in `recompose/third_party/dxc` would write
inside recompose, so don't do that. Without DXC, a Windows build is D3D11-only,
which is fine.

**Options from the template and `cmake/lifted_code.cmake`:**

- `RECOMP_ABI_CHECK=ON`: checks ebx/esi/edi/esp across every call. Keep it on until the title boots.
- `XBOXRECOMP_GENERATED_WARNINGS=ON`: shows warnings in lifted code.
- `XBOXRECOMP_LIFTED_OPT=0|1|2|3|s`: optimisation level for lifted code, off MSVC.
- `XBOXRECOMP_PREBUILT=<engine dir>`: imports a runtime built once with `--target xboxrecomp_engine`. Put that engine dir under our `build/`, not in recompose.
- `CMAKE_BUILD_TYPE` defaults to Release on single-config generators.

**Windows** (Visual Studio 2022 with the C/C++ desktop workload, or 2019 Build Tools; CMake 3.20+):

This machine has **Visual Studio Build Tools 2026** (generator `"Visual Studio 18 2026"`).
Its CMake 4.2.3 is not on `PATH`, so call it by full path. No Ninja, no Vulkan SDK.

```powershell
$cmake = "C:\Program Files (x86)\Microsoft Visual Studio\18\BuildTools\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe"
& $cmake -S "$T" -B "$T\build" -G "Visual Studio 18 2026" -A x64 -T ClangCL -DRECOMP_ABI_CHECK=ON   # without -T: MSVC
& $cmake --build "$T\build" --config Release
```

First done on 2026-11-29, with `XBOXRECOMP_VULKAN=OFF` (D3D11 only, no DXC found):
- **Lift:** 7,940 of 7,949 functions, 33 chunks, 89 XDK functions replaced by name, 28 unresolved call targets stubbed. Log: `build\recompile.log`.
- **Build:** Release, 98 s, 0 errors, 114 warnings, all in recompose's runtime or lifted-code flag overrides. Log: `build\build.log`.
- **Output:** `build\Release\ddr_ultramix_recomp.exe` (about 20 MB, plus its PDB).
- **First run** (`build\runs\run01.err`, 40 s, `scripts/run_and_report.py --out-dir "$T\build\runs"`):
  - **No crash.** 2,082 swaps, about 100k draws on D3D11, sound from 4 of 8 buffers.
  - **Open items:**
    - 3 unresolved indirect calls: `0x00180BBE` (XNET), `0x001A8840` and `0x001A907E` (XPP). These are `seed_from_log` candidates.
    - 8 ABI reports. Three are the SEH prolog/epilog helpers the lifter itself identifies (`0x000C8164`, `0x000C9240`, `0x000C819F`). `0x000C87B0` may be a stack probe, unverified. Four functions change ebx and are uncategorised (`0x000CCBC8`, `0x000CDCE0`, `0x000CDD78`, `0x000CDE20`).
    - Port I/O reached as a no-op inside the lifted D3D library (`CMiniport_InitHardware` and two neighbours in the D3D section).
    - Repeated `ERROR_FILE_EXISTS` when the game creates `Z:\*.XMV` (copying movies to the cache partition). This looks harmless: the clips are then opened and played from the `Z:` cache.
- **Seeds** (2026-11-29): `config/seeds/4B4E0019.json` holds 4 seeds from `seed_from_log` on run04: the three indirect-call targets above plus a thread start routine at `0x0009EAED`. After `--from disasm` and a rebuild, run05 has 0 unresolved indirect calls and still no crash. (`run_and_report`'s "indirect calls" total is parsed only from unresolved-call lines, so it reads 0 when there are none.)
- **recompose changes live on a local branch.** `ddr-ultramix-fixes` sits on top of `main` at `2dd6026`. It has no upstream and has **never been pushed**; the user will decide about GitHub once everything is confirmed. Since 2026-12-08 the build uses `recompose/`, public recompose plus `patches/recompose-ddr.patch` (see Layout), which carries these commits and the uncommitted changes after them. The branch's commits:
  - `9e10817` Vertex programs: a screen-space w of +-inf is drawn as w = 0
  - `aed79ce` XAPI input: replace XInputGetDeviceDescription
  - `fba4626` Push-buffer walk: a program reloaded after its start is handed on again
- **Black screen: fixed in recompose** (2026-11-29, with the user's OK; commit `9e10817`, `recompose/src/d3d/d3d8_vsh.c`): a non-finite `oPos.w` is taken as `0` before the screen-space undo.
  - **Verified:** replaying `c.d3dcap` gives the full frame. A live 40 s run (run06, `build\runs\frames2\`) shows the Konami logo, the title screen and the demo play.
  - **recompose's own tests:** `nv2a_vsh`, `nv2a_vsh_hlsl`, `d3d8_capture` and `d3d8_final_default` pass, built out of tree.
  - **Not done:** offering it upstream is the user's call. A draft bug report for upstream is in `docs/recompose-issue-inf-w-black-screen.txt` (not filed; it covers only this fix).
- **XMV cost** (run08: `RECOMP_SAMPLE=250`, `RECOMP_SAMPLE_START=15`, 50 s; table in `build\runs\sample08.txt`):
  - The guest main thread waits on frame pacing 81% of the time.
  - Of its working time, 45% is under `XMVPlaybackUpdate` (`0x000D3D19`, inclusive). That is about 1.4 ms per 16.7 ms frame, from about 3.1 ms of work per frame in all.
  - So a replacement would buy little speed at 60 fps on this machine.
  - The other big item is the D3D library's own `sub_00104010_hle_original` (202 leaf samples, about 0.5 ms/frame).
  - The sample covers the title screen plus demo play. It was not controlled for other load on the machine.
- **"Please reconnect the controller to port 1" in Options: fixed in recompose** (2026-11-29, commit `aed79ce`, `recompose/src/hle/hle_input.c`).
  - **Cause:** the per-frame input pump at `0x00032A80` calls `XInputGetDeviceDescription` (`0x001A9B34`), which recompose did not replace. The original reads the replacement's synthetic handle (`0x58490001`) as a USB device pointer and returns `ERROR_DEVICE_NOT_CONNECTED` (`0x48F`). The game records port 1 as disconnected (`[esi+0x8E] = 0`), and Options reads that.
  - **Fix:** `HLE_EXPORT(XInputGetDeviceDescription)` returns `ERROR_NOT_SUPPORTED` (`0x32`, which the game accepts as connected) for an open handle of the replacement, and `ERROR_DEVICE_NOT_CONNECTED` otherwise. Nothing is written to the description struct. A re-lift (`--only lift`) binds it: 90 of 168 replacements.
  - **Verified:** run12 used `RECOMP_INPUT_SEQ` to go from the title, through 8 downs, to OPTIONS + A. The Options menu showed no pop-up.
- **Dancers: fixed in recompose** (2026-11-29, commit `fba4626`, `recompose/src/hle/hle_d3d8_vertex.c` and `hle_d3d8.c`).
  - **Cause:** going back to a pretransformed FVF (`0x104`/`0x1C4`), the XDK writes `SET_TRANSFORM_PROGRAM_START 0` and only then loads the 12-instruction pass-through at slot 0, over the dancer's 32-instruction skinning program. recompose's push-buffer walk read the program at START, so the full-screen quads that composite the dancer (draws 6-8) ran through the skinning program, came out about 10^19 pixels away and were clipped.
  - **Fix:** a write into the started program marks it, and the walk hands the program on again at the end of the pass, if the title-started program is still the active one (`hle_d3d8_pb_program_active`).
  - **Verified:** run14 shows the textured dancers in the demo, and the trace shows a 12-instruction program for the quads.
  - **Still open:** the dancer's depth/shadow pass (draw 3) goes to a scratch target (parentless 1024×1024 surface, data address 0), so any shadow it casts is lost. **Closed 2026-12-16:** only the unused colour half is scratch; the depth map works (with `RECOMP_HLE_D3D8_SHADOW_MAPS` off the dancer is always dark, on she is lit and shades herself).
- **Audio buzz: fixed title-side** (`src/main.c`).
  - **Cause:** whenever recompose's XAudio2 I3DL2 reverb is made (this title describes `room -1000` at start-up, then `-10000`), the mix goes inf/NaN at once. The limiter is pinned at full scale, which sounds like a steady buzz. run16 with `RECOMP_AUDIO_METER=1` gave `inf dBFS` at every reading; run17 and run18 without the reverb are clean (-120 dBFS in silence, -5 to -10 dBFS with music). recompose's `audio_output_xaudio2.cpp` documents the same reverb failure for TS2.
  - **Fix:** `RECOMP_AUDIO_REVERB` is read from the environment only, so `title_main` sets it to `0` when it is unset. `RECOMP_AUDIO_REVERB=1` turns it back on.
  - **Open:** the 44.1 kHz stereo stream (probably the music) is submitted to three host voices with byte-identical data (`RECOMP_AUDIO_CAPTURE`, slots 5-7). It could be the title's own speaker routing collapsed by the host, or a duplication; not investigated. **Answered 2026-12-16:** they are the equalizer's three bands, silent but the first with EFFECT off; see "Sound Options' EFFECT" below.
- **recompose tests** (out of tree): `nv2a_vsh`, `nv2a_vsh_hlsl`, `d3d8_capture`, `d3d8_final_default` and `config_smoke` pass. `input_mouse_test` fails to link on Windows at HEAD as well (`recomp_lockstep_tick`, called from unchanged `src/input/input_bindings.c`). That failure predates these changes.
- **Frame pacing and input latency, measured 2026-11-29** (run `pace1`):
  - **Setup:** a 360 Hz VRR display (RX 9070 XT), D3D11 flip model with tearing allowed, adaptive cap, no interpolation. Measured with `RECOMP_FPS=5` and a temporary present/input timer (`RECOMP_PRESENT_STATS`; uncommitted `TEMP-DIAG` lines in recompose's `rhi_d3d11.c` and `hle_input.c`, to be removed).
  - **Game side:** 300 of 300 frames per 5 s take exactly one (emulated) vblank in gameplay, so the game never misses a frame.
  - **Present intervals:** mean 16.667 ms, sd 0.45-0.65 ms, min about 13.6, max about 20.5 ms. About 15% of frames are outside 15.5-17.2 ms. On a VRR panel that jitter goes straight to the screen, so the arrows judder slightly.
  - **Jitter source:** the chain is the vblank clock (`kernel_bridge.c`, a high-resolution waitable timer, about 0.5 ms, no final spin), then the flip gate event, then the guest thread's wake, then Swap and Present.
  - **Input:** the game reads the pad exactly once per frame (1.00), at the start of the frame. First read to present: mean 16.65 ms (13.6-20.5). The frame's work is about 2 ms; the other ~14.6 ms is the flip gate holding the finished frame for its vblank. recompose samples SDL at the moment of the game's read, and SDL updates every ~1 ms.
  - **Limits:** the game's internal steps between reading a press and drawing its result, and the display's own latency, are not measured. Xbox and xemu cannot be measured here; the user's video `xemu vs recomp.mp4` shows both, each with a joystick timestamp logger beside it.
  - **The user's videos** (2026-11-29, analysed frame by frame from the logger terminal's text and the game window):
    - **Recomp:** `input-test-recomp.mp4` is main-menu navigation. The highlight moves 2-3 frames after the logger line appears: 16 presses, mean 2.62 frames (43.8 ms).
    - **ITGMania:** `input-test-itgmania.mp4`, the input-test screen. The panel lights on the same frame as the logger line, once 2 frames earlier (8 presses, mean -0.25).
    - **Accounting for the 2-3 frames:**
      - 0-1 frame waiting for the game's once-per-frame poll at frame start
      - about 1 frame of flip-gate hold (read to present measured at 16.65 ms)
      - most likely 1 frame inside the game itself, since a lag of 1 was never seen
      - recompose's input translation (SDL to the XInputGetState HLE) is about 1 ms, so it is not the cause
    - **Not covered:** these videos have no gameplay, so the 2-6 frames the user saw in gameplay were not measured.
  - **Low-latency frame start: implemented 2026-11-29, uncommitted.**
    - **Where:** recompose `src/kernel/xbox_memory_layout.c` (`xbox_Nv2aFlipGateFrameStart`), `xbox_memory_layout.h`, and `hle_d3d8.c`, which calls it after `frame_end_shadow()` in Swap and Present. Switched by `RECOMP_LOW_LATENCY` or `low_latency`; on by default for this title through `src/main.c`'s `g_title_settings`.
    - **How:** after each present the title is held until the next vblank minus a budget. The budget is the longest frame-work time of the last 120 frames plus a margin of 1.0 ms. Only a frame that was late inside its budget widens the margin (+0.25, at most 3); 300 frames on time narrow it again.
    - **Measured (`pace4`):** first pad read to present is 3.3 ms in the logos, title and menus (was 16.65) and 9.2-11.4 ms in demo gameplay (was 16.65).
    - **Why gameplay stays higher:** recompose draws the frame on the host at the present, after the vblank, which takes about 3-4 ms for ~100k draws.
    - **Pacing:** present sd 0.42-0.58 ms, unchanged. About 1 late frame per 5 s in gameplay (0.2-0.5%), shown only 1-3 ms late on the VRR display.
    - **Checked:** a scripted run into Options still works.
    - **Training gameplay, 2026-11-30 (`lat1`):** first pad read to present 4.0-4.5 ms (frame work p50 about 0.9 ms). Moving the host draw before Arm's wait would not shorten that: the budget would grow by the same time. Not done.
  - **In-game menu (Esc), 2026-11-29, uncommitted in recompose:**
    - **Display:** Window mode (Windowed / Borderless / Fullscreen = DXGI exclusive on D3D11, borderless elsewhere), Resolution 1x-6x, VSync (off), Show FPS (off, moved from Frame rate). The existing extras follow a separator.
    - **Emulation:** "Low-latency frame start" (title default on).
    - **Settings:** `fullscreen` 0/1/2, plus new `vsync` and `low_latency` keys.
    - **Where:** `hle_menu.cpp`, `recomp_config.c/h`, `rhi.c/h` (`rhi_set_vsync`, `rhi_swapchain_set_exclusive`), `rhi_backend.h` (new last slot), `rhi_d3d11.c`, `d3d8_device.c` (`follow_exclusive`), `hle_d3d8.c` (window modes, Alt+Enter back to the last fullscreen mode), and `xbox_memory_layout.c` (`xbox_Nv2aFlipGateSetLowLatency` / `LowLatency`).
    - **Verified:** menu screenshots of both tabs (`RECOMP_MENU_TEST`). `RECOMP_FULLSCREEN=2` logs "exclusive fullscreen on". `RECOMP_VSYNC=1` gives present sd 0.37 ms and read-to-present 4.5 ms.
    - **Not checked:** the launcher still offers only a fullscreen checkbox.
  - **The game adds one frame of its own in the main menu** (2026-11-29, `RECOMP_INTRACE` diag):
    - **Measurement:** 6 scripted DOWN presses at varying frame phase. The frame presented right after the read that first saw the press never shows the move; the next one always does. The menu also only animates every other frame (30 Hz).
    - **Frame order** (`sub_00059AC0`): `0x000119E0` (Clear/SetVertexShader), the input pump `0x00032A80` at `0x00059B75`, then the current screen's indirect update/draw (`call [edx]` at `0x00059C21`), then `0x000121A0` (Swap).
    - **So:** the pad is read before the screen's update and drawing; the extra frame is inside the screen's own code (it draws the previous state, or uses a buffered copy of the input). A "frame patch" would be per screen.
    - **Gameplay adds no frame** (run `play2`, Training mode, ".59" Heavy; `RECOMP_INTRACE=play` reads the four receptors' brightness from the back buffer). In all 8 scripted presses (L D U R twice, at varying phase), the pressed lane's receptor changed on the first present after the read that saw the press. So there is no game-side frame to patch in gameplay; the menu's extra frame is that screen's own.
    - **What remains in gameplay:** the once-per-frame poll (0-16.7 ms wait), read to present (about 9-11 ms with the low-latency start, about 3-4 ms of it the host drawing the frame after the vblank), and the display.
  - **The user's video `recomp-leftover-latency.mp4`, 2026-11-30:**
    - **Press to receptor flash:** 107 presses matched (logger line to the receptor's white flash): 0 frames 3, 1 frame 19, 2 frames 37, 3 frames 38, 4 frames 8, 5 frames 2 (mean 2.33). Logger "Button" and "D-pad" lines behave the same. In-process the chain is about 14 ms on average (poll wait 0-16.7, read to present about 4, present to screen about 2 in a window). The rest is outside what recompose can measure (the logger, the display, the capture). One cause of the late feel is below (audio sync).
    - **Choppy arrows:** the arrows moved unevenly, because the song's clock is the music buffer's play cursor (`sub_0005A880` from the stream object at `0x00446B88`: played bytes + cursor - chunk start), and recompose's DirectSound ran on `GetTickCount64` (15.6 ms steps). The cursor advanced 720-792 bytes in most frames and 1512-1584 in about 1 of 15.
  - **Song clock and audio sync: fixed 2026-11-30, uncommitted in recompose:**
    - **Clock:** `hle_dsound.c` and `hle_dsound_stream.c` `now_ms()` use `host_time_ns()` (QPC). `GetCurrentPosition` pumps up to now (`pump_after(b, now, 1)`), not up to the last 10 ms pump. Per-frame cursor steps are now 792 or 864 bytes (one ADPCM block apart), with no double steps (`lat6`). At 480p the arrows step 2, 2, 2, 2, 4 px (the game's own 2 px positions) instead of 0 to 6.
    - **Audio sync (`audio_sync`, `RECOMP_AUDIO_SYNC`; recompose default off, this title on through `g_title_settings`; Emulation tab "Audio sync"):** the music was heard about 106 ms after the cursor the game reads (66 ms queued in the XAudio2 voice: the 50 ms pre-roll plus the slice, and 40 ms of engine latency from `GetPerformanceData`). So the arrows ran ~6 frames ahead of the music, and a step timed by ear was judged ~6 frames late. With audio sync on, the play cursor is the raw one less the measured lag (`recomp_audio_output_lag_ms`, smoothed); the write cursor stays raw. Measured: play trails write by ~99 ms, steps stay even, the ring wraps correctly, no dry or discarded audio (`lat11`).
    - **Where:** `hle_dsound.c` (`audio_sync_on`, `heard_cursor`, `title_cursor`, `hle_dsound_set_audio_sync`), `audio_output.h`, `audio_output_xaudio2.cpp` (`recomp_audio_output_lag_ms`, per-voice `submitted`), `audio_output_sdl.c` (returns "unknown"), `recomp_config.c/h` (`audio_sync`), `hle_menu.cpp`.
    - **Not checked:** by ear. The user should confirm that the music and the arrows now line up and that steps timed by ear judge as expected.
  - **Frame rate in songs, 2026-11-30 (the user's `Replay 2026-11-30 09-48-30.mp4`):**
    - **Not a drop to 30:** the counter reads 60.0 in songs, and the flip gate logs 295-300 of 300 frames at one vblank (`cap60`). The choppiness is the arrows themselves: the game places them on whole 2-pixel steps (at 480 lines, at any internal resolution), so at ~2.7 px a frame they move 2, 2, 4, 2, 2, 4. Probably the same on a console at 60 Hz (not checked on hardware).
    - **Uncapped (`cap0`, 360 fps on the user's 360 Hz display):** the same 2-pixel steps land every 2.8 ms, so the motion looks smooth. In songs the steps, the song timer and the dancers follow time, so they are right at any rate. Menus and transitions count frames: uncapped reached "READY!" about 2 s sooner.
  - **Frame-rate slider and F1, 2026-11-30, uncommitted in recompose:**
    - **Emulation tab:** "Frame rate" slider 30-360 Hz and an "Unlimited" checkbox that greys it out. 60 is the vblank's pace (adaptive; the low-latency frame start applies only there), 30 every second vblank, any other rate the host clock's. Saved as `frame_cap` ("adaptive", "0", or the number); a saved odd rate such as 45 now starts host-paced instead of rounding to 60. The Frame rate tab's cap combo is replaced by a line pointing to the slider; F10 still steps the presets.
    - **Where:** `xbox_memory_layout.c/.h` (`xbox_Nv2aFlipGateSetRate`, `xbox_Nv2aFlipGateRate`, the `frame_cap` parse), `hle_menu.cpp`.
    - **Verified:** `RECOMP_FPS_CAP=45` gives 45.0 fps, `120` gives 120.0, `0` gives 360; menu screenshot (`menu3`).
    - **F1** opens and closes the menu as Esc does (as gcn-recomp, which Shrek XL uses, has it): `hle_d3d8.c` (Win32 window) and `host_sdl.c`. Not tested with a real key press.
  - **120 fps video with the input indicator, 2026-11-30 (`ddr-120-indicator.mp4`, 360 fps, smooth scroll):**
    - **Logger line to indicator light:** 155 presses in the same 120 fps frame, 85 one frame later (0-8 ms). The game gets a press as fast as the pygame logger does.
    - **Indicator light to the receptor's hit flash:** 0 frames 54, 1 39, 2 45, 3 28, 4 20, then a few 5-10 (mean ~2 frames). This is the game's part.
    - **The cause (corrected the same day): hits are shown when the note reaches the receptor.** Flash onsets lock to a 12-frame grid at 120 fps (100 ms, the 16th notes of Drop the Bomb at 150 BPM: 143 of 166 on one phase), while presses fall up to ~4 frames before those points and a few after. A press early inside the window has its flash, judgement text and combo wait for the note; an on-time or late one shows at once. The receptor's pressed highlight follows the press at once either way. An earlier reading of a 30 Hz cycle was this note grid (100 ms is three 33.3 ms steps); in-process tests on the 135 BPM ".59" showed flash gaps in multiples of its 111 ms 16ths and no 30 Hz lock (60 fps: odd vblank gaps). So the press-to-flash "latency" in the videos is mostly how early the press was.
    - **The hit code (found 2026-11-30).** Song time is `[obj+0xC6D0]` in 1/150 s ticks (obj = the play object, 0x001E9B28 in one run). Notes are 12-byte records at `obj+0x6C+chart*0x6180` (byte 0 arrow mask, byte 2 flags, bit 0 = freeze; +4 note tick). Each note's press record is a dword at `obj+0xC7F4+player*0x61C0+idx*4` (-1 = none).
      - `sub_0002D670(eax=press, ecx=note)` grades press - note: -1 below -24 (or no press), 4 (Perfect) within +-5, 3 within -14..+12, 2 within -20..+18, 1 within -24..+28, else 0.
      - `sub_0002D6D0(eax=press, ecx=note, edx=now)` says a judgement is final: false with no press or before the note; true once now - note reaches the press's grade window (5, 12, 18, 28 ticks), or past 28 in any case.
      - `sub_0002D810` (edi = obj) is the press handler, every frame. For each note it grades "a press now"; if the note's arrows are all in the pad mask and that grade beats the stored press's grade, it **replaces** the stored press with now (and for Perfect/Great sets those arrows' press ticks at `obj+0xC708+player*0x44` to now - 20, which uses the press up; `sub_0002A1F0` draws the receptor glow from the same ticks). A note that passes its window unpressed gets the miss marker note + 29. Then, when final, `sub_0002CCF0` records the grade. Jumps, freezes and the 7-tick "pressed" span: see "Jumps and freeze arrows" below.
      - **Jumps and freeze arrows (measured 2026-12-01, the user's question).** The per-player input block is `obj+0xC6E4+p*0x44`, built each frame by `sub_0002D340` (called after `sub_0002CEE0`, before the press handler `sub_0002D810`, from `0x00020C15`): +0 held arrows, +3 arrows newly pressed this frame, then per arrow i the last-held tick (+4+4i) and last-pressed tick (+0x24+4i). +1 = arrows pressed less than 7 ticks ago; +2 = arrows held less than 41 ticks ago. On a single pad, all four held (or all four pressed in one frame) counts as 7, Right dropped; the 8-panel path keeps at most 4 (read from code, not tested).
        - **Taps:** a note is pressed when its arrows are all in +1, so a press stays live for 7 ticks (0..6). Each frame the handler re-grades "now" and keeps the better grade; a stored Great or Perfect sets the press ticks back 20, using the press up. So a Good or Boo press can slide up to 6 ticks later into a better window: measured, -15/-17/-20 -> Great at -14, -21/-24/-26 -> Good at -20, -27/-30 -> Boo at -24, -31 -> Miss; -8..-14 stay Great (no slide to Perfect), late presses never improve. Effective early edges with the console's judging: Great -20, Good -26, Boo -30 ticks (late: +12, +18, +28). With `instant_judge` the first grade stands (-15 Good, -21 Boo), except a press up to 6 ticks before the Boo window still becomes Boo at -24. `exact_timing` alone grades the slid press.
        - **Jumps:** one note with several arrow bits, one judgement; it is pressed when all its arrows are in +1 together, i.e. pressed at most 6 ticks (40 ms) apart, and is timed by the later arrow. Measured (14 jumps): 3, 5, 6 ticks apart -> Perfect at the second arrow; 7, 8, 10 apart -> Miss (a lone arrow does nothing).
        - **Freezes** (flag bit 0; the end is the next record whose byte 1 has the arrow, `sub_0002D750`): the head is a tap. A missed head makes the freeze NG at once. From when the head's grade is final, the second loop in `sub_0002D810` checks each frame (`sub_0002D790`: arrows whose freeze runs until the current beat ≥ end beat) that the arrows are in +2; the first frame they are not, the freeze ends there. Both outcomes store the beat it ended at (`obj+0x108F4+i*4`, tick at `obj+0xE874+i*4`); the counter (`0x2DCA5`, also `0x2E150`) calls it OK when that beat is at or after the end's, else NG. So any gap in holding must be under 41 ticks (273 ms), including at the end. Measured (32 freezes): let go 10, 30, 38 ticks before the end -> OK; 40, 41, 44, 50, 80 -> NG. A freeze shorter than about 40 ticks passes with the head pressed and let go.
        - Measured with a temporary hook (removed) writing those tick timers from the `sub_0002CEE0` wrapper at planned offsets from isolated notes, Training Mode, .59 (taps, jumps) and the next song (freezes), 360 fps.
        - **D-pad and face button for one arrow (checked 2026-12-11, the user's question after Ultramix 2's `both_buttons`).** Ultramix 2 merges the D-pad and a face button into one arrow before it looks for new presses, so with one held the other was no press. Ultramix 1's single-pad path does not: held is D-pad | face (`sub_0002F3B0` and siblings, device type 2 D-pad only), but +3 is the OR of each button's own new press from the pad record (`sub_0002F370` etc.: pressed buttons `0x0041AE5C`, pressed analog `0x0041AE66`, + port * 0x9C). Measured: Training, .59, 60 fps, D-pad Left held through the song and X tapped every 150 ms: a new Left press every tap in the step log, 16 of 16 Left notes judged. So no `both_buttons` option here. The 8-panel path (`[obj+0x20]` set, `sub_0002F470`, layouts by `[0x005029F6]`) builds +3 from the merged mask's changes, as Ultramix 2 does, so there a held D-pad would block the same arrow's face button; read from code, not tested.
      - **One step judged twice: Almost with `instant_judge` (fixed 2026-12-01, the user's Sana Mollete Ne Ente video).** Because a press stays in the "pressed" mask 7 ticks and a Good/Almost-graded press is not used up, the handler can store one step for two notes on the same arrow: at 90 BPM a 16th is 25 ticks, so a step 1-4 late for one is 21-24 early for the next. The console's best-press rule then replaces that Almost with the real step; with `instant_judge` the first grade is final, so the Almost stood (the video: ALMOST shown on the frame the first Left was hit, the second Left still below the receptor). Fix (`press_claim`, `recomp_manual.c`, instant_judge only): each arrow remembers the press tick (`obj+0xC708+p*0x44+4*arrow`) a note took; a later note storing a press whose arrow's tick was already taken is put back (its old value, kept from the handler's `sub_0002D670` call at 0x0002D8AE) before `sub_0002D6D0` calls it final. Claims are cleared when the song time goes back (a new song).
      - **Jumps judged Almost (fixed 2026-12-01, the user's `ddr-doublenotes-bug.mp4` and step log `20261201-232508.txt`, ORION.78 Challenge Mode HEAVY 5, which fails on anything below Great).** The handler offers a step to the notes in order, and a jump takes it only once all its arrows are down. Right at 5807, Left at 5809 for the Left+Right jump (note 135, 5807): at 5807 the jump was not complete, so the Right went to the next Right (note 136, 5829), 22 early: an Almost, final with `instant_judge`, and the claim then kept the jump from that Right too. Fix (`press_claim`, instant_judge only): a note does not keep a step while another note sharing an arrow, not judged yet (slot -1) and in its window (-24..+28), is nearer to it (the earlier note on a tie), as ITGMania gives a step to the nearest note in its column; the step stays live 7 ticks for the nearer one. **Checked by replaying the user's log** (`RECOMP_STEP_REPLAY`, Challenge Mode path `14000:start, 3x down, 21500:a, 3x down from 24000, 25500:a, 4x down from 28000, 30500:a, 33500:a, 36500:a`, chart fp c13e418f): before, the replay ended at 5809 as the user's did (mission failed); after, note 135 Perfect at +2, no Almost. The .59 same-arrow test (27 pairs) still matches the console's judging note for note. A replay presses at its own frames' exact times, so a step on a window's edge (note 88, -5 with exact_timing) can come out either way between runs.
      - **Step logs (2026-12-01, the user's request, modelled on Shrek XL's Debug > Save input logs).** `src/step_log.c`, called from a wrap of `sub_0002D340` (the input builder; re-lifted with `--from lift`). Debug tab > "Save step logs" (`step_logs`, default on; `RECOMP_STEP_LOGS`), shown through a new recompose call `recomp_menu_add_title_debug_option`. One text file per launch in `step_logs/` beside the executable, newest 30 kept: per song a `song` line (player, chart, note count, an FNV hash of the notes, the three options), `i` lines (tick, exact time, held and new arrows, each time the block changes), `n` lines (each note once past: press tick, offset, grade from `grade_of`), `f` lines (freeze OK/NG, when) and an `end` line with counts. `RECOMP_STEP_REPLAY=<log>`: a chart whose hash matches one of the log's songs gets that player's input block from the log each frame (held ticks = now, press ticks = the logged ones, +0..+3 rebuilt), so the same steps are judged again by this build. Not exact to the frame: a press is stored at the replay frame's tick, the first at or after the logged one (the same at 360 fps, up to a frame later at 60). recompose's own `RECOMP_INPUT_RECORD` (ms from the first pad read) drifts with loading, so it cannot replay a judgement.
      - So the rule is **best press wins until it can no longer be beaten**. That is why mashing scores Perfects: every press before the note is a fresh try, and the best one stands. It is also why a hit shows late: a Perfect cannot be final before note + 5 ticks (33 ms), because a better press could still come until then.
      - Score (`sub_0002E5C0`), judgement counts and combo/max combo (`sub_0002DB60`, at `obj+0x12974..0x12994`), and the Challenge Mode fail checks (`sub_00021AE0`, `sub_00021C60`, `sub_00021D70`, `sub_00021E30`, failing through `sub_000218B0`) are all recomputed from the press records every frame, each gated by `sub_0002D6D0`. The combo loop stops at the first note that is not final yet. Draw code read so far (`sub_0002A320`, freeze arrows) only looks at notes whose time has passed.
      - **Judging at the press, `instant_judge` (done 2026-11-30, default 0; RECOMP_INSTANT_JUDGE).** Two wraps in `recomp_manual.c` (`sub_0002D6D0_gen`, `sub_0002D670_gen`; lift regenerated with `--from lift`):
        - `sub_0002D6D0` answers "final" at once for a stored press within -24..+28 of its note.
        - `sub_0002D670`, when its return address is 0x0002D8AE (the press handler grading the stored press), answers 4 for any graded press, so no later press replaces it. The first press in the window counts, as in arcade DDR and ITGMania. Windows unchanged; a miss (note + 29) keeps the game's rule.
        - **Shown in the in-game menu:** Emulation tab, "This game", "Judge steps at the press". It uses recompose's generic `recomp_menu_add_title_option` (hle_menu.h), and a change is saved by `recomp_config_set_title_key`. `ddr_judging_install()` registers it from `main.c`.
        - **Measured** with the scripted mash (all four arrows every 70 ms): off, every note ends as a press within -5..+3 (Perfect), final 5-7 ticks after the note. On, the first press in the window (19-24 ticks early: Boo or Good) is final on the same frame.
        - **Judgement text and combo** (`sub_0002B000`, drawn from the latest final note, animation timed from the press) showed at the press at once (the user's 120 fps video, 2026-11-30). **The hit flash did not:** `sub_0002A320` (freeze arrows and the tap-note flash) draws `arrow_flash` (texture handle at 0x004FF580, sprite 6 through `sub_00028740`; `sub_00029B80` is the freeze one) for a Perfect or Great while now is from the note to note + 20 ticks: t = (now - note) * 0.05, scale 1 + 0.3t, alpha 255 - 255t, colour FFFF80 Perfect / 00FFC0 Great (mode 6 at 0x00501844 adds a second copy between `sub_0002A290` and `sub_0002A2F0`, alpha 255 - 192t, FFFF40). Its note loop stops at the first note still to come, so an early press flashed when the note arrived.
        - **Fix:** with instant_judge on, the `sub_0002D670` hook answers 0 to the flash's call (return address 0x0002A649), and a wrap of `sub_0002A320` then draws the same flash for each tap note pressed 0-20 ticks ago, with t from the press, through the same calls. Checked with an injected press 8-10 ticks early on each note and frames dumped by song tick: the Great flash and GREAT appear on the press frame (tick 1140 for the note at 1148) and fade over 20 ticks.
        - **The judged arrow (same day, at the user's request, as ITGMania does):** `sub_0002A7D0` colours a tap arrow by its grade only once it reaches the receptor (Perfect/Great 00FFFFFF, i.e. gone; Good/Boo fading from half; display modes 0, 2, 3 of `[[0x001DB10C]]`). Before that it calls `sub_000287D0` (the appearance modifiers). A wrap of `sub_000287D0` (return address 0x0002AAFB, instant_judge on) gives a Perfect/Great arrow the receptor colour from the press. It reads the press at `[esp+0x18] + [esp+0x10]` and the note at `[esp+0x24] + 12 * [esp+0x20]` of the caller's frame. **`g_ebp` in a callee is not the caller's ebp** (it read a stack address), so don't take caller state from it. Good and Boo arrows stay visible, as at the receptor. Checked with frame dumps: the arrow is gone from the frame after an injected press 14 ticks early (the injection runs after the notes are drawn; a real press is stored before).
    - **Rarer:** short stalls of 25-33 ms in play (about 7 in the song; one at 9423, right after a freeze arrow was pressed).
  - **Half frame rate after the first song, 2026-11-30: a recompose bug, fixed (uncommitted in recompose).**
    - **Seen:** in some sessions (5 of 13 scripted fullscreen two-song runs) the whole game showed 30 fps from the second song on, on D3D11 and Vulkan, until a restart. The title ran at 60 throughout (RECOMP_FPS 60 swaps/s, one update per draw, different vertex data each frame); the debug frame counter changed every present but the game image repeated on every second one.
    - **Cause:** DDR draws each frame into a 640x480 texture (memory 0x00508000) and copies it with one quad onto 0x0010EAA4, the surface CreateDevice set; the XDK's Swap flips that surface between 0x00184000 and 0x002B0000. After the first song the game calls GetBackBuffer2, which returns 0x0010EABC, and recompose's `g_backbuffer_va` moved there. 0x0010EAA4 then counted as the screen only through `is_swap_data`, which had only the frame buffer 0x0010EABC held at that call. When that was 0x00184000, frames copying to 0x002B0000 went to `hle_d3d8_render_surface` (a host texture nothing shows). Found with `RECOMP_HLE_D3D8_TRACE_SWAPS=4300-4303`: the classification alternated "back buffer" / "render target texture".
    - **Fix (recompose `hle_d3d8.c`):** `note_swap_surface(g_backbuffer_va)` at every Swap and Present, so both frame buffers are recorded within two frames. 7 of 7 runs after it: every present new, both memories classified as back buffer although `g_backbuffer_va` had moved. Draft upstream report: `docs/recompose-issue-half-framerate.txt` (not filed).
    - **How to reproduce it** (for a regression check): `RECOMP_FULLSCREEN=1`, the two-song `RECOMP_INPUT_SEQ` in the report (hold Start to leave a song: `start:2500`), and `RECOMP_PRESENT_DUMP_EVERY_MS=1` dumps around 72 s; identical consecutive dumps mean the bug. The test harness reads `titles\default.conf`, not the player's `4B4E0019.conf`.
  - **"Magic BPM" in Ultramix (measured 2026-12-01).** The arcade games' "Magic BPM" (zenius-i-vanisher thread 9479: windows in whole 60 Hz frames, 3,600 a minute) does not apply: this game judges in ticks of 1/150 s. Its analogue does: each note's stored tick (+4 of the 12-byte note record) is the exact time from its beat (+8, 1,024 a beat) through the chart's tempo points (`obj+0xC36C`: count, then beats at +4, ticks at +0x144, both whole numbers) **rounded down**. Four songs (.59 at 135 BPM, What Is Love? (DLC), TSUGARU, TRIP MACHINE; 1,183 notes): stored - exact always in (-1, 0], mean -0.48 tick, about half the notes off by half a tick or more. A press is floored the same way (song tick = samples x 150 / 44100, truncated, `sub_0002CEE0`), so press - note in whole ticks differs from the real difference by up to +-1 tick (+-6.7 ms), per note, with no bias on average. Notes fall on whole ticks only where a beat is a whole number of ticks (BPM dividing 9,000: 90, 100, 120, 125, 150, 180...) and the note is on that grid. Larger than any of this: the pad is read once a frame, so at 60 fps a press is stamped up to 16.7 ms late (2.8 ms at 360).
    - **Option `exact_timing` (2026-12-01, default 0; RECOMP_EXACT_TIMING; Emulation tab "Exact step timing").** `sub_0002CEE0` keeps the song time unrounded each frame (`song_time_exact`, shared with smooth scroll; held inside the game's tick). When the press handler stores a press (seen at its `sub_0002D6D0` call that follows, return 0x0002D9CD: slot in ebx, note index and list at the handler's `[esp+0x24]`/`[esp+0x2C]`), the press's exact time and the note's (`note_exact`, from beat and tempo points; falls back to the stored tick if not within it) are kept by (note tick, press tick) in a 65,536-entry table, cleared when a song starts. `grade_of` / the `sub_0002D670` hook then grade that pair from the exact difference, windows at the whole-tick test's average edges: Perfect -5.5..+5.5, Great -14.5..+12.5, Good -20.5..+18.5, Boo -24.5..+28.5 (and -1 before -24.5). The miss marker (note + 29) is not a press. The flash, the hidden arrow and the instant-judge finality use `grade_of` too. Presses not kept this way (the demo's, stored ahead) keep the whole-tick grade.
    - **Tested** (scripted presses, 360 fps): 38 presses kept, 2 graded differently, both right (-14.69 -> Good not Great; -24.66 -> not yet in the window, not Boo); a first version took the miss marker for a press (a miss became a Boo), fixed. The demo plays with both options on. Not checked by hand.
  - **Downloadable songs work (2026-12-01, tested, nothing installed in `game/`).** The preservation "DDRU1 & DSU1 DLC Installer" ISO (a modified CDX installer) holds six DDRU1 packs, `content/$c/4b4e0019000000{01,03,04,05,06,07}/` (no 02), 5-6 songs each (four-letter folders, `.sif/.csv/.ssq/_main.xst/_select.xst/.tga`), and an `SPn.list`; no title update. Their `ContentMeta.xbx` signatures are zero: the installer signs them for the console it runs on.
    - **The check** (XAPI in the game, `sub_0009B3F4`, key from `sub_0009B3D5`): signature (bytes 0-19) = HMAC-SHA1(K, file[0x14 : header size (+0x18)]), K = HMAC-SHA1(XboxHDKey (kernel ordinal 323, the import at `0x001B1864`), title ID as 4 little-endian bytes), all 20 bytes. Header `XCSF` at 0x14, title at 0x24, offer at 0x28. The enumerator (`sub_0009BC63`) reads the header and checks the magic; a pack whose signature fails is skipped silently.
    - **recompose's HDD key** is all zeros unless a console backup (`xboxbackup/`, `keys.ini`, `RECOMP_XBOX_HD_KEY`) gives one, so packs must be signed with zeros (or the backup's key).
    - **Test:** the packs copied to a scratch E: drive (`RECOMP_HDD_DIR`, with `game/UDATA` and `TDATA` copied in), signed with a zero key: the game read every `SPn.list` and song `.sif`, hashed the files, listed "What Is Love?" (pack 5, `what`) in Training mode's song list, and played it (chart, freezes, background, music at -5..-10 dBFS). Unsigned: the same packs were read and skipped. It asks for `_tb/_th/_bk.dds` first (the packs have `.tga`) and goes on.
    - **Installer: `scripts/install_dlc.py` (2026-12-01).** `--iso <disc>` reads the disc with recompose's `tools.xiso` (only `content/$c/4b4e0019*`, `Thumbs.db` skipped, packs whose header names another title skipped), copies each pack to the E: drive (`hdd_dir` / `RECOMP_HDD_DIR` from the environment or the settings file, else `game/`) at `TDATA/4b4e0019/$c/`, and signs it. The key follows recompose's own order (`xbox_console_id.c`): a console backup with a 256-byte `eeprom.bin` (`console_dir`, `xboxbackup/` beside the game folder, `console/` in the per-user folder), then `RECOMP_XBOX_HD_KEY`, `keys.ini hd_key`, `hddinfo.txt XboxHDKey`, `hd_key.txt`; no backup: zeros. `--resign` re-signs after a backup changes, `--list` shows each pack and whether it is signed for the current key, `--hd-key` overrides. Tested on a scratch E: drive: 6 packs installed, a second run leaves them, a foreign key is caught by `--list` and fixed by `--resign`, and the game read all 30 song `.sif` files. `build.py`'s last message and `rom/README.md` point to it. DSU1 (4b4e001d) is another game.
    - **Installer window (2026-12-01, the user's request).** `install_dlc.py` with no arguments (or double-clicking `scripts/install_dlc.pyw`, no console) opens a tkinter window: disc image (Browse), game folder / E: drive (defaults to `hdd_dir`, else whichever of `game/`, `build/Release/game/`, `build/game/` has `default.xbe`), the key source, **Install** and **Sign again** (worker thread, progress bar in bytes), a table of installed packs with their songs and whether each is signed, and a log. Errors raise `InstallError` (the CLI prints and exits 1, the window shows a box); the steps report through the module's `say`. Tested by driving the window from a script: the DDRU1 disc into a scratch `RECOMP_HDD_DIR`, 6 packs, all signed (`--list` agrees); the DDRU2 disc gives "holds no packs for this game" and copies nothing.
  - **First start: disc picker, welcome page, presets (2026-12-01, uncommitted; the user agreed the presets and "picker only when game files are missing").**
    - **Disc picker (title side, `src/disc_setup.c`, Windows only).** When `find_game` finds nothing and `RECOMP_GAME_DIR` is not set, `main.c` calls `disc_setup_run(<exe dir>\game, DDR_XBE_SHA1)`: a message box, then a file dialog for the `.iso`. It reads XDVDFS itself (the same bases and per-sector directory walk as recompose's `tools/xiso/xdvdfs.py`), hashes the root `default.xbe` (BCrypt SHA-1) **before writing anything**, and if it matches copies the tree with a progress window. `default.xbe` is written last, so a cancelled or failed copy is offered again next start. Then `find_game` runs again. `RECOMP_DISC_IMAGE=<iso>` skips both prompts (scripted setup, tests). Links `comdlg32` and `bcrypt`. **Since 2026-12-08 (the user's request: ask where the game folder is):** the message box is a three-button window (`choose_source`, class `DDRDiscChoose`: Choose a disc image... / Choose a game folder... / Quit; Enter = image, Esc = quit; a long destination path is shortened in the middle). The folder choice uses Vista's folder dialog through COM (`pick_folder`, links `ole32` and `uuid`), accepts the folder or a `game` folder inside it when its `default.xbe` has the SHA-1 (`folder_check`), and returns 2 with the path (ANSI; a path that cannot be said in the code page is refused with a message). Cancelling a file or folder dialog returns to the question. `main.c` saves it as recompose's own `game_dir` setting (`RecompSettings.game_dir` via `recomp_settings_read/write`, which keeps the title's keys; `recomp_config_set_title_key` refuses that key), and `find_game` tries it last, after the exe-relative folders, so a build's own `game/` still wins. `RECOMP_DISC_FOLDER=<dir>` takes a folder without asking (test). **Tested:** a copy of the exe alone in a folder with a fresh `APPDATA`: `RECOMP_DISC_FOLDER` = the repository folder found `game\` in it, wrote `game_dir`, booted to the preset welcome, and the next start with nothing set booted from it without asking; the window captured (PrintWindow) and its Quit, the folder button (dialog opened; cancelling it came back to the window) and a folder without the game (its message) driven by messages. The preset welcome on a first start was checked the same way (fresh `APPDATA`, the repository build): it shows over the game. Not clicked by hand: the folder dialog's own choice.
    - **Launcher (2026-12-08, the user's request):** `launch-desktop.cmd` / `launch-desktop.sh` beside the build scripts run `scripts/launcher.py` (Tk, pythonw on Windows): status (built, game files and where, installed DLC packs and songs, from `install_dlc.e_drive/installed_packs`), Play (starts the exe detached and closes), Install downloadable songs (opens `install_dlc.py`'s window; buttons disabled until it closes, then the status is read again), Build the game / Build again (`build-desktop.cmd` in a new console; Linux: says to run `sh build-desktop.sh`). Tested on Windows: the window and its status (6 packs, 31 songs), the songs button (installer window opened, launcher waited and refreshed), Play (game started, launcher closed). Build not run from it. Linux untested; `launch-desktop.sh` is staged as 100755.
    - **Tested:** from an empty folder with `RECOMP_DISC_IMAGE` set to the USA ISO: 333 files, 1.2 GB, every file identical (SHA-1) to `build.py`'s extraction; the game then booted from the copy. The Ultramix 2 ISO: `[DISC] not this game's disc`, a warning box, nothing written. The real file dialog and the progress window were not clicked through.
    - **Welcome and presets (recompose side, `hle_menu.cpp/.h`, generic):** `recomp_menu_add_preset(name, help, {"key","value",...,NULL})` and `recomp_menu_set_welcome(title, text)`. A Presets tab, first, lists each preset with its help, plus a disabled Custom marked when none matches (moved out of the Emulation tab on 2026-12-15 at the user's request, as shrek-recomp's menu does). The welcome opens over the first frames on a first start, holds the game, and offers each preset plus "Keep my current settings (Custom)"; any choice, or closing the menu, writes `welcome_done = 1`. `RECOMP_WELCOME=0` never shows it, `=1` always does; scripted runs (`RECOMP_INPUT_SEQ`, `RECOMP_MENU_TEST`) skip it. `frame_cap = display` is the display's refresh rate (`hle_window_refresh_hz`, Win32 `EnumDisplaySettings`; 60 if unknown).
    - **DDR's presets** (`ddr_judging_install`): Original Game = 60 Hz, adaptive 0, vrr 0, 1x, 4:3, smooth_scroll 0, instant_judge 0, exact_timing 0, low_latency 0, audio_sync 1. Modern PC = 144 fps (display rate until 2026-12-21, changed at the user's request), adaptive 1, vrr 1, 3x, 4:3, smooth_scroll 1, instant_judge 1, exact_timing 1, low_latency 1, audio_sync 1. `smooth_scroll` is now a live title option too ("Smooth note scrolling", `g_smooth_scroll`).
    - **Tested:** welcome screenshot; the Emulation tab marks Original Game, Modern PC (display 360 Hz) and Custom (the user's own file, `vrr = 0`) from three settings files; Space on the welcome's focused button applied Original Game to a copy of the user's settings, kept every other key, wrote `welcome_done = 1`, and the next start showed Original Game with all three DDR options off. 60 Hz saves as `frame_cap = adaptive`, as the menu always did.
  - **Xbox LIVE > New Account closes the game (2026-11-30): not a crash.** The game calls `HalReturnToFirmware` routine 2 to quick-reboot into the disc's `dashupdate.xbe` (launch data page: type 1, `\Device\CdRom0;dashupdate.xbe`, reason word 7, which I take to be the XDK's new-account signup). recompose has no recompiled image for it (`launch_map`), logs `has no recompiled image in launch_map` and exits with code 0. **Since 2026-12-15 (the user's request):** `ddr_new_account_install` (`src/main.c`, the same code as Ultramix 2) maps `dashupdate.xbe` in `RECOMP_LAUNCH_MAP` to `new_account_app` (`RECOMP_NEW_ACCOUNT_APP`) or, by default, this exe, so the game reboots; the next boot drops the dashboard's launch data page. The launched program gets `RECOMP_LAUNCH_DATA`, `RECOMP_GAME_DIR` and `RECOMP_RETURN_TO`; a user's own `dashupdate.xbe=` entry in `launch_map` wins. Also set from the in-game menu (Emulation tab, a text field: new recompose call `recomp_menu_add_title_text_option`, applied from the next New Account) and from the launcher ("Choose a program..." / "Restart the game instead", writing `titles/4B4E0019.conf`). Not built or played. Insignia lists the game (KN-025, 4B4E0019; https://insignia.live/games/KN-025, no feature details). recompose's `docs/xbox-live-guide.md` covers Insignia: accounts come from a real (modded) console registered with Insignia, backed up and imported (`disk.bin`), `syslink = nat`; checked only with Rainbow Six 3 on macOS, Windows not yet run. Not tried with this game.
  - **Audio and READY!/HERE WE GO!, 2026-11-30 (uncommitted):**
    - **Quiet audio:** the player's Windows volume mixer had the app turned down (confirmed by the user). In-game mix peaks -5..-10 dBFS (`RECOMP_AUDIO_METER=1`).
    - **Reverb:** the game's Sound Options REVERB presets describe I3DL2 rooms. recompose made the XAudio2 reverb with a mono input, which went to inf/NaN within a second (the reason this title had `RECOMP_AUDIO_REVERB=0`). Fixed in recompose `audio_output_xaudio2.cpp` (stereo input only; mono stayed inf with 7.1 on or off, stereo finite, reverb output -20 dBFS under the music). `main.c` no longer turns the reverb off. Draft report: `docs/recompose-issue-reverb-mono-input.txt`.
    - **HERE WE GO! replaying mid-song at 360 fps (my smooth-scroll override, not the game):** `sub_0002CEE0` copies the old beat position to `+0xC6D4` before writing `+0xC6D8`, and later code acts on what the song passed between them. Where `smooth_position` could not work out the exact position it left the game's value, rounded down to 32, which at 360 fps (~7 units a frame) is below last frame's exact one: the song went back a step and the start-of-song event fired again (2, 8, 20, 44 s in the test). Never at 60 fps, gone with `smooth_scroll = 0`. Fix: `+0xC6D8` never goes back by less than a beat (4096). Checked with dumps every 0.5 s at 360 fps: the text appears only at the start.
  - **Four fixes after the half-frame-rate one, 2026-11-30 (uncommitted):**
    - **Settings read from the wrong file (Show FPS "not saved"):** `ddr_judging_install()` read `instant_judge` at the top of `main`, before `xbox_MemoryLayoutInit` gives recompose the title ID, so the first read loaded `titles\default.conf` and kept it for the run. Moved after `xbox_MemoryLayoutInit` in `main.c`. **Any title code must not read a setting before that call.** The log's first `[CONFIG] settings from ... (title 4B4E0019)` line confirms it.
    - **Judging at the press broke the attract demo:** the demo stores each note's press ahead (press = note + 11 while the note is ~40 ticks off). The hooks now count a press only once the song time has reached it (`press_made`, with the play object kept by `sub_0002CEE0` in `g_play_obj_seen`; `sub_0002D6D0` compares with edx). Checked with demo frame dumps.
    - **Menu: counter and music:** recompose `hle_menu.cpp` counts frames only while the title is not held, and stops a new DirectSound clock (`hle_dsound_clock_pause` / `hle_dsound_clock_ns`, `hle_dsound.c`, used by both dsound files) while the menu is open. Not verified by script (the harness cannot close the menu). Draft report: `docs/recompose-issue-menu-sound-clock.txt`.
    - **Dark dancers:** each dancer is drawn with a self-shadow from a 1024x1024 LIN_F16 depth map (draw: shadow pass, Z scale 511.938, offset slope 1.7 / 0.4; then the model with SHADOWFUNC GREATER on stage 2; then the outline). recompose missed the float depth formats in `is_depth_format` (map never written) and in the combiner's `shadow_max`, and never applied the polygon offset. All three fixed (`D3DRS_DEPTHBIASSLOPE`/`FRACTION` host states, depth bias in `d3d8_states.c`). `RECOMP_D3D8_SHADOW_VIEW=5` now shows clean lit/shadowed areas; dancers fully lit. Draft report: `docs/recompose-issue-float-shadow-maps.txt`.
  - **Debug tab (in-game menu), 2026-11-30, uncommitted in recompose:**
    - **Input indicator** (`debug_input`): controller 1's D-pad, A/B/X/Y, Black/White, Back/Start, stick clicks and trigger pulls, as the title's last read saw them (`hle_input_last_read`, `hle_input.c`), drawn over the picture at every present by the menu's UI hook (`hle_menu.cpp`, `draw_debug_overlay`, which now also runs with the menu closed). A button lights on the first frame whose read saw it pressed. **Corner** (`debug_corner`, 0-3) and **Frame counter** (`debug_frames`, frames presented). In recordings, not in the title.
    - **Verified:** a scripted Left + A + B hold lit those three (frame dump); Debug tab screenshot; `config_smoke` passes. Not checked with a real controller.
  - **"Varied latency" video, 2026-11-30 (`ddr-variedlatency.mp4`, 360 fps, smooth scroll on):**
    - **Logger line to white hit flash, 129 matched:** 0 frames 26, 1 frame 65, 2 frames 33, 3 frames 4, 4 frames 1 (mean 1.14). A constant delay seen through a 60 fps capture comes out as 0, 1 or 2 frames depending on where the two events fall in their frames, so the 0-2 spread (96%) is the measurement's; only the 3-4 frame presses (4%) need another cause.
    - **The 21 combo (0:16):** frame 1022, flash the same frame. **The 29 combo (0:18):** logger at 1124, the left receptor's cyan "pressed" glow at 1128 (4), the GREAT and the combo at 1133, as the note reached the receptor. The cyan glow shows only for presses away from a hit (29 of them, mean 2.6 frames), so glow and flash are not the same measure.
    - **In-process at 360 (scripted presses):** the receptor glow does not appear for a press with no note near, so a pixel test cannot time the game's reaction.
    - **Real presses, measured in-process (`RECOMP_INLAT`, a 1 ms XInput thread timing each physical press against the title's read and the next present; the user's logs `inlat.log` (SDL3) and `inlat-xinput.log`):**
      - SDL3: 240 presses matched; press to present median 3.5 ms, p90 5.0, p99 8.3, max 9.1 (press to the title's read: median 1.0, max 5.0). XInput: 218 matched; median 3.6, p90 4.9, max 9.5. The two APIs are the same; SDL3 stays the default.
      - So recompose and the title deliver every timed press to the screen within 10 ms, under one frame of a 60 fps capture. The video's 0-4 frame spread is the capture's 16.7 ms quantization, the logger's own path (pygame, then the terminal drawing its line) and the display.
      - Not explained: 62 (SDL3) and 75 (XInput) presses the title saw as new with no new XInput press in the probe within 500 ms, and 13/24 matched to the previous press of the same button (~400 ms, the song's spacing). Either the probe missed presses or the input showed a release and press that XInput did not. The probe thread itself never stalled (no pass over 6 ms, `RECOMP_INLAT_GAPS`).
      - The probe was removed afterwards (TEMP-DIAG).
  - **Arrow pacing and late presses at 360 fps, 2026-11-30 (the user's `ddr-framepacing-highlatency.mp4`):**
    - **Presses:** logger line to receptor flash, 122 matched: 0 frames 32, 1 frame 58, 2 frames 27, 3 frames 3, 4 frames 1; mean 1.0 (first video: 2.33). The press before the 21 combo: logger at video frame 1034, down receptor lit at 1037 (3). At 360 fps the game reads the pad once a frame, 360 times a second (`RECOMP_INPUT_LOG`), and recompose samples SDL at the read, so neither the input path nor the game holds a press back; the 0-4 frame spread is the logger's, the display's and the capture's. Windowed, Windows composes every frame (DWM); fullscreen avoids that.
    - **Presentation at 360:** present intervals even (sd 0.6-0.75 ms), no stalls in play; uncapped, Present waits ~1.7 ms for the display (the 2-buffer flip chain holds at most one frame; `SetMaximumFrameLatency(1)` changed nothing, not kept).
    - **Why the arrows stepped:** `sub_0002CEE0` (once a frame in play) turns the sample position (`sub_00031B90`) into +0xC6D0, whole 1/150 s ticks, and +0xC6D8, the beat position the notes are drawn from (4096 a beat; `sub_0002CD60` through the BPM table at +0xC36C, which drops the low 5 bits). The position moves in steps of 32 (1/128 beat, 2 lines of 480 at this speed): at 60 Hz the arrow y went 2, 2, 2, 4; at 360 Hz an arrow moved only ~69 times a second. Found by probing the quad adders (`sub_0003C870` via `0x51584` ← `0x51BFA` ← `0x51F9D` ← `0x268C6`, note loop `sub_00051DB0`, current position `[obj+0xC6D8]`). `[0x43E274]` is the frame time in whole ms.
    - **Fix (title-side, `src/recomp_manual.c`):** `sub_0002CEE0` wraps the lifted body (`sub_0002CEE0_gen`, the lifter's wrap form), then recomputes +0xC6D8 alone from the exact sample position: the same BPM segment for the game's tick, the tick's dropped fraction, no 32-unit rounding. The tick clock (+0xC6D0) and everything derived from it stay the game's. `smooth_scroll` (title default 1 in `g_title_settings`; `RECOMP_SMOOTH_SCROLL=0` for the console's steps).
    - **Measured:** arrow y per frame at 60 fps 2.2-2.6 px (mostly 2.3/2.5) instead of 2/4; at 360 fps every frame moves (sub-pixel), with ~0.2 px variation from the 1.45 ms ADPCM block the sample position advances by. Game Mode `gm15` (60 fps, no crash) and Training `tr360` (360 fps) clean.
    - **Not checked:** how it looks and feels to the user, and judgement (unchanged code; +0xC6D8 now differs from the game's by under 1/128 beat).
    - **Bars frozen at the song's start, READY! skipped: fixed 2026-12-10 (the user's `ddrultramix-barbug-recomp.mp4` and `-xemu.mp4`, Training, ABSOLUTE).** The wrapper keeps the position from going back by less than a beat (the 360 fps HERE WE GO! replay, see the comment in `sub_0002CEE0`). A song starts with last frame's position +0xC6D4 at 0, and a chart that starts less than a beat before beat 0 (ABSOLUTE at -4000, .59 at -1056; read with a temporary per-frame log, removed) was held at 0; that 0 became the next frame's +0xC6D4, so the bars stood at beat 0 through the lead-in while the song timer ran (~0.75 s in the video), and the READY! event was passed over, HERE WE GO! shown from the start. Isolated by switching settings one at a time: only `smooth_scroll = 0` brought READY! back; `fast_loading` and `audio_sync` made no difference. **Fix:** the hold applies only when +0xC6D4 is the value the wrapper wrote the frame before (same play object). **Measured:** ABSOLUTE at 60, 360 and uncapped: READY! with the bars scrolling in, then HERE WE GO!, as on xemu; across ~44 s of song the position went back only at the start (0 to -3999); .59 at 360 for 47 s: READY! and HERE WE GO! once each. Not seen by the user yet. Training menu path: `14000:start`, `down` x4 from 17000, `20000:a`, `22500:right` (ABSOLUTE; none for .59), `25000:start`.
  - **"D3D11 halves the frame rate after a song", 2026-11-30 (the user's `D3D11.mp4`, `Vulkan.mp4`):** not the renderer. Both videos show "30.0 fps cap 30" from start to end, during the song too, and the settings file said `frame_cap = 30` (the slider or F10 had set it). The Renderer choice applies at the next start, so both videos drew with D3D11. The game never asks for 30 (no title-interval line in any run). The file was set back to `adaptive`. `gm14` (D3D11, default cap): 60 fps before, during and after the song.
  - **Menu rework, 2026-11-30, uncommitted in recompose:**
    - **Tabs:** Display, Emulation, Controls, Picture, and Mouse only when the title wants it (`mouse_tab`; this title sets `mouse_tab = 0` in `g_title_settings`). The Frame rate tab is gone: VRR is on the Display tab, frame interpolation under Display > Advanced.
    - **Frame interpolation removed for this title (2026-12-01, the user's request).** It drew made-up frames between 60 Hz ones; this game draws at whatever the Frame rate slider sets, so it added only a frame of lag (and applied only after a restart, so changing it showed nothing). recompose now has a title setting `frame_interp_option` like `mouse_tab`: at 0 the menu's row is not drawn (`interp_row`, `hle_menu.cpp`) and `hle_d3d8_interp_init` ignores `frame_interp` from the settings file, logging `[INTERP] frame_interp = N ignored`. `RECOMP_FRAME_INTERP` still turns it on for a test. This title sets `frame_interp_option = 0` in `g_title_settings`. Checked with a settings file at `frame_interp = 2`: the log line appears and no interpolation starts.
    - **Emulation > Adaptive** (`frame_adaptive`, `RECOMP_FRAME_ADAPTIVE`; default on): at 60 and 30 Hz a frame that misses its vblank is shown at once; off, it waits for the next vblank as on the console. The low-latency frame start runs only with it on at 60. `RECOMP_FRAME_ADAPTIVE=0` held 60.0 fps (`strict`).
    - **Controls tab:** controller 1's 24 inputs, a keyboard and a controller column; choose one and press a key or button (Esc or 5 s cancels, Delete clears); left and right stick dead zones and a trigger dead zone (0-50%); Reset to defaults. Saved to `%APPDATA%\xboxrecomp\titles\4B4E0019.input.json`, this game's own file, which the input layer reads first. New input-layer API in `input_bindings.c/.h` (`recomp_bindings_text/bind/capture/save/reset`, `get/set_tuning`); the file gains `deadzone_right` and `trigger_deadzone`.
    - **Verified:** a temporary self-test bound A to K and D-pad up to the pad's A, set the dead zones and saved; a second run loaded the file and the tab showed them (`ctl1`, `ctl2`); the test file was deleted afterwards. Screenshots of the Display, Emulation and Controls tabs. `config_smoke` passes.
    - **Not tested:** capturing a real key or button press (the test window cannot take the keyboard focus).
  - **Game Mode's song start crash: fixed 2026-11-30 (title-side, seeds).**
    - **Path:** title, START, GAME MODE, Single, Heavy, How to Play, then the song (A at 21, 25, 29 and 33 s).
    - **Symptom (before):** about 1 crash per 1-3 runs, at a different site each time (a bad jump through `sub_001048E0`'s switch to `0x00104837`, or garbage pointers in the heap allocator `sub_0009D590`/`sub_0009DD0B`/`sub_0009C3A6`, `sub_00017100`, `sub_00063D30`), after ABI reports of esi off by +-3 in the heap free chain.
    - **Cause:** game-screen handlers that were never lifted. Each screen object holds its handler at `[obj+0]`, and `sub_00011090` calls it (`call eax` at `0x000110C3`). Game Mode's screens use `0x00046420`, `0x0004AF10` and `0x000401C0`. The disassembler had folded them into the function before them (they follow `int3` padding), so each call was "[ICALL] unresolved call target", skipped, and left the stack 4 bytes off (`[ABI] sub_00011090: ... esp +8, expected +4`). The heap corruption and the crashes followed from that.
    - **Fix:** `config/seeds/4B4E0019.json` gains `0x00046420`, `0x0004AF10` (from the run logs through `tools.seed_from_log`), `0x000401C0` (also seen) and `0x0001BF20` (found by scanning for `mov [eax], imm` after `call 0x00011000`, the screen allocator, and for pushes of addresses that follow `int3` padding; not yet seen called). Then `recompile.py --from disasm` and a rebuild.
    - **Verified:** 9 Game Mode runs since the seeds (`gm4`-`gm13`; the last 7 with all four seeds) without a crash, 0 unresolved calls, and only the 8 known ABI reports. `gm11` reached the song's result screen. A Training run is clean too.
  - **Challenge Mode's mission select crash: fixed 2026-12-01 (title-side, seed `0x0001EBB0`; the user's video and log).** A few seconds on the mission list, when the background movie changes (`Partition5\jrotla.xmv` opened after `jftrnb.xmv`), the screen task list (`sub_00011090`, `call eax` at `0x000110C3`) calls `0x0001EBB0`, registered by `mov [eax], 0x1EBB0` after `call 0x00011000` at `0x0001ECB1`. It follows a jump table, so the finder missed it: `[ICALL] unresolved call target 0x0001EBB0`, then `[ABI] sub_00011090: ebx esi edi esp-too-high` (esp +8 for +4, edi 0x004FF8F0 -> 0x00FE0960...), and the caller `sub_00059AC0`'s `edi = 0x004FF8F0` reached `sub_000121A0` as 0x004FF8F7; its `sub_00063D30(esi = edi+0x2FC)` read `[0x4FFBF3+0x24]` = 0xF8279000 and faulted. The `esi` reports for `sub_000FD6C0`/`33CB0`/`FD560`/`FD490`/`FE4E0` just before it came from that shifted state. **A scan** (every `mov [..], imm` / `push imm` in .text that is a code address and not a known function start) found only five: `0x0001EBB0`, and `0x0009A9D4` (inside the function at `0x0009A9D1`, pushed as a constant), `0x00090020` (a constant), `0x000C82C0`/`0x000C8EEF` (C runtime exception handling) -- none of them callbacks. **Verified:** `--from disasm` (7,957 functions), rebuilt; Challenge Mode, mission list on Challenge 2 for ~70 s through the same movie change: no crash, no unresolved call, no `sub_00011090` report.
    - **Root cause in recompose (draft report `docs/recompose-issue-function-after-parked-table.txt`):** `_find_function_end` steps over a jump table after *any* unconditional jmp. `sub_0001E8F0` ends in a tail call (`jmp 0x11080`), `mov edi, edi`, then its switch table (dispatch at `0x0001E921`, all cases before the table), and `0x0001EBB0` starts right after; the walk decoded on to `0x0001EC96`'s ret, so `_pass_imm_ref_targets` refused the target as covered (instrumented: every other test passed). A patched copy of `tools/` (continue past such a table only if `max_target >= table end`) finds `0x0001EBB0` and also **`0x00078410`** (the one entry of a vtable at .rdata `0x001CFC94`, hidden inside `sub_000781D0`), now seeded too (7,958 functions). Its other effects on this title: 27 ends move earlier, losing only int3 padding, byte index tables or those two functions. tools/disasm's 147 tests pass with it; a new test for the shape fails without it. recompose itself is unchanged.
  - **Vulkan renderer built, 2026-12-07 (the user's report: Renderer = Vulkan said "drawing with Direct3D 11").** The build had no Vulkan backend: no DXC headers when it was configured, so recompose built Direct3D 11 only and `rhi_select_backend` fell back to it. With the user's OK, Microsoft's DXC v1.10.2611 (`dxc_2026_11_26.zip`, 32,522,444 bytes, SHA-256 c3a3a2ae487b80907671eb2b141749a875fe316f50de228d1bf20eb96374f113, both DLLs Authenticode-signed by Microsoft) was unpacked into recompose's `third_party/dxc` (git-ignored). Reconfigured with `-DXBOXRECOMP_VULKAN=ON` (found on its own after that). This repository's CMakeLists copies `dxcompiler.dll` beside the executable after each build (the backend loads it from there first, then from recompose's folder). **Tested:** RX 9070 XT, Vulkan 1.4, IMMEDIATE present mode; attract mode 75 s in each renderer at 60: 0 failed or skipped draws, static screens identical to D3D11 (mean difference 0.0), moving ones differ only by moment; uncapped demo song ~1,010-1,230 fps (Vulkan) vs ~780-1,010 (D3D11). The user's `renderer = vulkan` now starts Vulkan (menu: "drawing with Vulkan"). Not tested: a whole song played by hand, Challenge Mode's movie screens, exclusive fullscreen (D3D11's; Vulkan stays borderless). recompose: the menu now offers Vulkan only in a build that has it (`rhi_backend_built`, `rhi.c/.h`; `hle_menu.cpp`, Windows and Mac rows); the hidden case was not built and seen.
  - **Resolution changes while running, 2026-12-07 (the user's request; recompose, generic, uncommitted; draft `docs/recompose-change-live-resolution.txt`).** The menu's Resolution no longer waits for the next start: it calls `xbox_D3D8SetResolutionScale`, and the device applies it at its next present (`rescale_apply` at the top of `present_scene`, on the drawing thread, not during an interpolated frame; a held title's re-presents count). The scene, its depth, and every render target, depth texture, cube target and standalone render/depth surface made at the scale are remade at the new size under the same D3D8 objects. recompose keeps live lists for this (`d3d8_resources.c`, `rt_slot`/`live_slot`/`own_image`), and `d3d8_surfaces_retarget` moves every surface over a remade image and remakes its views. `d3d8_rescale.c` (new) copies colour across (box average when shrinking by a whole factor, nearest otherwise) and clears depth to 1. After that it rebinds the target, the stage views and the viewport. **Tested (temporary `RECOMP_RESCALE_TEST` trigger, removed):** Vulkan 640x480 window 3→1→4→2→1x, D3D11 1324x993 window 3→1→4→2→3x, and Vulkan with the menu open (held) 3→1→4x. Each logged "resolution changed" with 2-6 offscreen targets remade, 0 failed draws, every frame correct. 1x visibly soft, 2-4x sharp. The paused picture behind the menu carried over. A demo close-up (one-player arrows on the left) looked like a zoom at first; it is the game's own camera. Not tested: hand-played song across a change, Challenge Mode movies, MSAA targets (start black after a change), Android (its own menu still applies at start). `tests/d3d8_smoke`: d3d8_smoke, states, final_default pass; d3d8_a8 fails 339 checks in its shader/combiner draws (RHW draw included, which uses nothing changed here), so not caused by this change; not bisected.
  - **Texture filtering and Post-processing while running, 2026-12-07 (the user's request; recompose, uncommitted).** Texture filtering (anisotropy) said "(next start)", but it is read on every draw (`d3d8_states_apply_sampler` builds each stage's sampler from `d3d8_display_policy()->anisotropy`, cached by description). New `xbox_D3D8SetAnisotropy` (`d3d8_display.c`, `d3d8_xbox.h`) sets it and the menu calls it; the note and its "Restart now" count are gone. Post-processing already applied at once (`xbox_D3D8SetPostSoften`, read per draw). **Tested (temporary `RECOMP_FILTER_TEST` probe, removed), D3D11, attract mode 60 s:** Off → 16x → Off → 16x → Off. Every linear sampler apply turned anisotropic after 16x (4.9M) and none after Off (4.6M linear), including into a held menu. **DDR never draws what Post-processing changes:** 0 draws sampling a screen copy in logos, title and demo song (the soften pass needs a title that copies its screen and draws it back). Not checked: Challenge Mode, results, menus. No picture comparison for anisotropy (mostly 2D stages). **Then hidden (the user's OK):** new generic title setting `post_soften_option = 0` (`RECOMP_POST_SOFTEN_OPTION`, `hle_menu.cpp`) leaves the row out; `src/main.c` sets it. The stored `post_soften` is untouched and still read by the device. Menu screenshot (`RECOMP_MENU_TEST`): Texture filtering, then Advanced.
  - **Output filter, 2026-12-08 (the user's request: "an output resampler" with nearest, bicubic, bilinear, area; recompose, generic, uncommitted).** Where the softness comes from: the game picks each texture's filter itself (mostly linear) and recompose follows it, apart from forced anisotropy. The frame is then scaled to the window once, in `d3d8_display_resolve`: TAPS x TAPS bilinear samples, plain bilinear when the window is larger than the scene, a box average when supersampled. New setting `output_filter` (`RECOMP_OUTPUT_FILTER`): `bilinear` (default, unchanged), `nearest` (Load at the pixel centre's texel), `bicubic` (Catmull-Rom, 9 bilinear fetches), `area` (coverage average: one bilinear sample placed by each texel's share, `t = e + clamp((at - e) / ratio, ±0.5)`). Bicubic and area apply only when magnifying (ratio < 1); otherwise they take the box, which is the area average there. It is passed in the old `pad1` constant (`filter`), so there is no shader rebuild. `xbox_D3D8SetOutputFilter` / `xbox_D3D8OutputFilterFromName` (`d3d8_xbox.h`). Display tab row "Output filter" with a tooltip, saved with `recomp_config_set_title_key`, applied at the next present. **Tested:** Vulkan, `RECOMP_RES_SCALE=1`, window 1324x993 (2.07x up), every frame drawn by each filter. On the static BEMANI screen the edge-step p99 was bilinear 37, bicubic 51, area 65, nearest 91. Zoomed crops show square pixels (nearest) and square pixels with even edges (area). D3D11 bicubic compiles and draws, and the menu row shows. **Note for the player:** at 3x in a ~1032-line window the scene is larger than the window, so only Nearest differs from Bilinear there (and it drops the supersampling). Not tested: switching in the menu by hand.
  - **Background movie raced after the menu closed, 2026-12-08 (the user's `ddrultramix-background-bug.mp4`; recompose, generic, uncommitted).** The menu holds the title at its Swap, but recompose went on delivering the 60 Hz vblank interrupt to the held title. The game paces its XMV backgrounds by the vblanks its ISR counts, so after the menu closed it decoded the backlog: attract mode with the menu open 10 s, 157 and 182 pictures in the two seconds after closing (normal 30 a second), which matches the video. Found at run time (`RECOMP_XMV_HASH=1` lines timestamped, a clock-read count per second): the TSC is the clock the game reads (~1,400 a second, 60 a second during the hold, from the ISR); QueryPerformanceCounter, system and interrupt time are not read. **Fix:** new `src/platform/guest_clock.c/.h`, a guest clock that is the host counter less every menu hold (`xbox_guest_clock_pause`, called by `recomp_menu_set_open` beside `hle_dsound_clock_pause`). While it is stopped, `kernel_vblank_tick` releases the flip gate but raises no vblank interrupt. Everything the title can read as time also runs on it: `KeQueryPerformanceCounter`, the TSC, `KeQuerySystemTime`, `KeQueryInterruptTime` (and the `KeInterruptTime` data), `KeTickCount` (now advanced from the counter in whole ms rather than `GetTickCount`'s 15.6 ms steps), `QEMU_CLOCK_VIRTUAL` (the APU's `XGSCNT` on the native audio path, the NV2A PTIMER) and the MCPX counter the ack thread ticks. With the menu never opened, every value is what it was, except `KeTickCount`/interrupt time's finer steps. **Tested:** attract mode, menu held 10 s (temporary auto-close, removed): before, 151-183 pictures a second for 2 s after closing; vblanks withheld, 18 then 30 a second. The clocks alone (vblanks still delivered) did not fix it (157/182). Without the menu: 30 a second throughout, the same 8 known ABI reports. Not tested: the Select Music screen of the video, a song paused mid-play, Android (its menu does not call any of this), the window-in-background hold (`HOST_SUSPEND_BACKGROUND` does not stop the clock either).
  - **Training-mode clap cut off by the next one, 2026-12-08 (the user's `ddrultramix-clap-bug-recomp.mp4` and `-xemu.mp4`; recompose, generic, uncommitted).** How the game plays it (`RECOMP_DSOUND_PLAY_LOG=1`, Training with ASSIST 4): a pool of 11 buffers (16-bit stereo, 22,050 Hz, 19,008 bytes = 216 ms). For a clap it takes a buffer whose GetStatus is not playing: Stop, SetCurrentPosition 0, Play. When GetStatus says a clap has ended it Stops it and clears its data (SetBufferData to nothing), which retires recompose's slot, and the next clap gets the same slot. **Cause:** the host plays each sound behind the model by the pre-roll and the device's latency, so at the console's end ~6 submissions (~100 ms) of the clap were still queued. The XAudio2 backend's `recomp_audio_output_release_voice` destroyed the voice with them (its comment: "not drained here yet"; the SDL backend drains). So every clap lost its tail, cut as the next began. **Fix (`audio_output_xaudio2.cpp`):** release drains as SDL does. The voice moves to a draining list (64) and plays out what it holds, destroyed once XAudio2 reports nothing queued (`reapDraining`, at each release and submission). The slot makes a new voice at its next submission. A submix being remade first lets go of draining voices sending to it, and shutdown destroys them. `RECOMP_AUDIO_DRAIN=0` cuts as before. **Tested (temporary counters, removed):** Training, .59, ASSIST 4, cap 360: 150 of 150 releases had sound queued (935 submissions, all thrown away before); drained voices played every frame they were given (SamplesPlayed = submitted); at most 3 draining at once; no dropped or refused buffers, the same 8 ABI reports. Not heard by me (no loopback recorder here); a stop in the middle of a sound now also plays out what was queued (~100 ms), as on SDL. **Also seen:** the game fires a clap on every frame a note is in its window: 1-2 per note at 60 fps, 3-4 at 360, ~11 uncapped (it takes a new pool buffer each time, so they stack). Fixed by `clap_once`, next bullet.
  - **Assist claps stacking at high frame rates, 2026-12-08 (the user's request; title repo, `recomp_manual.c`, uncommitted).** The trigger is `sub_0002C1B0` (esi = play object, once a frame): it takes the first player p with `[obj+0x24+16p] == 2`, chart `[obj+0x28+16p]`, count `[obj+0x64+4*chart]`, notes from `obj+0x6C+chart*0x6180` (12 bytes: +0 arrows, +4 tick), and claps for the first note with arrows where `prev+5 <= t <= cur+5` (cur `[obj+0xC6D0]`, the song tick at 150 Hz; prev `[obj+0xC6CC]`, last frame's). Both ends inclusive, so a note on the boundary claps in two frames, and above 150 fps cur often does not move and the note is in the window again every frame. **Fix:** a wrap (`g_clap_once`, option "One assist clap per note", key `clap_once`, default on in `main.c` and the modern preset, off in the original preset; `RECOMP_CLAP_ONCE` overrides) clears the arrows byte of the notes at exactly `prev+5` (already clapped last frame) before calling `sub_0002C1B0_gen`, and puts them back after. The window becomes `prev+5 < t <= cur+5`: each note once, whatever the frame rate. The beat ticks (0x26/0x27) and sound 0x35 in the same function are untouched. **Tested (Training, .59, ASSIST 4, 60 s):** off at 360: 206 claps for 77 notes (21 x1, 3 x2, 33 x3, 20 x4). On: 360 82 for 79 (76 x1), 60 80 for 77 (74 x1), uncapped 81 for 77 (75 x1). The few left are the same at every rate: two Plays in one frame at ~29.4 s and a second at the first clap (~22.4 s), so from the chart or the song start, not the frame rate. Not heard by the user yet.
  - **Assist sounds late under Audio sync, 2026-12-08 (the user's `ddrultramix-metronome-clap-delay.mp4`; title repo `recomp_manual.c` plus a getter in recompose `hle_dsound.c`, uncommitted).** With `audio_sync` on the song tick follows the heard cursor (raw less the output lag), but the clap and metronome started at that tick are heard a lag after their Play, so they landed one lag after the note. Measured (Training, .59, ASSIST 4, cap 360, claps timed from the song's 44,100 Hz Play): 89-92 ms later with audio_sync on than off. **Fix:** recompose `hle_dsound_heard_lag_ms()` returns the smoothed lag the last cursor read was moved back by (0 with audio_sync off). The `sub_0002C1B0` wrap moves +0xC6D0 and +0xC6CC forward by that lag in whole ticks (lag * 0.15, rounded) for the call and puts them back after, so the clap and the beat ticks (0x26/0x27, `sub_0002CD60` on the same ticks) start the lag early. It remembers last frame's moved end and starts the next window there, so a lag that drifts by a tick neither repeats nor skips a note; a falling lag holds the window shut until it catches up. No option of its own: it follows Audio sync. **Tested:** claps against the music, audio_sync on vs off: 360 fps mean +1.8 ms (-2..+5), 60 fps median 0 (+-17, one frame); same clap counts as off. The metronome was not on in the test script (no 0x26/0x27 Plays), so it is covered by the same shift but not measured. Not heard by the user yet. Seen while testing: at 60 fps claps are ~22 ms later against the music than at 360 with audio_sync off too (frame granularity and when the tick is read); not changed.
  - **Edit Mode scroll too fast at high frame rates, 2026-12-08 (the user's `ddrultramix-fastscroll-xemu.mp4` and `-recomp.mp4`; title repo `recomp_manual.c`, uncommitted).** The xemu video's scroll step lasts 16 frames of its 120 fps capture (8 game frames, 133 ms); here uncapped (~1,100 fps) about 2 capture frames. **Found** by RAM dumps on consecutive frames (`RECOMP_RAM_DUMP`) and a write watch (`RECOMP_WATCH_WRITE=0x004FE8FC:2`): Edit Mode's object is at `0x004FE850` (`sub_0007B290` returns it); moving the cursor (`sub_0007ED50`) sets the 16-bit offset +0xAC to +-0x20 and byte +0xAE to 4; `sub_00079AC0`, once a frame, calls `sub_0007BCB0` (or `sub_0007BCF0` when `[esi+0x17]` is set), which moves +0xAC toward rest by `[+0x15] * [+0xAE]` px, and `sub_0007BA40` (also called at `0x000793A2`), which steps bytes +0x7D and +0x2C by 1-2 by mode `[+0x15]`. **Fix:** wraps of the three. The scroll steppers are called with +0xAE set to the whole pixels due at 60 Hz since the last frame (guest clock, `xbox_KeQueryPerformanceCounter`; remainder kept; a gap of more than 6 frames counts as 1), +0xAE put back after; BCB0 does not clamp, so a step past 0 is stopped at 0. `sub_0007BA40` is called once per 60 Hz frame passed. A wrapper that calls the lifted body 0 or 2+ times must keep the guest stack right: the body's `ret` pops the return address the caller pushed, so `call_body()` pops it for a skipped call and pushes it again before each extra one (the first version did not; fixed the same day, re-measured the same). No option (a frame-rate fix). **Measured (write watch, scripted: Edit Mode, New Data, .59, Single, sample YES, Light, Right into the chart, Down, Down, Up):** 360 fps 119-131 ms in 1 px steps, uncapped 120-130 ms in 1 px steps, 60 fps 4 px a frame (107-128 ms; the watch's own traps make the odd long frame). `sub_0007BA40`'s animations were not triggered by the script, so not measured. Not seen by the user yet. Menu path for scripts: start, 6 downs, A, A (New Data), A, A, A (sample YES), A (difficulty), then Right moves from the tool menu into the chart (B and Back ask to leave, Start opens settings).
  - **Edit Mode's input counted in frames, 2026-12-10 (the user's `ddrultramix-editmode-frameratebug.mp4`; title repo `recomp_manual.c`).** `sub_0007ED50` (once a frame in the chart) counts in calls: `[0x005203EC]`, the right trigger held (marker set at 0, all markers cleared past 30); +0x98 (added to by the caller at `0x00079E78`), an arrow held (freeze arrow from 24); left stick up/down, one measure a call; `[obj]`, 10 calls to wait after the tool menu. Uncapped, a marker was cleared ~20 ms after it was set, the jump crossed the chart in ~45 ms and a 150 ms tap placed a freeze arrow. The 2026-12-08 wrap of `sub_0007BA40` also had a fault: ED50 refuses input while +0x2C is between zoom levels (`& 0xF`), but BA40 no longer stepped in the same frame, so a held right stick went from level 1 to 4 (or 4 to 1) at once and the middle level could not be reached. **Fix:** ED50 runs once per 60 Hz frame of the guest clock, or at once on a frame with a new press (pad record `0x0041AE48` + port * 0x9C: pressed buttons +0x14, pressed analog +0x1E; the next run is then due that much later), and BA40 and +0x98 in the chart step with it. `edit_ticks()` takes a frame of 0.9-1.1/60 s as exactly one, so jitter at 60 fps cannot give 0, 2. Same clock: `sub_0007D710` (QUANTIZE, +0x71, 8 calls), `sub_0007D0C0` (flash bytes +0xC8) and, inside `sub_0007A660`, the wait before recording (+0xB0, 120 frames, play type SAVE INPUT) and the fade +0xC6. **Measured** (one script, the object read from outside with ReadProcessMemory every ~1 ms; build before at 60 / before uncapped / now uncapped; now at 60 and 360 agree too): trigger held, marker cleared after 517 / ~20 / 527 ms; zoom in 517 / 384 / 518 ms and out 649 / 783 / 650 ms; left stick 500 ms 30 measures / the whole chart / 30; tap of 150 ms no freeze / freeze / no freeze; wait before recording 2,001 / 95 / 1,984 ms; QUANTIZE 133 / not usable / 126 ms. The flash +0xC8 and the fade +0xC6 were not triggered by the scripts. Not seen by the user yet. Script path as above; in the chart: rt marker, black edit menu, white sequence menu, start plays, lstick up/down jumps, rstick up/down zooms.
  - **Two copies running at once, 2026-12-10:** the title opens `x_data_US.bin`, `music_US.sng` and `VCLIP*.BKT` with share 0, so the second copy gets a sharing violation: wrong arrow textures, and the song list starts at Abyss, without .59. Run tests one at a time.
  - **Screen transitions too fast at high frame rates, 2026-12-08 (the user's `ddrultramix-transition-bug.mp4`; title repo `recomp_manual.c`, uncommitted).** The user chose fixing animations one at a time over holding menus at 60 Hz. **How a transition works:** `sub_00030980` (also `0x0003AE04`, mode 1 always) starts one on the renderer object `0x004FF8F0`: mode +0x1A44 from a counter cycling 0-5 (`[0x00520154]`), length +0x1A48 (1.0 s), start +0x1A4C (seconds of the game clock); +0x1A50 asks for a snapshot of the old screen into the 512x512 texture +0x1A40 (the scene renders to the 640x480 texture +0x1A3C). The frame (`sub_000121A0`, from `0x00059C88`) computes t from the game's clock (`sub_00050710`: QPC to whole ms in `[0x0043E270]`, the frame's ms in `[0x0043E274]`, frame count `[0x0043E27C]`) and blends the snapshot over the new screen at 1 - t: time-based, the same at any rate (mode 0, measured equal at 60 and uncapped). Modes 1-5 also call `sub_00012B50` each frame while 0 < t < 1: it draws the snapshot into the scene target, again at alpha 0.5 moved by v = frame ms * factor (slides; mode 5 a zoom turned 0.0349 rad), and copies it back to the snapshot. The move is time-scaled, the half blend and the 2 degree turn are per frame: uncapped the old screen smeared and spun away in a fraction of the second. **Fix:** a wrap of `sub_00012B50` runs it once per 60 Hz frame of the guest clock (0 or more times a frame, through `call_body`), each time with `[0x0043E274]` set to 16-17 ms (carried), put back after. **Measured:** screenshots every 100 ms through six transitions (Training, Back, x3: modes cycle) at 60 and uncapped: the same stages at the same moments, and the 1 s fades unchanged. Not seen by the user yet. Other frame-counted menu animations may remain (not surveyed).
  - **The dancer's trail too short at high frame rates, 2026-12-08 (the user's `Replay 2026-12-08 19-29-53.mp4`, ANALYZE; title repo `recomp_manual.c`).** In play, the background effect `sub_0006B4D0` (object in ebp; mode +0x148) draws the dancer into the 640x480 target +0x11C over last frame's copy +0x120 (two quads: alpha replaced, then RGB blended by it), shows +0x11C on the main target, and when +0x15D is set calls `sub_00069BE0` (eax = object): it copies +0x11C into +0x120 under texture factor alpha +0x13C (0xB2, ~0.7). That copy is the trail, faded once a frame, so at 360 fps it faded six times as fast and its ghosts sat 1/360 s apart: a short smear. **Fix:** a wrap of `sub_00069BE0` runs it once per 60 Hz frame of the guest clock (`frames_60`, `call_body`), at most once a frame (a second copy would be the same picture); frames between draw the dancer over the same copy. **Checked:** ANALYZE at 60 and 360, screenshots every 150 ms: spaced ghosts behind arms and hair at both rates. Whether the dancer appears at all, and where, differs between plays at any rate (the game's own pick, seen at 60 as well), so not part of this. Not seen by the user yet.
  - **What else counts frames: a survey, and Fast loading, 2026-12-08 (the user's question, then their request for an option; title repo `recomp_manual.c`, `main.c`, uncommitted).** **How surveyed:** (1) scripted tours at 60 and uncapped with a screenshot every 0.5-1 s (`RECOMP_PRESENT_DUMP_EVERY_MS`): Training and a song, Game Mode (Caution, Select Style, Difficulty, instructions, song wheel, song, FAILED, results), Workout, Challenge, Records, Options and back; (2) the same at 50 ms with a per-pixel motion map per second, uncapped against 60 (scratch `motion.py`; flags anything changing faster uncapped); (3) guest RAM on 4 consecutive frames with a 60 ms sleep before the last (a temporary recompose hook, `RECOMP_RAM_DUMP_AT_MS`, removed), looking for values that step the same per frame whatever its length, or ease by a fixed fraction. **Result:** the game keeps time almost everywhere (the clock `[0x0043E270]` is read at 474 places; the frame count `[0x0043E27C]` only incremented); the menus, Records' movie, the song's wipe, READY/HERE WE GO, FAILED and results matched. Only RAM hits: sprite-pool indices (`0x00536E30 + n*4`) and resource stamps. **What counted frames:** the song start. The scene `sub_00020990(states, slot)` (called from 8 places: every way to play a song) draws the title card each frame and takes one step a frame through states 1 (`sub_0006F390`, the load, 64 steps), 2 (`sub_00020380`, stage set-up, 27), 3, 4 (`sub_0002C5C0`, waits for the music to buffer or ~0.5 s); at 60 the card stayed ~1.6 s, uncapped ~0.1 s. **Fix:** the three step functions are wrapped (`load_steps`): one run per 60 Hz frame of the guest clock (0 or more a frame) at any rate, or with **Fast loading** (Emulation tab, `fast_loading`, RECOMP_FAST_LOADING; default off, Modern PC preset on, Original Game off) as many as fit in 8 ms of the frame until done. Wrapping the whole scene instead was tried and dropped: a skipped call also skips drawing the card (it flickered black uncapped). `sub_0006F390` is also the loader of another scene (`0x00031763`, `[0x0052015C]`, 9 steps at start-up). **Measured (game clock, 60 / uncapped, fast off):** load ends 27,721 / 27,683 ms, stage 437 / 425 ms; state 4 still 234 / 25 ms (the music stream is filled a piece per frame elsewhere; left alone), so the card is ~0.2 s shorter uncapped. Fast on: the song starts ~0.9 s sooner at 60, ~1.4 s uncapped. 30 fps matches 60. The other loads (start-up, back to the main menu) took the same time at both rates. The Emulation-tab row itself not seen in a screenshot (the test menu cannot scroll to it). **Found on the way, not from this change:** with `RECOMP_FPS_CAP=30`, 2-3 of 4-6 starts stay black after Start on the title (from ~1 s after the press; never reach the main menu: no menu sounds, its 512x512 target never made), also with these wrappers and the transition one bypassed. Fixed the same day, next bullet.
  - **A second frame-rate survey, 2026-12-12 (the user's question after Ultramix 2's; title repo `recomp_manual.c`, re-lifted with `--from lift`).** **How:** (1) every reader of the frame's ms `[0x0043E274]` disassembled (30 functions, through a scratch copy of Ultramix 2's `show_function.py`): floats scaled by it are right at any rate, integer timers add it; one rounds. (2) The XBE's writable sections, then all guest memory, sampled from outside (ReadProcessMemory, ~2 ms; per dword the total change) at 60 and uncapped during the attract demo and a held song-wheel scroll: hits were render-state caches (`0x00501098`, state 0x3B, changes inside each frame), matrices near `0x00500000`, sprite pools, the stack. (3) Frames every 20-50 ms at both rates: results (letter roulette, count-up, fade), judgements and combo, a song to FAILED. `[0x004FF928]` (blinks tested on bit 4, `sub_0003E350` and others) stays 0. **Found and fixed:**
    - **Life gauge** (`sub_0002DF40`, from `sub_00020990`, arg the play object `0x001E9B28`): life +0x129A4 (+p*0x61C0, 0-1000) is worked out again each frame; the shown value +0x129A8 moves toward it by gap * frame ms * 3 / 1000 (6 under 280), whole numbers, at least 1 a frame, so uncapped it jumped. Now it runs once per 60 Hz frame of the guest clock (`edit_ticks`, `call_body`), each with frame ms set to 16-17. **Measured** (Training .59, X tapped every 150 ms, life read every ~1 ms): a change of 20 or more settled in a median 350 ms at 60, 26 ms uncapped before, 350 ms uncapped after; under 20, 166 / 0 / 168 ms. A Game Mode song with no input still fails uncapped (22 BOO, as at 60) and reaches the results.
    - **Held-button repeats** (timer pool `0x00502B70`, 16 of: on, interval, start; started by `sub_000506C0`, eax timer, ecx ms; due when now - start >= interval, a repeat restarting it at the frame it fired). Users: the menus' held-direction repeat (`sub_0002E9D0`, `2EA50`, `2EAD0`, `2EB50`; the song wheel: 500 ms, then every 60 ms, table `0x001DB11C`), a screen-step wait (`sub_00034AF0`) and an Edit Mode timer (`sub_00082830`, 200 ms). At 60 fps the 60 ms repeat took 4 frames (66.7 ms). Now `sub_000506C0` sets the interval to the whole 60 Hz frames it waited at 60, less 1 ms. **Measured** (Right held 3 s on the wheel, its target +0x2C of `[0x001DC56C]`): before 39 steps of 66-67 ms at 60, 43 of 60 ms uncapped; after 39 of 66-67 at 60, 40 of 64-66 uncapped; first repeat 499-516 ms in all.
    - **Already right:** the results (letter, count-up, fade), judgements and combo, the wheel's own movement (float, by frame ms), the main menu (a held Down moves once), the attract demo. **Not covered:** sounds (the count-up's tick was not listened to), Edit Mode's menus, Workout, Battle, a step that counts frames without reading the clock and was not on screen in these runs.
  - **Black screen after Start at 30 fps: fixed 2026-12-08 (the user's request; recompose `hle_d3d8.c`, generic, uncommitted).** **Cause:** the main menu waits for its background movie (`Partition5\jftrnb.xmv`), and the game's XMV player starts its clock (and calls SynchPlayback) only on an even TV field, as Pro Evolution Soccer 5's does. recompose's `D3DDevice_GetDisplayFieldStatus` hook reported the field as the vblank count's parity. At `RECOMP_FPS_CAP=30` (strict, one frame per two vblanks) the game asks once a frame, so it sees every other count: all even or all odd, depending on which vblank its first frame met. Measured with a temporary log: the black runs saw 270 of 270 odd fields, no SynchPlayback, and the movie stopped after its first three 24 KB reads; the good runs saw only even fields. **Fix:** the field is the other one each time the title sees a new count (still alternating every vblank for a title that sees each one). **Tested:** 30 fps, 12 of 12 starts reached the main menu with the movie (before: 2 black of 4, twice); 60, adaptive and uncapped 2 of 2 each; a 30 fps Challenge run (lists, a song with its background movie, FAILED, results) normal. The movie's speed is paced by the vblank count, not the field, so it is unchanged.
  - **Input latency at the 360 cap, 2026-12-07 (the user's `ddrultramix-inputlatency-test.mp4`, 120 fps, windowed; no code change kept).** The pygame logger's D-pad line first shows at video frame 19 (game counter 16111), the indicator's Left and the left receptor at frame 20 (16114): one capture frame, at most 8.3 ms; the game may have read it at 16112, 2.8 ms after the frame shown. At `frame_cap = 360` the gate is host-paced (`flip_gate_host_paced`), and the low-latency frame start applies only at one Swap a vblank (60). Measured with a temporary probe (removed), attract mode with its demo song, 23,400 frames: work from one gate release to the next Arm (present included) mean 1.45 ms, p50 1.1-1.2, p90 1.7, p99 3.1-3.8 (scene loads higher); the gate's own wait mean 1.1 ms, max 2.5. A hold before the pad read would need the longest recent frame well inside the 2.78 ms slot; p99 is above it, so at 360 it would hold nothing, or risk missed slots for ~1 ms. Not built. What is left to the player: Unlimited (no gate wait, ~0.7 ms frames) and Borderless or Fullscreen (skips the desktop compositor, up to a refresh). The pad's own USB polling (125 Hz on a wired Xbox 360 pad) is shared with the logger and is the largest term.
  - **Texture dump and replacement, and the log (2026-12-07, the user's request; recompose, generic, uncommitted).**
    - **Textures (`src/d3d/d3d8_texreplace.c`, the menu's own Textures tab between Picture and Debug since 2026-12-07, at the user's request).** "Dump textures" (`texture_dump`, `RECOMP_TEXTURE_DUMP`, default off) writes each texture's top level once as `dump/<w>x<h>_<format>_<hash>.png`; "Load replacement textures" (`texture_load`, `RECOMP_TEXTURE_LOAD`, default on) draws any PNG in `load/` (subfolders too) whose name ends in `_<hash>.png`, at any size, mipmaps built at load. Folder: `textures/4B4E0019/` beside the executable, or `RECOMP_TEXTURE_DIR`. The hash is FNV-1a 64 of format, size and the level-0 bytes as the title wrote them, so a texture the game rewrites gets a new hash; render targets, depth buffers, P8 textures and textures rewritten more than 3 times (movies) are skipped. The hook is a pointer (`d3d8_level0_hook`) called from `tex_UnlockRect` after level 0 is uploaded, installed by `d3d8_CreateDevice`, so the D3D8 smoke tests link without it. A replacement swaps the texture's view; the original view is kept and freed with the texture.
    - **Tested (attract mode, 40 s):** 24 textures dumped (DXT1, swizzled A8R8G8B8, linear A8R8G8B8 video frames); all decode, and neighbouring pixels differ 0.01-0.27 of random pairs, so swizzle and block decoding are right. A magenta copy of each, renamed and half in a subfolder: 22 drawn (`[TEXTURES] replacing`), frames 0% magenta before and up to 94.5% after. Not checked: block-compressed formats other than DXT1 and the 16-bit ones against real data (none in this run), and a replacement in a song.
    - **Packs, switched while the game runs (2026-12-07, the user's request after confirming replacements load).** Each folder directly in `load/` is a pack with its own switch in the Textures tab (saved by name in `texture_packs_off`, `|name|name|`; `RECOMP_TEXTURE_PACKS_OFF`); files in `load/` itself are a pack listed first; where two packs replace one texture, the first by name wins. Every hashed texture is on a live list (`rep_slot`, removed by a new `d3d8_release_hook` in `tex_Release`), so the load switch, a pack switch or "Reload replacements" (reads the folder again, edited PNGs included) re-chooses every live texture at once and rebinds the stages (`d3d8_rebind_textures`, `d3d8_device.c`); a switched-off pack's images are freed. **Tested** with a temporary timed driver (removed), packs `a_green` and `b_magenta` of the same 24 textures: frames green while both on, magenta from the second green went off, neither when both off, green again, none with loading off, green when back on, each from the next frame; menu screenshot of the pack list. The test left `texture_packs_off = |` (nothing off) in the user's title settings.
    - **Log (`host_main_win32.c`, Debug tab "Log").** "A log file for each launch" (`log_files`, `RECOMP_LOG_FILES`, default on here through `main.c`'s `host_setup_output_ex`): `logs/<date>-<time>.txt` beside the executable, newest 20 kept; off, one `ddr_ultramix_recomp.log` that the next run replaces. "Log window" (`log_window`, `RECOMP_LOG_WINDOW`): a console that copies the file as it is written (no close button: closing a console ends the process). Started from a terminal, the log goes to the file and is copied to the terminal (the checkbox is replaced by a note). Output captured by a pipe (`run_and_report.py`) is left as it is, no file. "Open the log's folder" and "Open the textures folder" buttons.
    - **Tested:** Explorer launch writes `logs\<date>-<time>.txt`; a terminal launch prints the log there and writes the file; a launch with no console and `RECOMP_LOG_WINDOW=1` logs `[LOG] log window open`; Debug tab screenshot shows the Log section (the Textures section is below the 640x480 frame dump's fold, not seen).
  - **No Widescreen switch (2026-12-07, the user's request: the game's menus, videos and backgrounds are 4:3).** New generic recompose title setting `widescreen_option = 0` (`RECOMP_WIDESCREEN_OPTION`), set in `main.c`: the Display tab leaves out "Widescreen (16:9)", and `recomp_widescreen_on()` (now used by `d3d8_display.c`, `recomp_widescreen_resolve` and the guest's AV flag) reads `widescreen` as off, so a 1 left in the settings file or `RECOMP_WIDESCREEN=1` does nothing. **Tested:** Display tab screenshot with `RECOMP_WIDESCREEN=1`, no switch.
  - **Hang after ~68 minutes, sound looping (2026-12-02, the user's video and log; fixed in recompose, draft report `docs/recompose-issue-heap-fragmentation.txt`).** The guest heap fragmented for good: `xbox_HeapFree`'s merge left size-0 entries that blocked later merges (table grew ~1 entry per free: 637 at 512 frees, 6,891 at 6,144), 4 KB alignment gaps were not recorded, and a free block a few bytes off alignment was never reused. At ~24 min: 23 MB live, 20 MB free in 1,464 pieces, a 16 MB request failed, `NtAllocateVirtualMemory` clamped the reserve to 4 MB and returned success; at ~68 min wild pointers and a hang. Fix (`xbox_memory_layout.c`): merged entries removed, every gap recorded (or joined to a free block before it), any head size accepted, `heap_merge_all()` before refusing. **Checked:** a temporary churn of 50,000 random allocations/frees (removed): before, 267 pieces left after freeing everything; after, 0 failures and one piece. A 25-minute attract-mode soak: table 212 entries at 512 frees (637 before), no out-of-memory, no clamp, no crash. The user's 68-minute session itself was not repeated. Not changed: the silent clamp in `NtAllocateVirtualMemory`.
  - **Performance at 360 fps (2026-12-01, the user's question; draft report `docs/recompose-issue-ack-wait-and-getenv.txt`).** A Training song (.59) at 360 is display-bound: 360 fps, frames 2.78 ms, p99 ~3-4.4 ms; uncapped gives the same (the 360 Hz display). Frame-time spikes of 8-25 ms came and went between runs of the same build (background load), so none is attributed to a change. Profile (`RECOMP_SAMPLE=250` from 45 s; guest main thread ~1.48 ms of work a frame):
    - **`CDevice_KickOff` (`sub_00104010`, XDK)** sets the PFB flush bit (`+0x100410` |= 0x10000) and spins until clear. recompose's NV2A ack thread clears it, but after 1 ms with no change it sleeps 500 us at a time, and this game is quiet before every Swap: 0.56 ms a frame of spin. Fixed in recompose: `xbox_NV2A_AckWake()` (called by `wait_point` in `hle_d3d8_vertex.c` before KickOff and the other GPU waits) wakes the thread and starts its busy phase; `RECOMP_NV2A_ACK_WAKE=0` turns it off. Spin 0.06-0.09 ms.
    - **getenv per frame** (0.32 ms): `ram_dump_at_swap` (every Swap), `D3DDevice_SetViewport`'s trace switch, the P8 check. Now read once.
    - **The ack thread's CPU:** it yield-polls for 1 ms after each change, ~50% of a core here. New `RECOMP_NV2A_ACK_BUSY_WINDOW_US` (recompose default 1000); `main.c` sets 250 unless the environment does: 20-25% of a core, main thread unchanged. 100 gave 9-13%; `RECOMP_NV2A_ACK_BUSY_US=50` gave ~1% but doubled the spin (0.16 ms), not used.
    - **Result (final build, no overrides):** main thread 0.99 ms a frame (from 1.48), helper ~22% of a core (from ~50%), 360 fps, no crash.
    - Other big items, untouched: the renderer's draw path (`hle_d3d8_shadow_draw`, `d3d8_shaders_prepare_draw` ~0.1 ms) and `XMVPlaybackUpdate` in movie screens.
    - **SetEvent only when the ack thread sleeps** (same day): `g_ack_sleeping` around its idle wait. Song: `ZwSetEvent` 11% -> 6% of the main thread; main-thread work per frame still ~1.0 ms (the rest went back into the KickOff spin).
    - **This build had no Vulkan until 2026-12-07** (`XBOXRECOMP_VULKAN=OFF`, no DXC): `renderer = vulkan` in the player's settings fell back to Direct3D 11, and every measurement before that date is D3D11.
  - **Challenge Mode's menus at 360 (2026-12-01, the user's `ddr-challenge-performance.mp4`: 320-350 fps there, 360 on the main menu).** Reproduced: PRACTICE list ~331 fps, LIGHT ~327 (run means). The screens play background XMV movies (`jftrnb.xmv`, then `jrotla.xmv`, both lists the same; jrotla is 549 KB against 389 KB), decoded by the game's own lifted decoder on the main thread (`sub_000D3D19` XMVPlaybackUpdate and `sub_000D4A8F`/`D5E77`/`D691A`/`D6DF2`...: ~19% of the main thread), plus sprite drawing through the renderer (~18%, `d3d8_shaders_prepare_draw` 11% by itself). Uncapped the LIGHT list runs ~595 fps (1.7 ms a frame on average), so at 360 the loss is pacing: a decode frame longer than two slots makes `flip_gate_host_paced` restart its schedule ("no debt", deliberately: catching up would burst frame-counted animation). The per-category differences in the video most likely follow the movie (PRACTICE was visited during jftrnb, LIGHT/STANDARD during jrotla), not the category. Not improved: it needs the decoder off the main thread or native (recompose's FFmpeg player is compiled out here, and the title creates playbacks through `0x000D36E0`, which recompose does not replace).
    - **Picture conversion made native (same day, the user's go-ahead).** `src/xmv_native.c` + a wrap of `sub_000D4C8E` (re-lifted with `--from lift`): the XMV library's YUV 4:2:0 to A8R8G8B8 conversion (format 0x12; `sub_000D4E6A` picks it by the surface format, 0x1E and 0x24 go to `D48B3`/`D456B`, not seen used). Arithmetic from `sub_000D4A8F`: Y' = (y-16)*38139 (pmaddwd with 0x54FB/0x4000), as float; B = U*k4 + Y', R = V*k7 + Y', G = (Y' + V*k5) + U*k6 with k4..k7 = 0x47812700, 0xC6D02000, 0xC6483000, 0x474C4A00 (float bits), U/V = byte-128 as float; cvtps2pi (nearest), >>15, clamp 0..255, alpha FF; pixels 0,1 / 2,3 of each 4 share a chroma sample, row pairs share a chroma row. Last column/row through a 16x16 block, cropped to width/height (args 6/7). `RECOMP_XMV_NATIVE=0` uses the lifted one; `RECOMP_XMV_CHECK=1` runs both and compares every pixel. **Checked:** 3,602 pictures (304x176: Challenge list and the attract demo), 0 pixels differ; the cropping path was not exercised (both sizes are whole macroblocks). **Measured:** conversion 322 -> 8 samples; LIGHT list 319 -> ~346 fps at 360, 595 -> ~650 uncapped. The rest of the decoder (`D691A`: IDCT `D6DF2` 173 samples, loop filters `D7CCC` 86 / `D7AFE` 73, `D88CC`, `D7A79`, `D86CD`; ~1,100 MMX instructions) stays lifted: ~11% of the main thread on that screen. Why lifted SIMD is slow: the mm/xmm registers are `RECOMP_TLS` globals, so every instruction loads and stores TLS (draft report `docs/recompose-issue-simd-register-tls.txt`).
    - **The rest of the decoder, register-cached (same day, "Yes, continue").** Six leaves of `sub_000D691A`'s decode (`D6DF2` IDCT, `D7AFE`/`D7CCC` loop filters, `D88CC`, `D86CD`, `D7A79`; all leaves: no calls, one return) are wrapped in `recomp_manual.c` (`XMV_FAST`, with the literal `extern ..._gen` lines the lifter looks for). `scripts/gen_xmv_fast.py`, run by CMake after the lift (`add_custom_command`, output `build/xmv_fast_gen.c`, never committed; skipped without Python, then the lifted ones run), copies each lifted `sub_X_gen` body statement for statement into `sub_X_fast` with every GPR and MMX register in a local (loaded at entry, stored at the return); it refuses a function that calls anything or has more than one return. `RECOMP_XMV_FAST=0` runs the lifted ones. **Checked:** `RECOMP_XMV_HASH=1` logs an FNV hash of each decoded picture's planes (at the conversion); two Challenge-list runs, fast and lifted: 1,621 pictures identical in order, plus one the slower lifted run decoded but did not show (every later picture identical, so the reference frames match). **Measured (LIGHT list, D3D11):** whole decoder 809 (all lifted) -> 465 (native conversion) -> 280 samples; 319 -> 346 -> **360 fps** at a 360 cap; uncapped 595 -> 650 -> 690-760. A song still 360, no crash, only the 8 known ABI reports.
  - **Fixed-function constant blocks built in ordinary memory (2026-12-12, the user's request after Ultramix 2's same change; recompose, in the patch).** `d3d8_shaders.c` filled the transform, lighting and pixel constant blocks of every fixed-function draw field by field in the mapped, write-combined buffer, and read it back (`|=` on flags). Now each is built in a static block and copied in whole (`cb_send`), Ultramix 2's change as it stands (its send-only-when-changed step was withdrawn there: menu text went missing in some runs; not ported). **Measured** (Game Mode music select, `14000:start,18000:a,21000:a,24000:a,27000:a`, uncapped, means over 36-60 s, builds alternated one at a time): D3D11 989, 1,019, 910 fps before, 1,246, 1,215, 1,141 after (+23%); Vulkan 1,366, 1,372 before, 1,408, 1,352 after (no measurable change); Training .59, D3D11, 1,646 before, 1,996 after (one run each). Song and menu frames at 60 fps (D3D11) look the same as before's, and the Challenge Mode list (60 fps, 11 frames) has its header and button hints. Not checked: real play.
    - **Vertex declaration hashes remembered (same day, the user's go-ahead; recompose, in the patch).** Ultramix 2's second change: `d3d8_vsh_set_declaration` hashed each declaration byte by byte, and an inline draw under a vertex program sets two (the sixteen-register layout, then the program's own) every draw; `decl_hash_of` keeps the hash of the last four. The game loads its own programs (136 instructions first), so this path runs. **Measured** the same way, against the build with the constant blocks: D3D11 1,244, 1,270 before, 1,330, 1,281 after; Vulkan 1,407, 1,384 before, 1,467, 1,425 after (about +4% on both). Pictures: Training .59 frames from the original build, the new one on D3D11 and on Vulkan look the same; on Vulkan the main menu, music select and the Challenge Mode list (header and hints) are right.
  - **"Unlimited" past the display's rate (2026-12-01, the user's request; recompose).** Before, the swap chain presented with interval 0 but without tearing unless VRR was on in fullscreen, so the compositor paced it to the display (360). `xbox_D3D8SetUnlimited` (`d3d8_device.c`, set from the flip gate in `hle_d3d8.c` `frame_end_shadow`) makes `follow_vrr` use the no-wait, tearing present while the rate is unlimited. Measured (D3D11): song 1,330-1,535 fps, LIGHT list ~595 fps. The menu's help text says the display still shows its own rate and may tear.
    - **Also changed in recompose (separate fix, uncommitted):** `bridge_NtUserIoApcDispatcher` (`kernel_bridge.c`) passed the raw NTSTATUS as the completion routine's `dwErrorCode`; it now passes 0 for success and `RtlNtStatusToDosError` otherwise, as XAPI does. It was not the cause of the crash.
  - **Proposed recompose changes, not made:**
    - (A) End the vblank clock's wait with a short QPC spin, for sub-0.1 ms presents.
    - (B) An opt-in low-latency gate: made, as the low-latency frame start above.
- **Audit, two bugs and Ultramix 2's speedups, 2026-12-16 (the user asked for a check, then "do all of it"):**
  - **Scripted runs wrote the user's save.** E: is the game folder's `UDATA`/`TDATA`; `RECOMP_SAVE_DIR` moves only the cache partition. Set `RECOMP_HDD_DIR=<scratch>` (with a copy of `UDATA`) in every scripted run.
  - **Double on two controllers (`both_buttons`, `RECOMP_BOTH_BUTTONS`, default 1; Modern PC 1, Original Game 0).** `sub_0002D340` takes a one-pad player's new presses from the pads' own records (`0x0041AE48 + 0x9C * port`: new D-pad bits +0x14, new face buttons +0x1E), but works Double's out from the held arrows (`sub_0002F470`), where an arrow's D-pad and face button are one. `double_second_buttons` adds the records' presses for layout 0 (`0x005029F6`; ports `0x005018E4` left half, `0x005018E8` right). 18 X taps under a held Left: 1 press before, 19 now (the hold is one); with a pad per half, 19 and 13 against 1 and 1 (the second port was poked in: scripted input could not pick it). Layouts 1-5 (one controller, sticks) are untouched.
  - **Sound Options' EFFECT (`RECOMP_MUSIC_EQ=0`: as before).** On, `sub_0005BAE0` sends the music's three copies to bins 17-22 instead of the fronts, where the disc's `DDRxDSP.bin` runs a peaking filter on each and adds them up (its effect table: bins 17/19/21 to the left accumulator, 18/20/22 to the right). recompose runs no DSP code, so the fronts had no music and the sliders did nothing. Now the first copy plays to the usual speakers, with EFFECT's reverb and LFE levels, through the three filters added up on its samples (`music_eq`, from the generic recompose hook `hle_dsound_set_pcm_filter`); the others stay silent. Filters: 100 Hz Q 0.95, 2,500 Hz Q 0.6, 12,000 Hz Q 1, the slider's number in dB.
    - **Two choices of ours.** The sum is divided by three, so 0/0/0 is as loud as EFFECT off; added up plainly it would be 9.5 dB louder, and how loud the console is was not checked. And the sliders' own values are used: the game starts the filters at +6/-26/-26 and leaves them so until a slider moves.
    - **Checked** with `RECOMP_AUDIO_CAPTURE`, the same song: at 0/0/0 within 0.00 dB of EFFECT off from 50 Hz to 15 kHz; at +11/-11/+10 the filters' formula to 0.1 dB; no reading at full scale. The DSP's code is scrambled in the file and was not read; that the three bands add up is taken from the effect table and the game's levels.
  - **Speed (recompose, from Ultramix 2's copy):** register cache in the lifted code (`tools/recomp/regcache.py`; `RECOMP_LIFT_REGCACHE=0` for the lift turns it off), merged draws, guarded indirect calls, faster texture checksums, replacement hashes only with replacements; and Visual Studio's Clang (`build.py` uses it for a new build folder when installed, `--msvc` for Microsoft's; needs `/Zc:tlsGuards-`, see `CMakeLists.txt`). Also its viewport clip (`RECOMP_VIEWPORT_CLIP`). `gen_xmv_fast.py` was adapted to the cached form. Uncapped, D3D11, ABI checks on, two alternating runs of each: menus to music select 1,169-1,203 fps before, 1,442-1,447 after; into a song 1,183-1,195 before, 1,478-1,499 after.
  - **Checked on that build:** one chart (182 notes, presses at fixed offsets through every grade) replayed in the old and new programs: 178 of 181 grades the same, the other three one tick either side of a window's edge; the whole song to CLEARED; Versus, Double, Battle, Workout, Edit Mode, Records and Options at 60 fps, no new ABI report, no failed draw; a song on Vulkan. Not checked: real controllers, long play, Xbox LIVE, Linux, 5.1 output.
- **Build cores (2026-12-16, the user's request):** `scripts/build.py` runs half as many compilers (and lift processes) at once as there are logical CPUs (`--jobs N` for another number), and keeps itself on that many CPUs by process affinity, the last ones, so never on the first core; everything it starts inherits that (`use_cores`, `first_core`: both threads of core 0 on an SMT CPU). The affinity is the real limit: one `cl.exe` runs several threads, and four of them kept nearly 7 cores busy. Visual Studio builds go one project at a time (`/m:1 /p:CL_MPCount=N /nodeReuse:false`), since it multiplies projects by compilers. Full clean build on an 8-core PC: 119 s, 4 compilers at most, on cores 4-7 only. Not run: an SMT CPU, a whole build on Linux, more than 64 CPUs (no affinity there). The same code is in Ultramix 2's `build.py` and Shrek Extra Large's `build_cores.py`.
- **Other long-session fixes (2026-12-19, the user's request; same in all three games).**
  - **Precise clock** (`precise_clock`, `RECOMP_PRECISE_CLOCK`, on; Original Game preset off; Emulation tab;
    `src/recomp_manual.c`). The game's clock (`0x0043E270`) is whole ms, but some animations put it in a 32-bit float
    as seconds before they subtract: steps of 2 ms after 4.5 hours, 8 ms after 18, as on the console. With the
    option on those places use the clock itself: 32 `subss`, mostly menu panels and text, and the waving line of text (`0x00026200`). Off is the console's result, bit for bit.
    What is worked out on the x87 stack was exact already, and a start time kept as a float only shifts an
    animation by a constant.
  - **`RECOMP_FLOAT_SUB_HOOK(0xVA)`** (recompose, generic: `manual_scan.py`, `lifter.py`): a line of its own in
    `recomp_manual.c`; the lifted `subss` there calls the title's `recomp_float_sub_hook(va, a, b)`. Lift again
    (`--from lift`) after adding one.
  - **Pipelines** (`rhi_vulkan.c`, `pipes_drop`): those of a destroyed shader or vertex layout are freed, and past
    512 the longest unused go, never one used in the last 600 frames. Freed through the trash, so after the GPU
    has finished with them. Tested with the limit at 8 in trial builds; the validation layer is not installed here,
    so not checked with it.
  - **Counters:** critical-section reports (`kernel_rtl.c`) stop counting at 17; stream pauses
    (`hle_dsound_stream.c`) are 64-bit. Not tested near their limits.
  - **Checked** at a guest clock of 5 and 24 hours (moved through `g_off` in `guest_clock.c`): a frame's step was off by up to 6.8 ms at 24 hours and 1.0 at 5 with it off, under 0.001 ms with it on, at the 13 places the runs reached (menus and songs); the other 20 use the same code.
  - **Scripted runs:** windowed, `RECOMP_FPS_CAP=60`, `RECOMP_VRR=0`, closed with WM_CLOSE instead of killed,
    and as few as will do. Uncapped only where the test needs it.
- **Slowdown after a long session on Vulkan: fixed in recompose** (2026-12-19, the user's OK;
  `recompose/src/d3d/rhi_vulkan.c`, `trace_on`; found in Ultramix 3, whose frame time jumped from under
  1 ms to 10-43 ms after 105 minutes uncapped and stayed there). The debug trace's (`RECOMP_VK_TRACE`) line
  counter went up on every call, trace or no trace; after 2^31 calls the int was negative, less than the limit
  of 0, so the trace turned itself on and wrote some 9,000 lines a second to the log. It now counts only the
  lines it prints. Direct3D 11 is not affected. Tested with the counter started just short of 2^31 in trial
  builds (Vulkan, uncapped, 150 s): the old code fell from 1,832 to 19 fps for good, the fixed one held
  about 1,850-2,170 fps. A session of natural length has not been run.
- **FPS counter:** off by default (the user's choice); the Display tab's Show FPS or F9 turns it on. It reads "60.0 fps cap adaptive" in the top-left (run07).
  - A settings file wins over a title default. The existing `%APPDATA%\xboxrecomp\titles\4B4E0019.conf`, written by the first run, said `fps_overlay = 0`, so that one line was changed to `1`.
- **ABI reports, all 8 explained** as compiler or C-runtime helpers with non-standard register use, so none needs a fix:
  - `0x000C8164`, `0x000C9240`, `0x000C819F`: the exception-handling prolog/epilog helpers.
  - `0x000C87B0`: a stack probe (size in eax, moves esp).
  - `0x000CDCE0`: saves only esi, `ret 0x10`; MSVC `_aulldvrm`, which returns the remainder in ebx:ecx.
  - `0x000CCBC8`, `0x000CDD78`, `0x000CDE20`: x87 maths internals that read the caller's ebp frame and pass flags in bl. Probably C-runtime maths dispatch, not named.

  How it was diagnosed:
  - **The game renders correctly.** Its scene goes into its own 640×480 `LIN_A8R8G8B8` render target (data `0x00508000`). A replay of capture `build\runs\caps\c.d3dcap` (frame 1500, attract-mode gameplay) shows the full picture in that target up to the frame's last draw.
  - **The composite is lost.** The last draw (107) copies that target onto the back buffer with a full-screen quad whose vertices have `w = 0`. The title's program (`vs` hash `0xF309E30B`) does `R1.w = 1/v0.w`, so `oPos.w` = +inf.
  - **Where it goes wrong.** recompose's screen-space undo (`recompose/src/d3d/d3d8_vsh.c`, the "Undo the Xbox screen-space transform" HLSL around line 1007) maps `w == 0` to 1, but then `oPos.xyz *= inf` on +inf. The quad is clipped, and the back buffer stays the black clear. Forcing the texture factor or turning off blending in the replay changes nothing, which fits a clipped quad.
  - **The fix made:** treat a non-finite `oPos.w` like `0` in that block.

Re-configure after a lift that adds or removes chunk files; the `CONFIGURE_DEPENDS` glob also catches this at build time.

The README uses `"Visual Studio 16 2019"`; `"Visual Studio 17 2022"` works too if installed. The
template adds `/bigobj /MP /DEBUG` and removes `/RTC`. Add
`-DXBOXRECOMP_VULKAN=ON -DXBOXRECOMP_DXC_INCLUDE=...` for Vulkan (see the DXC note).

**macOS (Apple Silicon)** (clang + Ninja, LunarG Vulkan SDK for MoltenVK, the loader, DXC and SPIRV-Cross; found system-wide or via `VULKAN_SDK`):

```bash
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
```

`-DXBOXRECOMP_MACOS_APP=ON -DXBOXRECOMP_APP_NAME="<Name>"` also builds a `.app`.

**Linux** (prefer clang; GCC works, but lifted code builds about 3× slower):

```bash
bash recompose/tools/linux/install_deps.sh      # system libs + clang (sudo)
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++
cmake --build build
```

**⚠** recompose's Linux DXC route is `tools/linux/fetch_dxc.sh`, which unpacks
into `recompose/third_party/dxc`, inside recompose. Ask before running it, or
point `XBOXRECOMP_DXC_INCLUDE` at a DXC unpacked elsewhere (searched first). The
README says no title has been run on Linux yet.

---

## 3. Guardrails

1. **recompose is read-only.** Never add or edit title-specific addresses,
   seeds, symbols, section patterns, XBE patches, HLE hooks or `#ifdef`s
   inside `recompose/`, including its `config/`, `titles/`, `tools/*/output/`
   and `third_party/`. If a fix is genuinely generic (a lifter bug, a missing
   kernel export every title needs), stop, describe it, and ask. It is a
   separate change to recompose, made only with the user's go-ahead. Anything
   that writes into recompose needs the same go-ahead first: submodule init,
   `fetch_dxc.sh`, a build dir under recompose, a tool run without its output
   flag.
2. **Title data stays in this repo.** Seeds, section overrides, XBE patches and
   extra symbols go under `config/`. C hooks and hand-written functions go in
   `src/recomp_manual.c` (or a new file under `src/` added to `GAME_SOURCES`).
   Every seed and extra symbol carries a `note` / `_note` saying how it was
   found: a seed with no reason can't be audited later.
3. **No disc-derived content in git or in context.** Never commit, and never
   read wholesale into the conversation:
   - `rom/` and `game/`
   - `*_analysis.json` and `*_xdk_symbols.json`
   - `build/`, including `_pipeline/`
   - `src/recomp/gen/`
   - run logs and captures

   Inspect them only through recompose's tools (`tools.xbe_parser`,
   `kernel_audit.coverage`, `run_and_report.py`, `stackwalk.py`,
   `seed_from_log --dry-run`, `icall_feedback report`) or targeted searches.
   Quote only the specific addresses or lines a fix needs. Keep `.gitignore`
   covering these: the template's already lists `build/`, `game/`, `*.xbe`,
   `*.iso`, `src/recomp/gen/` and `*.log`. Add `rom/`.
4. **Minimal, targeted C edits.** For a crash, an unresolved indirect call or
   jump, or a missing kernel export, use the cheapest mechanism that fixes the
   cause, in this order:
   1. Seed (`config/seeds/`, via `seed_from_log` or `icall_feedback`).
   2. Section override (`config/sections/`).
   3. Extra symbol, so an existing HLE binds (`config/extra_symbols/`).
   4. Re-lift (`--from disasm` / `--from lift`).
   5. Only then a hand-written override in `recomp_manual.c`, kept to the one function involved.

   Never edit generated files. A change there is lost on the next lift, and it
   hides the real fix.
5. **Always isolate the pipeline:** `--work-dir "$T\build\_pipeline" --project "$T"`,
   with absolute paths. Use `--dry-run` first when the paths are new.
