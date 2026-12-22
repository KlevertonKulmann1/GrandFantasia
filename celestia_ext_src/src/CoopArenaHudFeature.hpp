#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <d3d9.h>
#include <cstdint>

namespace feat {

class CoopArenaHudFeature {
public:
    static bool InstallHooks();
    static void RemoveHooks();
    static void OnRender(IDirect3DDevice9* dev, int32_t mouseX, int32_t mouseY);
    static void OnLostDevice();
    static void Shutdown();
    static void CollectOverlayOccluderRect(void* outRectI32Vec);
    static void GetInputSuppression(int32_t mouseX, int32_t mouseY, bool dragging,
                                    bool& outSuppressLmb, bool& outSuppressRmb);
    static bool OnWndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam, LRESULT& outResult);
};

} // namespace feat
