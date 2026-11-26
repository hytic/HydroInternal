# HydroInternal

Internal ImGui menu for Hydroneer (single player). DX11 Present hook for the menu, ProcessEvent hook so all game work runs on the game thread.

## Features
- **Player:** speed, jump height, low gravity, fly, noclip
- **Visuals:** custom FOV
- **World:** global time dilation (speeds up machines and processing)
- **Spawner:** lists every loaded actor Blueprint class, with search, count and distance; spawns where you're looking

`INSERT` toggles the menu. `END` unloads the DLL.

## Build

1. **Install Visual Studio 2022** with the *Desktop development with C++* workload.
2. **Dump the SDK with Dumper-7** (https://github.com/Encryqed/Dumper-7):
   - Build Dumper-7 (Release x64) and inject `Dumper-7.dll` into `Mining-Win64-Shipping.exe` with Extreme Injector, once you're loaded into a save.
   - It writes to `C:\Dumper-7\<game-version>\CppSDK\`.
   - Copy the **contents** of `CppSDK` into `.\SDK\` so that `.\SDK\SDK.hpp` and `.\SDK\SDK\Basic.cpp` exist.
3. Open `HydroInternal.sln`, choose **Release | x64** and build. The output is `bin\Release\HydroInternal.dll`.

Re-dump the SDK after every game update.

## Inject
Extreme Injector: select `Mining-Win64-Shipping.exe` (not `Mining.exe`, which is only the launcher), add the DLL and inject while you're in a save. Standard injection is fine.

## Notes
- The spawner only lists classes that are currently loaded. If something's missing, buy or see it once in-game and press **Refresh**.
- Back up your save before spawning large amounts of stuff.
