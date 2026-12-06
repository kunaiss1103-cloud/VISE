# NoVignette (VISE C++20 Native Mod)

Author: **kunaiss**  
Plugin target: `no_vignette.asi` (Windows x64) / `no_vignette.so` (Linux x86_64)  
ABI: **VISE C ABI 1.1** (`<vise_game.hpp>` + `<vise.hpp>` + `<vise_natives.hpp>`)

## What It Includes

- Clean ABI 1.1 plugin entry (VISE_PLUGIN_ENTRY) and teardown (VISE_PLUGIN_SHUTDOWN).
- Flagship C++20 high-level GTA VI 1.0.2.1 SDK (<vise_game.hpp>): ise::game::NativeInvoker, ise::game::Player, ise::game::World, plus Wave 2 helpers (Protagonist, Fire, Audio, Object, Vehicle Mod Shop, Graphics, Entity, Camera, and Weapon).
- Safe offline mode (inv.ready() guard) so it runs cleanly in ise-sdk-host.exe.
- Live hotkey (F4) using dynamic user32.dll resolution (no static user32.dll import).
- Terminal asset & hash lookup via ise-manage lookup <query> (--kind native|vehicle|weapon|explosion|radio|mod).

## Build

### Windows x64 (Visual Studio / MSVC)

```powershell
cmake -S . -B build -G "Visual Studio 17 2022" -A x64 -DCMAKE_COMPILE_WARNING_AS_ERROR=ON
cmake --build build --config Release
```

To build against an installed VISE SDK prefix instead of VISE_ROOT, pass -DCMAKE_PREFIX_PATH=<sdk-prefix>.

### Linux x86_64 (.so for libvise_core.so)

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DCMAKE_COMPILE_WARNING_AS_ERROR=ON
cmake --build build
```

## Offline Verification

```powershell
$mod = (Resolve-Path -LiteralPath '.\build\modules\Release\no_vignette.asi').Path
& 'path\to\vise-sdk-host.exe' $mod
```

Confirm exported ABI symbols with dumpbin /exports .\build\modules\Release\no_vignette.asi (ise_plugin_init and ise_plugin_shutdown).
