# RoHeadless & RoFarm

**RoHeadless** is a lightweight, native C++17 headless Roblox runtime and RakNet client powered by an embedded Luau VM, DataModel replication engine, UNC scripting environment, and an ultra-low-RAM **SDK Mode**.

**RoFarm** is the companion Windows desktop manager (.NET 9 WPF + WebView2 + Preact/Vite) for orchestrating multi-account sessions, live Luau execution, SDK bundles, real-time telemetry, local REST automation, and Discord webhooks.

---

## Highlights

- **Native Headless Core (`client/` + `rbx_runtime/`)**
  - Direct RakNet / RUPP transport with live DataModel snapshot & stream replication (no GPU / 3D rendering overhead).
  - Embedded **Luau** runtime with Roblox Instance/Signal/TaskScheduler/CFrame/Tween/Raycast/RemoteEvent/TouchInterest APIs.
  - **Universal Script Mode (`--exec`)**: runs standard UNC-compatible Luau scripts with live TCP script push (`--exec-port`) and `queue_on_teleport()`.
  - **SDK Mode (`--sdk <dir>`)**: W Service-style ultra-lightweight runtime that prunes non-retained DataModel instances via `sdk.json` `retain` rules, disables game `LocalScript`s by default, exposes the structured `api.*` surface, and cuts Luau memory footprint to ~2 MB per instance.
  - **Structured Telemetry (`--status-json`)**: emits real-time `@@STATUS` JSON frames (session state, avatar position, Luau KB, custom stats, inventory, pruned node counts, player roster).

- **Desktop Fleet Manager (`gui/RoFarm.App/` + `gui/ui/`)**
  - **Local DPAPI Vault**: session cookies are encrypted locally with Windows DPAPI (`CurrentUser`) — credentials never leave your machine.
  - **Folder-Based Orchestration**: organize accounts into Universal Script folders, SDK folders, Spare Pools, and Flagged Pools with concurrency limits, staggered launches, and auto-rejoin.
  - **Live Dashboard & Script Push**: inspect per-account `Status`, `Info`, custom `Stats` (with `/hr` rate calculation), `Inventory`, real-time console logs, and push Luau snippets on the fly.
  - **Local REST API & Webhooks**: integrate external supervisors via `http://127.0.0.1:<port>/api/v1/*` and signed webhook notifications.

---

## Universal Mode vs. SDK Mode

| Feature | Universal Mode (`--exec`) | SDK Mode (`--sdk <dir>`) |
| --- | --- | --- |
| Game `LocalScript`s | Enabled | Disabled by default (`"scripts": false`) |
| DataModel Tree | Full replicated tree | Filtered by `retain` rules in `sdk.json` |
| Script Layout | Single or multi-script `.lua` list | Structured bundle (`sdk.json`, `main.lua`, `require("...")` modules) |
| Scripting Surface | Roblox / Luau + UNC globals | `api.*` SDK surface + Roblox / Luau + bundle `require()` |
| Dashboard Telemetry | Manual `WService.*` calls | Built-in `api.set_status`, `api.set_info`, `api.set_stat`, `api.set_inventory`, `api.finish` |

An example end-to-end SDK bundle is included under [`sdk-bundles/egg-farm-simulator/`](sdk-bundles/egg-farm-simulator/):

```text
sdk-bundles/egg-farm-simulator/
├── sdk.json      # Place IDs, start trigger, retain filter rules, default settings
├── helpers.lua   # Modular helper loaded via bundle require("helpers")
└── main.lua      # Entry script using api.* + live Dashboard telemetry
```

---

## Project Structure

```text
.
├── client/          # C++17 RakNet client, replication decoder, live runtime, UNC & SDK runtime
├── rbx_runtime/     # Embedded Luau VM, DataModel classes, signals, scheduler, math & GUI layout
├── gui/
│   ├── RoFarm.App/  # .NET 9 WPF + WebView2 desktop host, DPAPI vault, runner, Local API, webhooks
│   └── ui/          # Preact + TypeScript + Vite single-file frontend
├── sdk-bundles/     # Ready-to-use SDK bundle examples
├── tests/           # Self-contained C++ doctest unit tests & fixtures (19 CTest suites)
├── third_party/     # Git submodules (Luau, JoltPhysics, Draco, doctest, NanoVG, stb, minimp3, ngtcp2)
├── CMakeLists.txt   # Top-level CMake superbuild
└── build-all.ps1    # One-command Windows build & portable release bundler
```

---

## Building from Source

### Prerequisites (Windows — Full Core + Desktop GUI)

- **Git** (with submodules)
- **MSYS2 (UCRT64)** with toolchain and libraries:
  ```bash
  pacman -S --needed mingw-w64-ucrt-x86_64-gcc mingw-w64-ucrt-x86_64-cmake \
    mingw-w64-ucrt-x86_64-ninja mingw-w64-ucrt-x86_64-curl \
    mingw-w64-ucrt-x86_64-openssl mingw-w64-ucrt-x86_64-zstd \
    mingw-w64-ucrt-x86_64-nlohmann-json
  ```
- **.NET 9 SDK** (`dotnet`)
- **Node.js 20+** (`npm`)

### Quick Build (Windows)

```powershell
git clone --recursive <your-repo-url>
cd RoHeadless

# Builds C++ core, runs 19 CTest suites, builds Preact UI, publishes RoFarm.exe + core\roblox.exe + DLLs
.\build-all.ps1
```

Portable output is assembled at `artifacts\RoFarm\RoFarm.exe` (with `core\roblox.exe` and all required UCRT64 runtime DLLs bundled alongside it).

Optional flags for faster incremental builds:

```powershell
.\build-all.ps1 -SkipTests          # Skip CTest run
.\build-all.ps1 -SkipCore           # Rebuild UI + Desktop GUI only
.\build-all.ps1 -SkipUi             # Rebuild C++ Core + Desktop GUI only
```

### Headless Core Only (Linux)

```bash
git clone --recursive <your-repo-url>
cd RoHeadless

sudo apt-get install -y cmake ninja-build build-essential libzstd-dev \
  libcurl4-openssl-dev libssl-dev nlohmann-json3-dev

cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DRBX_VIEWER=OFF
cmake --build build -j
ctest --test-dir build --output-on-failure
```

---

## CLI Usage (`roblox.exe`)

```powershell
# Universal script mode with live JSON status and TCP push port
.\artifacts\RoFarm\core\roblox.exe `
  --headless --gui --no-physics `
  --place-id <PLACE_ID> `
  --cookie-file <PATH_TO_COOKIE> `
  --exec <SCRIPT.lua> `
  --exec-port 0 `
  --status-json

# Ultra-lightweight SDK mode
.\artifacts\RoFarm\core\roblox.exe `
  --headless --gui --no-physics `
  --place-id 1828509885 `
  --cookie-file <PATH_TO_COOKIE> `
  --sdk .\sdk-bundles\egg-farm-simulator `
  --status-json
```

---

## Testing

All 19 unit test suites run completely offline with no Roblox account required:

```powershell
ctest --test-dir build-win --output-on-failure
```

---

## Security & Privacy

- Account cookies are **never** stored in the repository; RoFarm encrypts them locally at `%LOCALAPPDATA%\RoFarm\state.json` using Windows DPAPI (`CurrentUser`).
- `.gitignore` blocks build outputs (`build-win/`, `artifacts/`), local caches (`bin/`, `obj/`, `node_modules/`), logs, and cookie/state files.

---

## License

This project is released under the terms of the [LICENSE](LICENSE) file. Third-party libraries under `third_party/` retain their respective open-source licenses.
