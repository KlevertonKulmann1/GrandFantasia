#include "D3D9Hook.hpp"
#include "HookEngine.hpp"
#include "Logger.hpp"

#include <atomic>

namespace dx9 {
namespace {

using Direct3DCreate9Fn = IDirect3D9* (WINAPI*)(UINT SDKVersion);
using CreateDeviceFn    = HRESULT (STDMETHODCALLTYPE*)(IDirect3D9*, UINT, D3DDEVTYPE, HWND, DWORD, D3DPRESENT_PARAMETERS*, IDirect3DDevice9**);
using ResetFn           = HRESULT (STDMETHODCALLTYPE*)(IDirect3DDevice9*, D3DPRESENT_PARAMETERS*);
using EndSceneFn        = HRESULT (STDMETHODCALLTYPE*)(IDirect3DDevice9*);

Callbacks              g_cb{};
hook::InlineHook       g_hkDirect3DCreate9{};
hook::VtableHook       g_vhCreateDevice{};
hook::InlineHook       g_hkReset{};
hook::InlineHook       g_hkEndScene{};
Direct3DCreate9Fn      g_origDirect3DCreate9 = nullptr;
CreateDeviceFn         g_origCreateDevice    = nullptr;
ResetFn                g_origReset           = nullptr;
EndSceneFn             g_origEndScene        = nullptr;

HWND                   g_hWnd         = nullptr;
WNDPROC                g_origWndProc  = nullptr;
IDirect3DStateBlock9*  g_stateBlock   = nullptr;
IDirect3DDevice9*      g_lastDevice   = nullptr;
std::atomic<bool>      g_shuttingDown{false};
int                    g_vpWidth      = 1024;
int                    g_vpHeight     = 768;

LRESULT CALLBACK HookedWndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (!g_shuttingDown.load(std::memory_order_acquire) && g_cb.onWndProc) {
        LRESULT res = 0;
        if (g_cb.onWndProc(hWnd, msg, wParam, lParam, res)) {
            return res;
        }
    }
    return CallWindowProcA(g_origWndProc, hWnd, msg, wParam, lParam);
}

void EnsureWindowSubclass(IDirect3DDevice9* device) {
    if (g_hWnd || !device) return;

    HWND target = nullptr;
    D3DDEVICE_CREATION_PARAMETERS params{};
    if (SUCCEEDED(device->GetCreationParameters(&params)) && params.hFocusWindow) {
        target = params.hFocusWindow;
    }
    if (!target) {
        IDirect3DSwapChain9* sc = nullptr;
        if (SUCCEEDED(device->GetSwapChain(0, &sc)) && sc) {
            D3DPRESENT_PARAMETERS pp{};
            if (SUCCEEDED(sc->GetPresentParameters(&pp)) && pp.hDeviceWindow) {
                target = pp.hDeviceWindow;
            }
            sc->Release();
        }
    }

    if (target && IsWindow(target)) {
        g_hWnd = target;
        g_origWndProc = reinterpret_cast<WNDPROC>(
            SetWindowLongA(g_hWnd, GWL_WNDPROC, reinterpret_cast<LONG>(HookedWndProc)));
        celog::Write("WndProc subclassed: hwnd=%p orig=%p", g_hWnd, g_origWndProc);
    }
}

void ReleaseStateBlock() {
    if (g_stateBlock) {
        g_stateBlock->Release();
        g_stateBlock = nullptr;
    }
}

bool IsRenderingToMainViewport(IDirect3DDevice9* device) {
    IDirect3DSurface9* rt = nullptr;
    IDirect3DSurface9* bb = nullptr;
    const HRESULT hrRt = device->GetRenderTarget(0, &rt);
    const HRESULT hrBb = device->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &bb);
    bool match = false;
    if (SUCCEEDED(hrRt) && SUCCEEDED(hrBb) && rt && bb) {
        if (rt == bb) {
            match = true;
        } else {
            D3DSURFACE_DESC dRt{}, dBb{};
            if (SUCCEEDED(rt->GetDesc(&dRt)) && SUCCEEDED(bb->GetDesc(&dBb))) {
                match = (dRt.Width == dBb.Width && dRt.Height == dBb.Height);
            }
        }
    }
    static bool s_logged = false;
    if (!s_logged) {
        s_logged = true;
        celog::Write("EndScene first check: hrRt=0x%lx hrBb=0x%lx rt=%p bb=%p match=%d",
                     static_cast<unsigned long>(hrRt), static_cast<unsigned long>(hrBb),
                     rt, bb, match ? 1 : 0);
    }
    if (rt) rt->Release();
    if (bb) bb->Release();
    return match;
}

void SetupOverlayRenderState(IDirect3DDevice9* device) {
    device->SetVertexShader(nullptr);
    device->SetPixelShader(nullptr);
    device->SetVertexDeclaration(nullptr);
    device->SetTexture(0, nullptr);

    device->SetRenderState(D3DRS_ZENABLE, D3DZB_FALSE);
    device->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
    device->SetRenderState(D3DRS_LIGHTING, FALSE);
    device->SetRenderState(D3DRS_SPECULARENABLE, FALSE);
    device->SetRenderState(D3DRS_COLORVERTEX, TRUE);
    device->SetRenderState(D3DRS_DIFFUSEMATERIALSOURCE, D3DMCS_COLOR1);
    device->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
    device->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);
    device->SetRenderState(D3DRS_STENCILENABLE, FALSE);
    device->SetRenderState(D3DRS_CLIPPING, FALSE);
    device->SetRenderState(D3DRS_COLORWRITEENABLE, 0x0000000Fu);
    device->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
    device->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
    device->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
    device->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
    device->SetRenderState(D3DRS_SEPARATEALPHABLENDENABLE, FALSE);
    device->SetRenderState(D3DRS_FOGENABLE, FALSE);
    device->SetRenderState(D3DRS_SRGBWRITEENABLE, FALSE);
    device->SetRenderState(D3DRS_FILLMODE, D3DFILL_SOLID);
    device->SetRenderState(D3DRS_SHADEMODE, D3DSHADE_GOURAUD);

    device->SetTextureStageState(0, D3DTSS_TEXCOORDINDEX, 0);
    device->SetTextureStageState(0, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_DISABLE);
    device->SetTextureStageState(0, D3DTSS_RESULTARG, D3DTA_CURRENT);
    device->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
    device->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_DIFFUSE);
    device->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
    device->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_DIFFUSE);
    device->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
    device->SetTextureStageState(1, D3DTSS_ALPHAOP, D3DTOP_DISABLE);

    device->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_POINT);
    device->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_POINT);
    device->SetSamplerState(0, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
    device->SetSamplerState(0, D3DSAMP_SRGBTEXTURE, FALSE);
    device->SetSamplerState(0, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
    device->SetSamplerState(0, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
}

HRESULT STDMETHODCALLTYPE HookedReset(IDirect3DDevice9* device, D3DPRESENT_PARAMETERS* pp) {
    ReleaseStateBlock();
    if (g_cb.onLostDevice) g_cb.onLostDevice();

    const HRESULT hr = g_origReset(device, pp);

    if (SUCCEEDED(hr)) {
        if (g_cb.onResetDevice) g_cb.onResetDevice();
    }
    return hr;
}

HRESULT STDMETHODCALLTYPE HookedEndScene(IDirect3DDevice9* device) {
    static thread_local bool s_inEndScene = false;
    if (!s_inEndScene && !g_shuttingDown.load(std::memory_order_acquire) && device) {
        s_inEndScene = true;

        if (g_lastDevice && g_lastDevice != device) {
            ReleaseStateBlock();
            if (g_cb.onLostDevice) g_cb.onLostDevice();
        }
        g_lastDevice = device;

        EnsureWindowSubclass(device);

        if (IsRenderingToMainViewport(device)) {
            D3DVIEWPORT9 vp{};
            if (SUCCEEDED(device->GetViewport(&vp))) {
                g_vpWidth  = static_cast<int>(vp.Width);
                g_vpHeight = static_cast<int>(vp.Height);
            }

            if (!g_stateBlock) {
                const HRESULT hrSb = device->CreateStateBlock(D3DSBT_ALL, &g_stateBlock);
                if (FAILED(hrSb)) {
                    celog::Write("CreateStateBlock failed: 0x%lx", static_cast<unsigned long>(hrSb));
                }
            }
            if (g_stateBlock) {
                g_stateBlock->Capture();
                SetupOverlayRenderState(device);
                if (g_cb.onRender) g_cb.onRender(device);
                g_stateBlock->Apply();
            }
        }

        s_inEndScene = false;
    }

    return g_origEndScene(device);
}

LRESULT CALLBACK DummyWndProc(HWND hWnd, UINT msg, WPARAM wp, LPARAM lp) {
    return DefWindowProcA(hWnd, msg, wp, lp);
}

bool HookDeviceInstance(IDirect3DDevice9* dev) {
    if (!dev) return false;
    void** vtable = *reinterpret_cast<void***>(dev);
    void* pReset    = vtable[16];
    void* pEndScene = vtable[42];

    const auto* rBytes = reinterpret_cast<const uint8_t*>(pReset);
    const auto* eBytes = reinterpret_cast<const uint8_t*>(pEndScene);
    celog::Write("Target Reset=%p [%02X %02X %02X %02X %02X %02X] EndScene=%p [%02X %02X %02X %02X %02X %02X]",
                 pReset,    rBytes[0], rBytes[1], rBytes[2], rBytes[3], rBytes[4], rBytes[5],
                 pEndScene, eBytes[0], eBytes[1], eBytes[2], eBytes[3], eBytes[4], eBytes[5]);

    const bool okReset = g_hkReset.installed ||
        hook::Install(g_hkReset, pReset, reinterpret_cast<void*>(HookedReset),
                      reinterpret_cast<void**>(&g_origReset));
    const bool okEndScene = g_hkEndScene.installed ||
        hook::Install(g_hkEndScene, pEndScene, reinterpret_cast<void*>(HookedEndScene),
                      reinterpret_cast<void**>(&g_origEndScene));
    celog::Write("HookDeviceInstance inline okReset=%d okEndScene=%d",
                 okReset ? 1 : 0, okEndScene ? 1 : 0);
    return okReset && okEndScene;
}

HRESULT STDMETHODCALLTYPE HookedCreateDevice(IDirect3D9* d3d, UINT Adapter, D3DDEVTYPE DeviceType,
                                             HWND hFocusWindow, DWORD BehaviorFlags,
                                             D3DPRESENT_PARAMETERS* pPresentationParameters,
                                             IDirect3DDevice9** ppReturnedDeviceInterface) {
    const HRESULT hr = g_origCreateDevice(d3d, Adapter, DeviceType, hFocusWindow, BehaviorFlags,
                                          pPresentationParameters, ppReturnedDeviceInterface);
    celog::Write("HookedCreateDevice hr=0x%lx dev=%p hwnd=%p",
                 static_cast<unsigned long>(hr),
                 (ppReturnedDeviceInterface ? *ppReturnedDeviceInterface : nullptr),
                 hFocusWindow);
    if (SUCCEEDED(hr) && ppReturnedDeviceInterface && *ppReturnedDeviceInterface) {
        HookDeviceInstance(*ppReturnedDeviceInterface);
    }
    return hr;
}

IDirect3D9* WINAPI HookedDirect3DCreate9(UINT sdkVer) {
    IDirect3D9* d3d = g_origDirect3DCreate9(sdkVer);
    celog::Write("HookedDirect3DCreate9 sdk=%u d3d=%p", sdkVer, d3d);
    if (d3d) {
        void** d3dVtable = *reinterpret_cast<void***>(d3d);
        hook::InstallVtable(g_vhCreateDevice, d3dVtable, 16, reinterpret_cast<void*>(HookedCreateDevice),
                            reinterpret_cast<void**>(&g_origCreateDevice));
    }
    return d3d;
}

} // namespace

bool Install(const Callbacks& cb) {
    g_cb = cb;

    HMODULE hD3D9 = GetModuleHandleA("d3d9.dll");
    if (!hD3D9) {
        hD3D9 = LoadLibraryA("d3d9.dll");
    }
    celog::Write("d3d9.dll handle=%p", hD3D9);
    if (!hD3D9) return false;

    auto pDirect3DCreate9 = reinterpret_cast<Direct3DCreate9Fn>(
        GetProcAddress(hD3D9, "Direct3DCreate9"));
    celog::Write("Direct3DCreate9=%p", reinterpret_cast<void*>(pDirect3DCreate9));
    if (!pDirect3DCreate9) return false;

    const bool okD3DCreate = hook::Install(
        g_hkDirect3DCreate9,
        reinterpret_cast<void*>(pDirect3DCreate9),
        reinterpret_cast<void*>(HookedDirect3DCreate9),
        reinterpret_cast<void**>(&g_origDirect3DCreate9));
    celog::Write("Hook Direct3DCreate9=%d", okD3DCreate ? 1 : 0);

    WNDCLASSEXA wc{};
    wc.cbSize        = sizeof(wc);
    wc.style         = CS_CLASSDC;
    wc.lpfnWndProc   = DummyWndProc;
    wc.hInstance     = GetModuleHandleA(nullptr);
    wc.lpszClassName = "CelestiaExtDummyWnd";
    RegisterClassExA(&wc);

    HWND dummyWnd = CreateWindowExA(
        0, wc.lpszClassName, "Dummy", WS_OVERLAPPEDWINDOW,
        0, 0, 100, 100, nullptr, nullptr, wc.hInstance, nullptr);
    if (!dummyWnd) {
        UnregisterClassA(wc.lpszClassName, wc.hInstance);
        return okD3DCreate;
    }

    IDirect3D9* d3d = g_origDirect3DCreate9 ? g_origDirect3DCreate9(D3D_SDK_VERSION)
                                            : pDirect3DCreate9(D3D_SDK_VERSION);
    if (!d3d) {
        DestroyWindow(dummyWnd);
        UnregisterClassA(wc.lpszClassName, wc.hInstance);
        return okD3DCreate;
    }

    void** d3dVtable = *reinterpret_cast<void***>(d3d);
    hook::InstallVtable(g_vhCreateDevice, d3dVtable, 16, reinterpret_cast<void*>(HookedCreateDevice),
                        reinterpret_cast<void**>(&g_origCreateDevice));

    D3DPRESENT_PARAMETERS pp{};
    pp.Windowed         = TRUE;
    pp.SwapEffect       = D3DSWAPEFFECT_DISCARD;
    pp.hDeviceWindow    = dummyWnd;
    pp.BackBufferFormat = D3DFMT_UNKNOWN;
    pp.BackBufferWidth  = 2;
    pp.BackBufferHeight = 2;

    IDirect3DDevice9* dev = nullptr;
    HRESULT hr = g_origCreateDevice
        ? g_origCreateDevice(d3d, D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, dummyWnd,
                             D3DCREATE_HARDWARE_VERTEXPROCESSING | D3DCREATE_NOWINDOWCHANGES, &pp, &dev)
        : d3d->CreateDevice(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, dummyWnd,
                            D3DCREATE_HARDWARE_VERTEXPROCESSING | D3DCREATE_NOWINDOWCHANGES, &pp, &dev);
    if (FAILED(hr) || !dev) {
        hr = g_origCreateDevice
            ? g_origCreateDevice(d3d, D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, dummyWnd,
                                 D3DCREATE_SOFTWARE_VERTEXPROCESSING | D3DCREATE_NOWINDOWCHANGES, &pp, &dev)
            : d3d->CreateDevice(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, dummyWnd,
                                D3DCREATE_SOFTWARE_VERTEXPROCESSING | D3DCREATE_NOWINDOWCHANGES, &pp, &dev);
    }

    bool ok = okD3DCreate;
    if (SUCCEEDED(hr) && dev) {
        ok = HookDeviceInstance(dev) || ok;
        dev->Release();
    }

    d3d->Release();
    DestroyWindow(dummyWnd);
    UnregisterClassA(wc.lpszClassName, wc.hInstance);
    return ok;
}

void Shutdown() {
    g_shuttingDown.store(true, std::memory_order_release);

    if (g_hWnd && g_origWndProc && IsWindow(g_hWnd)) {
        SetWindowLongA(g_hWnd, GWL_WNDPROC, reinterpret_cast<LONG>(g_origWndProc));
        g_origWndProc = nullptr;
    }

    hook::Remove(g_hkEndScene);
    hook::Remove(g_hkReset);
    hook::RemoveVtable(g_vhCreateDevice);
    hook::Remove(g_hkDirect3DCreate9);
    ReleaseStateBlock();
    if (g_cb.onLostDevice) g_cb.onLostDevice();
}

HWND GetGameHwnd() {
    return g_hWnd;
}

void GetViewportSize(int& outWidth, int& outHeight) {
    outWidth  = g_vpWidth;
    outHeight = g_vpHeight;
}

} // namespace dx9
