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

namespace feat {

class ItemTimerFeature {
public:
    static bool InstallHooks();
    static void RemoveHooks();

    static void OnRender(IDirect3DDevice9* dev, int32_t mouseX, int32_t mouseY);
    static void OnLostDevice();
    static void Shutdown();

    static bool OnWndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam, LRESULT& outResult);

    // Called from HookedUpdateMouseButtons so DirectInput mouse/keyboard don't leak through
    // our open timer window or our custom slot inside Skills -> Falar (page 2/2).
    static void GetInputSuppression(int32_t mouseX, int32_t mouseY, bool dragging,
                                    bool& outSuppressLmb, bool& outSuppressRmb,
                                    bool& outSuppressKeyboard, bool& outHandledDragDrop);

    // Returns true if the floating timer window is open and covers this rectangle/point.
    static void CollectOverlayOccluderRect(void* outRectI32Vec);
};

} // namespace feat
