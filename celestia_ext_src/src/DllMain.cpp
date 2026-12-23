#include "AutoSortHook.hpp"
#include "CoopArenaHudFeature.hpp"
#include "D3D9Hook.hpp"
#include "InventoryLockFeature.hpp"
#include "ItemTimerFeature.hpp"
#include "Logger.hpp"
#include "RunwayWrapFeature.hpp"
#include "SlotLockManager.hpp"
#include "UIRenderer.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

namespace {

HMODULE g_selfModule = nullptr;
HANDLE  g_initThread = nullptr;

DWORD WINAPI InitWorker(LPVOID) {
    celog::Write("InitWorker started");
    const bool okSort = feat::InstallAutoSortHook();
    celog::Write("InstallAutoSortHook=%d", okSort ? 1 : 0);

    const bool okInput = feat::InventoryLockFeature::InstallInputHook();
    celog::Write("InstallInputHook=%d", okInput ? 1 : 0);

    const bool okTimer = feat::ItemTimerFeature::InstallHooks();
    celog::Write("ItemTimerFeature::InstallHooks=%d", okTimer ? 1 : 0);

    const bool okCoopHud = feat::CoopArenaHudFeature::InstallHooks();
    celog::Write("CoopArenaHudFeature::InstallHooks=%d", okCoopHud ? 1 : 0);

    const bool okRunway = feat::RunwayWrapFeature::InstallHooks();
    celog::Write("RunwayWrapFeature::InstallHooks=%d", okRunway ? 1 : 0);

    dx9::Callbacks cb{};
    cb.onRender     = feat::InventoryLockFeature::OnRender;
    cb.onLostDevice = feat::InventoryLockFeature::OnLostDevice;
    cb.onWndProc    = feat::InventoryLockFeature::OnWndProc;
    const bool okDx = dx9::Install(cb);
    celog::Write("dx9::Install=%d", okDx ? 1 : 0);

    return 0;
}

} // namespace

// Optional exported entry point for explicit/IAT binding if desired.
extern "C" __declspec(dllexport) void __stdcall CelestiaExtInit() {}

BOOL APIENTRY DllMain(HMODULE hModule, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        g_selfModule = hModule;
        DisableThreadLibraryCalls(hModule);
        celog::Write("DllMain DLL_PROCESS_ATTACH hModule=%p", hModule);
        g_initThread = CreateThread(nullptr, 0, InitWorker, nullptr, 0, nullptr);
    } else if (reason == DLL_PROCESS_DETACH) {
        dx9::Shutdown();
        feat::InventoryLockFeature::RemoveInputHook();
        feat::RunwayWrapFeature::RemoveHooks();
        feat::CoopArenaHudFeature::RemoveHooks();
        feat::ItemTimerFeature::RemoveHooks();
        feat::RemoveAutoSortHook();
        feat::RunwayWrapFeature::Shutdown();
        feat::CoopArenaHudFeature::Shutdown();
        feat::ItemTimerFeature::Shutdown();
        ui::Renderer::ReleaseAll();
        feat::SlotLockManager::ClearCache();
        if (g_initThread) {
            CloseHandle(g_initThread);
            g_initThread = nullptr;
        }
    }
    return TRUE;
}
