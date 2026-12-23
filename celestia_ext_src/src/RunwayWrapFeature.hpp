#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <d3d9.h>

namespace feat {

class RunwayWrapFeature {
public:
    static bool InstallHooks();
    static void RemoveHooks();
    static void Shutdown();
    static void OnRender(IDirect3DDevice9* dev);
};

} // namespace feat
