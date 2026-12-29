# CLAUDE.md

This file provides guidance to Claude Code (claude.ai/code) when working with code in this repository.

## Project Overview

UntitledGameSystemManager (UGM) is a GUI/CLI utility for managing an Incus-containerised Linux gaming system. It creates a privileged Arch Linux container with GPU, X11 and PulseAudio passthrough, then offers a dear-imgui interface for powering containers on/off, updating them, "pinning" applications and generating host-side launcher scripts.

This is a *project* built on [UntitledImGuiFramework](https://github.com/MadLadSquad/UntitledImGuiFramework), checked out at `Projects/UntitledGameSystemManager/` inside a framework tree. `Framework/` and `UVKBuildTool/` are symlinks into the parent framework checkout — the framework's own `CLAUDE.md` (two directories up) documents component lifecycles, `InitInfo`, config YAML semantics, custom types (`FString`, `TVector`, …) and module flags. Do not duplicate that here; read it for framework conventions.

Linux/X11 only in practice: it shells out to `xhost`, hardcodes PulseAudio socket paths and uid/gid 1000, and links a Go shared library that talks to the Incus Unix socket.

## Build

Three build inputs, in order — the Go bindings must exist before CMake configures, and `Generated/` + `CMakeLists.txt` are produced by UVKBuildTool (both are gitignored, so a fresh clone has neither).

```bash
# 1. Go → C shared library (regenerates libUGM_Incus_InternalFuncs.h too)
cd IncusBindings
go build -o libUGM_Incus_InternalFuncs.so -buildmode=c-shared .

# 2. Regenerate Generated/ and CMakeLists.txt after touching uvproj.yaml
cd ../../../UVKBuildTool/build && ./UVKBuildTool --generate ../../Projects/UntitledGameSystemManager

# 3. Build
cd ../../Projects/UntitledGameSystemManager/build
cmake .. && make -j$(nproc)
```

`./ci.sh` is the from-scratch path (clones the framework, runs `install.sh`, creates the symlinks, generates, builds the Go lib, builds) and is what GitHub Actions runs. `./export.sh` produces a production tree in `Exported/`.

There is no test suite and no linter; CI success == "it compiles on ubuntu-latest".

Adding, removing or renaming an `//export`ed Go function changes `libUGM_Incus_InternalFuncs.h`, which `Instance.hpp` includes directly — rebuild the Go lib before rebuilding C++ or you will get stale-header errors. `Config/cmake/UntitledGameSystemManager.cmake` links `UGM_Incus_InternalFuncs` into `${APP_LIB_TARGET}` (non-Windows only) and adds `IncusBindings/` to the link directories.

## Architecture

Three layers:

1. **`IncusBindings/bindings.go`** — cgo shared library wrapping the Incus Go client. Exposes a flat C API (`IncusCreateConnection`, `IncusStartContainer`, `IncusExec`, `IncusPushFile`, `IncusNewContainer`, `IncusGetState`, …). Every function returns `0` on success and a negative `C.char` on failure, stashing the message in a package-level `errorG` retrievable via `IncusGetError()`. Container creation policy (privileged + nesting, GPU device, X11/Pulse proxy devices, Wayland env vars) lives entirely here.
2. **`Source/`** — the imgui frontend. `Instance` owns application state; every menu action and dialog is its own `WindowComponent`.
3. **`Config/Dist/*.sh`** — bash scripts pushed *into* the container and executed there (`ugm-cli-install.sh` installs drivers/Steam/etc., `ugm-cli-update.sh` updates). They are copied out to the user's config dir at startup, not run on the host.

### Instance and component wiring

`Instance` (`Source/Instance.hpp`) is registered as `initInfo.globalData`, so every component reaches shared state via `static_cast<Instance*>(UImGui::Instance::getGlobal())`. It holds `containers`, `selectedContainer`, the worker thread flags, and every dialog component as a private member with `MainBar`/`MainView`/`SidePanel` declared `friend`.

Dialogs follow a fixed pattern: constructor sets `state = UIMGUI_COMPONENT_STATE_PAUSED`; a menu item sets it to `UIMGUI_COMPONENT_STATE_RUNNING`; `tick` opens a modal popup and sets state back to `PAUSED` to close. Adding a component means creating the pair under `Source/Submenus/<group>/`, adding it to `Source/Submenus/Widgets.hpp`, and registering it in both the `Instance` member list and the `initInfo.windowComponents` array in `Source/Instance.cpp` — miss the last step and it silently never ticks.

### Threading

Long Incus operations run on a single `Instance::worker` `std::thread` guarded by `bWorkerActive` / `bFinishedExecution`; `Instance::tick` joins it once `bFinishedExecution` is set. All cross-thread state goes through one process-global `std::mutex` in `Source/Mutex.hpp`, used via the `LOCK(...)` macro. Only one worker may run at a time — dialogs gate their action buttons on `!inst->bWorkerActive`. Copy any `FString`/container data you need into locals under the lock before doing work (see `NewContainer.cpp`); the UI thread mutates those containers.

Two macros in `Instance.hpp` encode the calling convention:
- `INCUS_RUN(func, name, verb, ...)` — calls the binding, and on non-zero result raises `genericErrorPopup` with the verb and `IncusGetError()`.
- `INCUS_RUN_AND_CLOSE(func, verb)` — the whole spawn-worker-run-one-op-close-dialog body, used by the simple power on/off/restart dialogs.

### Incus exec argument encoding

`IncusExec` receives a single string and splits it on the literal `{{b}}` separator to build the argv array — e.g. `"bash{{b}}-c{{b}}/root/ugm-cli-update.sh N 550"`. Never pass a space-separated command line.

### User data layout

Runtime state lives outside the project, under `$XDG_CONFIG_HOME/UntitledGameSystemManager/` (falling back to `$HOME/.config`), created by the `Instance` constructor:
- `config/layout.yaml` — the container/pin list. Strict schema: a top-level `containers` sequence whose entries each have `container` (string) and `pins` (sequence). A malformed file logs an error and calls `std::terminate()`.
- `scripts/` — wiped and re-copied from `Config/Dist/` on **every launch**, plus generated per-pin launcher scripts from `ScriptGen`. Anything hand-placed in `Config/Dist` reaches users; anything a user drops in `scripts/` that collides is destroyed at startup.

YAML is read and written with rapidyaml through `Instance::loadConfigGeneric` / `outputConfig`; mutations re-parse the file, edit the tree and write it back rather than serialising from `containers`.

### Modules in use

`uvproj.yaml` enables `os`, `xdg`, `theming` and `i18n`, and builds shared + non-vendored (`build-mode-static: false`, `build-mode-vendor: false`, `system-wide: true`) — framework and app libs are installed system-wide, so distro packages of the third-party deps are required. Only `UXDG::XDG_CONFIG_HOME()`/`HOME()` are actually called from `Source/`; theming and i18n are enabled but not yet used in code. `additional-installs` in `uvproj.yaml` places `libUGM_Incus_InternalFuncs.so`, the `.desktop` file and the icon, exposing their install paths as `UGM_*_DIR` macros.

## Knowledge graph

If `graphify-out/graph.json` exists, prefer `graphify query "<question>"` / `graphify path "<A>" "<B>"` / `graphify explain "<concept>"` over broad grepping, and run `graphify update .` after modifying code.

## graphify

This project has a knowledge graph at graphify-out/ with god nodes, community structure, and cross-file relationships.

Rules:
- For codebase questions, first run `graphify query "<question>"` when graphify-out/graph.json exists. Use `graphify path "<A>" "<B>"` for relationships and `graphify explain "<concept>"` for focused concepts. These return a scoped subgraph, usually much smaller than GRAPH_REPORT.md or raw grep output.
- If graphify-out/wiki/index.md exists, use it for broad navigation instead of raw source browsing.
- Read graphify-out/GRAPH_REPORT.md only for broad architecture review or when query/path/explain do not surface enough context.
- After modifying code, run `graphify update .` to keep the graph current (AST-only, no API cost).
