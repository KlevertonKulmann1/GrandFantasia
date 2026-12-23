#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <d3d9.h>
#include <windows.h>
#include <cstdint>
#include <vector>

namespace gf {
struct RectI32;
}

namespace feat {

class InventoryLockFeature {
public:
    static bool InstallInputHook();
    static void RemoveInputHook();
    static void OnRender(IDirect3DDevice9* dev);
    static void OnLostDevice();
    static bool OnWndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam, LRESULT& outResult);
    static void CollectVisibleWindowClips(uint8_t* selfRoot, const gf::RectI32& targetRect, std::vector<gf::RectI32>& outClips);
};

} // namespace feat
