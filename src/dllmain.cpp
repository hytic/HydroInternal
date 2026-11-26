#include <Windows.h>
#include <MinHook.h>

#include "globals.h"
#include "hooks.h"
#include "game.h"

static DWORD WINAPI MainThread(LPVOID module)
{
    if (MH_Initialize() != MH_OK)
    {
        MessageBoxA(nullptr, "MinHook init failed", "HydroInternal", MB_ICONERROR);
        FreeLibraryAndExitThread(static_cast<HMODULE>(module), 0);
    }

    if (!hooks::Init())
        MessageBoxA(nullptr, "D3D11 hook failed (is the game running in DX11?)", "HydroInternal", MB_ICONERROR);

    if (!game::InstallHooks())
        MessageBoxA(nullptr, "ProcessEvent hook failed - SDK may be outdated, re-dump with Dumper-7", "HydroInternal", MB_ICONERROR);

    while (!(GetAsyncKeyState(VK_END) & 1))
        Sleep(100);

    g_Unload = true;
    game::RemoveHooks();
    hooks::Shutdown();
    MH_Uninitialize();
    Sleep(100);
    FreeLibraryAndExitThread(static_cast<HMODULE>(module), 0);
}

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID)
{
    if (reason == DLL_PROCESS_ATTACH)
    {
        DisableThreadLibraryCalls(module);
        if (HANDLE t = CreateThread(nullptr, 0, MainThread, module, 0, nullptr))
            CloseHandle(t);
    }
    return TRUE;
}
