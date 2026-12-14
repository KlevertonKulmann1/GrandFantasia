#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <d3d9.h>
#include <windows.h>

namespace dx9 {

using RenderCallback = void (*)(IDirect3DDevice9* device);
using DeviceEventCallback = void (*)();
using WndProcCallback = bool (*)(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam, LRESULT& outResult);

struct Callbacks {
    RenderCallback      onRender      = nullptr;
    DeviceEventCallback onLostDevice  = nullptr;
    DeviceEventCallback onResetDevice = nullptr;
    WndProcCallback     onWndProc     = nullptr;
};

// Initializes DX9 EndScene/Reset hooks and subclasses the game HWND when EndScene runs.
// Must NOT be called under DllMain Loader Lock (call from worker thread).
bool Install(const Callbacks& cb);

// Restores original WndProc, removes hooks, and releases internal DX9 state.
void Shutdown();

// Returns the game HWND (available once EndScene has run at least once).
HWND GetGameHwnd();

// Returns the current backbuffer/viewport dimensions.
void GetViewportSize(int& outWidth, int& outHeight);

} // namespace dx9
