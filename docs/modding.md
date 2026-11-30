# Cyberpunk 2077 modding setup

Game reports `ProductVersion 2.5`; the script cache is the 2.5 bundle format.
Canonical pinned versions, URLs, and SHA-256 checksums live in
[`tools/lib/versions.sh`](../tools/lib/versions.sh).

## Constraints

- No Steam, no CDPR account, no game-side network use.
- Launch `Cyberpunk2077.exe` directly through `umu-run`; do not use `REDprelauncher.exe`.
- All frameworks below are local files. None require an account or an online check.

## Pinned stack

| Component | Version | Role | Installed at |
| --- | --- | --- | --- |
| RED4ext | 1.31.1 | Native plugin/loader | `bin/x64/winmm.dll`, `red4ext/` |
| redscript | 1.0.2 | Compiles/lints/formats `.reds` | `engine/tools/scc.exe`, `engine/config/base/scripts.ini` |
| ArchiveXL | 1.28.11 | Adds resources/archives | `red4ext/plugins/ArchiveXL/` |
| TweakXL | 1.12.2 | TweakDB edits | `red4ext/plugins/TweakXL/` |

CET, REDmod, and Codeware are not installed in the baseline stack.

### Codeware is intentionally absent

Current Codeware (`1.21.4` stable and `1.21.5-rc.2` prerelease) is not
compatible with redscript 1.x:

- One fatal game-start error: `OVERRIDE_RETURN_TYPE_MISMATCH` on `GetInnerNode` in the proxy mesh node.
- 22–25 strict-mode errors in its own scripts (visibility and duplicate native methods).

The game compiler tolerates the strict-mode errors, but not the fatal override.
Codeware has open upstream PRs for this:

- PR #68 `fix/redscript-1-proxy-inner-node` — renames the proxy method; requires a rebuilt native DLL.
- PR #69 `fix/redscript-1-strict-errors` — scripts-only visibility/duplicate fixes.

Neither is merged or released as of 2026-11-23. A Codeware-free stack compiles
cleanly: this mod plus ArchiveXL plus TweakXL, 0 errors under redscript 1.0.2.

Do not re-add Codeware until an upstream release supports redscript 1.x. In
particular, do not apply PR #68's script rename to the released DLL; the native
side must match.

## Linux / Wine notes

- RED4ext loads through a local `winmm.dll`, so Wine must prefer native DLLs:

  ```bash
  WINEDLLOVERRIDES=winmm,version=n,b
  ```

  The local desktop entry has the override; if launching another way, set it there too.
- On a Wine prefix, do not install the native VC++ redistributable unless RED4ext logs show a missing runtime; native MSVC DLLs are a known RED4ext failure.
- If the game fails to start after installing redscript, add `TZ=UTC` to the launch environment as a fallback.
- If the game freezes while the world loads (a teleport, a save load or a new game; every thread asleep and
  wineserver idle), launch with `PROTON_NO_NTSYNC=1`. Under UMU-Proton 11.0-2e on an RX 7600 it froze four times in
  about 100 sweep stops on ntsync, then ran 93 stops and five hours clean on fsync (2026-11-27). The local desktop
  entry sets it.
- If loading stalls with the bar frozen and CPU busy, check for a kernel-side spin before you blame the mod. Find the
  thread burning CPU (`/proc/<pid>/task/*/stat`). If its time is nearly all system time (field 15) and SIGSTOP stays
  pending, the bug is in the kernel: gdb cannot attach to that thread. `echo l | sudo tee /proc/sysrq-trigger` puts its
  kernel stack in `dmesg`. On 2026-11-30 (kernel 7.3.6, btrfs `zstd:3`), `redIOWorker0` spun in `read()` ->
  `filemap_get_read_batch` -> `xas_load` on the vanilla `ep1_1_nightcity.archive`. The stuck page-cache state outlived
  the game process, so every new game hung at 15% whatever the build. A reboot clears it.
- `-modded` is only needed for REDmod content; it is not needed for redscript/RED4ext/ArchiveXL/TweakXL.

## Optional native Linux `redscript-cli`

Upstream `jac3km4/redscript` releases publish Windows and macOS binaries only,
so `tools/lib/redscript.sh` defaults to downloading `redscript-cli.exe` and
running it under Wine. Because `crates/cli` is pure Rust, you can optionally
build a native Linux binary once to skip Wine overhead:

```bash
cargo install --git https://github.com/jac3km4/redscript --tag v1.0.2 \
  --root ~/.cache/neon-ascendancy/cargo-redscript redscript-cli
cp ~/.cache/neon-ascendancy/cargo-redscript/bin/redscript-cli \
  ~/.cache/neon-ascendancy/redscript-cli-1.0.2
```

`tools/lib/redscript.sh` auto-detects an executable
`~/.cache/neon-ascendancy/redscript-cli-<version>` (or a custom `REDSCRIPT_CLI`
override) and invokes it directly without Wine.

## Repository layout

```text
src/r6/scripts/NeonAscendancy/   redscript sources (.reds)
src/r6/tweaks/                   TweakXL YAML/TweakDB sources, when used
src/archive/pc/mod/              packaged .archive files, when used
data/                            deterministic JSON world seeds + canonical SQLite schemas
native/                          C++20 simulation/store core, unit tests, RED4ext + RedLib DLL
tools/                           install, extract, compile, lint, format, verify, deploy helpers
tools/lib/versions.sh            canonical pinned game/framework/CLI versions & checksums
tools/probes/                    dev-only CET verification probe pack (not a mod dependency)
.agents/skills/redscript/        cross-agent redscript 1.x skill (symlinked for .opencode/.claude)
refs/                            decompiled game scripts and SDK checkouts (gitignored)
build/                           CMake Linux/Windows native build outputs (gitignored)
dist/                            compile output, extracted caches, and built world.db (gitignored)
```

Note on `refs/` (cloned by `tools/fetch-refs.sh`):

- `refs/cyberpunk` — decompiled vanilla 2.5 scripts (`.swift` files containing REDscript); primary API reference.
- `refs/RED4ext.SDK` and `refs/cp2077-red-lib` — native RTTI/engine struct references (also fetched at pinned commits into `native/third_party/` by `tools/fetch-native-deps.sh`).

## Workflow

```bash
tools/install-frameworks.sh         # reinstall pinned framework versions (game closed)
tools/install-dev-cet.sh            # optional dev-only CET 1.38.1 + Phase 0 probe pack
tools/fetch-refs.sh                 # one-time: clone decompiled scripts and SDK references
tools/fetch-native-deps.sh --xwin   # one-time: fetch pinned SQLite3, RED4ext.SDK, RedLib, xwin
tools/extract-world.py --emit-seeds # extract EP1-over-base world data -> data/*.json
tools/build-world-db.py             # compile data/*.json + schema -> dist/world.db
tools/format-redscript.sh           # rewrite src/ with the formatter
tools/format-redscript.sh --check   # fail if formatting is stale
tools/lint-redscript.sh             # fast standalone analysis (-W unused_locals), no output bundle
tools/check-redscript.sh            # compile src/ (-W unused_locals) against the game's 2.5 cache
tools/verify.sh                     # redscript format check + compile
tools/verify-native.sh              # world.db --check + Linux C++20 ctest + Windows /MT DLL PE gates
tools/deploy.sh                     # deploy .reds + (when built) NeonAscendancy.dll & world.db
```

`tools/deploy.sh` preserves `<game>/red4ext/plugins/NeonAscendancy/playthroughs/`
across redeploys and accepts `--scripts-only` to skip the native and archive
artifacts. It installs the Clean Slate world archive with its ArchiveXL
`.archive.xl` sidecar, which attaches the Dogtown checkpoint.

`NeonAscendancy.dll` MUST link the static MSVC runtime (`/MT`). Proton 11's
builtin `msvcp140.dll` exports zero `__std_*` symbols required by RedLib's
`std::format` helpers; `tools/verify-native.sh` enforces zero dynamic CRT
imports via `llvm-readobj --coff-imports`.

`check-redscript.sh` writes `dist/final_patched.redscripts`. Never overwrite the
game's `r6/cache/final.redscripts`.

The CLI wrappers check for the `Compilation successful` marker in addition to
the process exit code.

## Logs and runtime observability

First launch after installing the stack creates the log folders (`r6/logs/` and
`red4ext/logs/`). Verify a clean baseline launch before debugging mod code:

- **`r6/logs/redscript_rCURRENT.log`** — **compile-time only** (`scc.exe` startup
  compilation output). Does **not** contain runtime `FTLog` lines.
- **`red4ext/logs/`** — RED4ext loader and native plugin startup/error logs.
- **Runtime script logs (`FTLog` / `LogChannel`):** In release builds of
  Cyberpunk 2077, native `FTLog(...)` calls are silent no-ops unless hooked by
  a runtime logger. With the minimal baseline stack (no CET, no Codeware, no
  RedFileSystem), runtime verification relies on observable in-game effects.
  Installing **CET** as a dev-only tool (without adding CET as a mod
  dependency) is the standard way to capture `FTLog`, inspect `ScriptableSystem`
  state interactively, and run in-game checks.

## Mod install locations

| Content | Destination |
| --- | --- |
| `.reds` scripts | `r6/scripts/<mod>/` |
| RED4ext plugins | `red4ext/plugins/<plugin>/` |
| TweakXL files | `r6/tweaks/<mod>/` |
| `.archive` mods | `archive/pc/mod/` |
| CET Lua (if CET is installed) | `bin/x64/plugins/cyber_engine_tweaks/mods/` |

## Agent skills and references

- Project skill: [`.agents/skills/redscript/SKILL.md`](../.agents/skills/redscript/SKILL.md) (symlinked at `.opencode/skills/redscript` and `.claude/skills/redscript`).
- [alphanin9/CP2077AgentSkills](https://github.com/alphanin9/CP2077AgentSkills) (MIT) — general native/redscript agent skills (not vendored; reference only).
- [djkovrik/CP77Mods skills](https://github.com/djkovrik/CP77Mods/tree/master/.agents/skills) — detailed `redscript` skill (all-rights-reserved; link only, do not copy).
- [Scripting Cyberpunk wiki](https://wiki.redmodding.org/scripting-cyberpunk/) and [decompiled game scripts](https://codeberg.org/adamsmasher/cyberpunk) — language/API references.
- LSP (`jac3km4/redscript-ide`) is optional and not configured by default; CLI checks remain the shared source of truth.

## Source links

- RED4ext: https://github.com/WopsS/RED4ext/releases
- redscript: https://github.com/jac3km4/redscript/releases
- ArchiveXL: https://github.com/psiberx/cp2077-archive-xl/releases
- TweakXL: https://github.com/psiberx/cp2077-tweak-xl/releases
- Codeware 1.x PRs: https://github.com/psiberx/cp2077-codeware/pull/68, https://github.com/psiberx/cp2077-codeware/pull/69
- Linux modding notes: https://wiki.redmodding.org/cyberpunk-2077-modding/for-mod-users/users-modding-cyberpunk-2077/modding-on-linux
