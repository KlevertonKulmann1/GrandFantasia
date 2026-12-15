#include "UIRenderer.hpp"
#include "LockButtonSprites.hpp"
#include "Logger.hpp"

#include <cstring>
#include <string>
#include <unordered_map>

namespace ui {
namespace {

struct Vertex2D {
    float    x, y, z, rhw;
    D3DCOLOR color;
};

struct Vertex2DTex {
    float    x, y, z, rhw;
    D3DCOLOR color;
    float    u, v;
};

constexpr DWORD kFvf2D    = D3DFVF_XYZRHW | D3DFVF_DIFFUSE;
constexpr DWORD kFvf2DTex = D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_TEX1;

struct TextTexEntry {
    IDirect3DTexture9* tex    = nullptr;
    int                width  = 0;
    int                height = 0;
    int                texW   = 0;
    int                texH   = 0;
};

int NextPow2(int v) {
    int p = 8;
    while (p < v && p < 4096) p <<= 1;
    return p;
}

std::unordered_map<std::wstring, TextTexEntry> g_textCache;
IDirect3DTexture9*                             g_lockBtnAtlas = nullptr;
bool                                           g_lockAtlasAttempted = false;
HFONT g_fontNormal = nullptr;
HFONT g_fontBold   = nullptr;

IDirect3DTexture9* GetOrCreateLockButtonAtlas(IDirect3DDevice9* dev) {
    if (g_lockBtnAtlas) return g_lockBtnAtlas;
    if (g_lockAtlasAttempted || !dev) return nullptr;
    g_lockAtlasAttempted = true;

    constexpr int kAtlasSize = 64;
    constexpr int kCellW     = 16;
    constexpr int kCellH     = 18;
    DWORD lockFlags = 0;
    IDirect3DTexture9* tex = nullptr;
    HRESULT hr = dev->CreateTexture(kAtlasSize, kAtlasSize, 1, 0,
                                    D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &tex, nullptr);
    if (FAILED(hr) || !tex) {
        lockFlags = D3DLOCK_DISCARD;
        hr = dev->CreateTexture(kAtlasSize, kAtlasSize, 1, D3DUSAGE_DYNAMIC,
                                D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &tex, nullptr);
    }
    if (FAILED(hr) || !tex) {
        celog::Write("LockBtnAtlas CreateTexture failed: hr=0x%lx", static_cast<unsigned long>(hr));
        return nullptr;
    }

    D3DLOCKED_RECT lr{};
    const HRESULT hrLock = tex->LockRect(0, &lr, nullptr, lockFlags);
    if (FAILED(hrLock)) {
        celog::Write("LockBtnAtlas LockRect failed: hr=0x%lx", static_cast<unsigned long>(hrLock));
        tex->Release();
        return nullptr;
    }

    auto* dstRows = static_cast<uint8_t*>(lr.pBits);
    for (int y = 0; y < kAtlasSize; ++y) {
        std::memset(dstRows + y * lr.Pitch, 0, static_cast<size_t>(kAtlasSize) * 4);
    }
    for (int row = 0; row < 2; ++row) {
        for (int col = 0; col < 3; ++col) {
            const int dstX0 = col * kCellW;
            const int dstY0 = row * kCellH;
            const uint32_t* sprite = kLockButtonSprites[row][col];
            for (int y = 0; y < kLockBtnHeight; ++y) {
                auto* dst = reinterpret_cast<uint32_t*>(dstRows + (dstY0 + y) * lr.Pitch);
                for (int x = 0; x < kLockBtnWidth; ++x) {
                    dst[dstX0 + x] = sprite[y * kLockBtnWidth + x];
                }
            }
        }
    }
    tex->UnlockRect(0);
    celog::Write("LockBtnAtlas created cleanly (64x64)");
    g_lockBtnAtlas = tex;
    return g_lockBtnAtlas;
}

void EnsureFonts() {
    if (!g_fontNormal) {
        g_fontNormal = CreateFontW(
            -11, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
            ANTIALIASED_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Tahoma");
    }
    if (!g_fontBold) {
        g_fontBold = CreateFontW(
            -12, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE,
            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
            ANTIALIASED_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Tahoma");
    }
}

std::wstring MakeCacheKey(const wchar_t* text, bool bold) {
    std::wstring k = bold ? L"B:" : L"N:";
    if (text) k += text;
    return k;
}

TextTexEntry GetOrCreateTextTexture(IDirect3DDevice9* dev, const wchar_t* text, bool bold) {
    const std::wstring key = MakeCacheKey(text, bold);
    auto it = g_textCache.find(key);
    if (it != g_textCache.end()) {
        return it->second;
    }

    if (g_textCache.size() >= 256) {
        for (auto& kv : g_textCache) {
            if (kv.second.tex) kv.second.tex->Release();
        }
        g_textCache.clear();
    }

    EnsureFonts();
    TextTexEntry entry{};
    if (!text || !text[0]) return entry;

    HDC hdc = CreateCompatibleDC(nullptr);
    if (!hdc) return entry;

    HFONT font = bold ? g_fontBold : g_fontNormal;
    HGDIOBJ oldFont = SelectObject(hdc, font);

    RECT calcRc{0, 0, 0, 0};
    DrawTextW(hdc, text, -1, &calcRc, DT_CALCRECT | DT_NOPREFIX | DT_SINGLELINE);
    const int w = (calcRc.right - calcRc.left) + 2;
    const int h = (calcRc.bottom - calcRc.top) + 2;

    if (w <= 2 || h <= 2) {
        SelectObject(hdc, oldFont);
        DeleteDC(hdc);
        return entry;
    }

    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize        = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth       = w;
    bmi.bmiHeader.biHeight      = -h; // top-down
    bmi.bmiHeader.biPlanes      = 1;
    bmi.bmiHeader.biBitCount    = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    uint32_t* dibPixels = nullptr;
    HBITMAP bmp = CreateDIBSection(hdc, &bmi, DIB_RGB_COLORS, reinterpret_cast<void**>(&dibPixels), nullptr, 0);
    if (!bmp || !dibPixels) {
        static bool s_loggedDib = false;
        if (!s_loggedDib) {
            s_loggedDib = true;
            celog::Write("CreateDIBSection failed: w=%d h=%d err=%lu", w, h, GetLastError());
        }
        if (bmp) DeleteObject(bmp);
        SelectObject(hdc, oldFont);
        DeleteDC(hdc);
        return entry;
    }

    HGDIOBJ oldBmp = SelectObject(hdc, bmp);
    std::memset(dibPixels, 0, static_cast<size_t>(w) * static_cast<size_t>(h) * 4);

    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, RGB(255, 255, 255));
    RECT drawRc{1, 1, w - 1, h - 1};
    DrawTextW(hdc, text, -1, &drawRc, DT_LEFT | DT_TOP | DT_NOPREFIX | DT_SINGLELINE);
    GdiFlush();

    int texW = w;
    int texH = h;
    DWORD lockFlags = 0;
    IDirect3DTexture9* tex = nullptr;
    HRESULT hrTex = dev->CreateTexture(static_cast<UINT>(texW), static_cast<UINT>(texH), 1, 0,
                                       D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &tex, nullptr);
    if (FAILED(hrTex) || !tex) {
        texW = NextPow2(w);
        texH = NextPow2(h);
        hrTex = dev->CreateTexture(static_cast<UINT>(texW), static_cast<UINT>(texH), 1, 0,
                                   D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &tex, nullptr);
    }
    if (FAILED(hrTex) || !tex) {
        texW = NextPow2(w);
        texH = NextPow2(h);
        lockFlags = D3DLOCK_DISCARD;
        hrTex = dev->CreateTexture(static_cast<UINT>(texW), static_cast<UINT>(texH), 1, D3DUSAGE_DYNAMIC,
                                   D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &tex, nullptr);
    }

    if (SUCCEEDED(hrTex) && tex) {
        D3DLOCKED_RECT lr{};
        const HRESULT hrLock = tex->LockRect(0, &lr, nullptr, lockFlags);
        if (SUCCEEDED(hrLock)) {
            int nonZero = 0;
            auto* dstRows = static_cast<uint8_t*>(lr.pBits);
            for (int y = 0; y < texH; ++y) {
                auto* dst = reinterpret_cast<uint32_t*>(dstRows + y * lr.Pitch);
                if (y >= h) {
                    std::memset(dst, 0, static_cast<size_t>(texW) * 4);
                    continue;
                }
                const uint32_t* src = dibPixels + y * w;
                for (int x = 0; x < texW; ++x) {
                    if (x >= w) {
                        dst[x] = 0;
                        continue;
                    }
                    const uint32_t px = src[x];
                    const uint8_t r = static_cast<uint8_t>((px >> 16) & 0xFF);
                    const uint8_t g = static_cast<uint8_t>((px >> 8) & 0xFF);
                    const uint8_t b = static_cast<uint8_t>(px & 0xFF);
                    const uint8_t a = (r > g) ? ((r > b) ? r : b) : ((g > b) ? g : b);
                    if (a > 0) ++nonZero;
                    dst[x] = (static_cast<uint32_t>(a) << 24) | 0x00FFFFFFu;
                }
            }
            tex->UnlockRect(0);
            static int s_texLogs = 0;
            if (s_texLogs < 4) {
                ++s_texLogs;
                celog::Write("TextTex created: w=%d h=%d tex=%dx%d nonZeroAlpha=%d", w, h, texW, texH, nonZero);
            }
            entry.tex    = tex;
            entry.width  = w;
            entry.height = h;
            entry.texW   = texW;
            entry.texH   = texH;
            g_textCache[key] = entry;
        } else {
            static bool s_loggedLock = false;
            if (!s_loggedLock) {
                s_loggedLock = true;
                celog::Write("TextTex LockRect failed: hr=0x%lx", static_cast<unsigned long>(hrLock));
            }
            tex->Release();
        }
    } else {
        static bool s_loggedCreate = false;
        if (!s_loggedCreate) {
            s_loggedCreate = true;
            celog::Write("TextTex CreateTexture failed: w=%d h=%d hr=0x%lx",
                         w, h, static_cast<unsigned long>(hrTex));
        }
    }

    SelectObject(hdc, oldBmp);
    DeleteObject(bmp);
    SelectObject(hdc, oldFont);
    DeleteDC(hdc);
    return entry;
}

void SetColorOnlyStage(IDirect3DDevice9* dev) {
    dev->SetTexture(0, nullptr);
    dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
    dev->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_DIFFUSE);
    dev->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
    dev->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_DIFFUSE);
    dev->SetFVF(kFvf2D);
}

void SetTexturedStage(IDirect3DDevice9* dev, IDirect3DTexture9* tex) {
    dev->SetTexture(0, tex);
    dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_MODULATE);
    dev->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
    dev->SetTextureStageState(0, D3DTSS_COLORARG2, D3DTA_DIFFUSE);
    dev->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_MODULATE);
    dev->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE);
    dev->SetTextureStageState(0, D3DTSS_ALPHAARG2, D3DTA_DIFFUSE);
    dev->SetFVF(kFvf2DTex);
}

} // namespace

void Renderer::OnLostDevice() {
    for (auto& kv : g_textCache) {
        if (kv.second.tex) {
            kv.second.tex->Release();
        }
    }
    g_textCache.clear();
    if (g_lockBtnAtlas) {
        g_lockBtnAtlas->Release();
        g_lockBtnAtlas = nullptr;
    }
    g_lockAtlasAttempted = false;
}

void Renderer::ReleaseAll() {
    OnLostDevice();

    if (g_fontNormal) { DeleteObject(g_fontNormal); g_fontNormal = nullptr; }
    if (g_fontBold)   { DeleteObject(g_fontBold);   g_fontBold   = nullptr; }
}

void Renderer::DrawFilledRect(IDirect3DDevice9* dev, float x, float y, float w, float h, D3DCOLOR color) {
    if (!dev || w <= 0.0f || h <= 0.0f) return;
    const Vertex2D verts[4] = {
        {x,     y,     0.0f, 1.0f, color},
        {x + w, y,     0.0f, 1.0f, color},
        {x,     y + h, 0.0f, 1.0f, color},
        {x + w, y + h, 0.0f, 1.0f, color},
    };
    SetColorOnlyStage(dev);
    dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, verts, sizeof(Vertex2D));
}

void Renderer::DrawGradientRectV(IDirect3DDevice9* dev, float x, float y, float w, float h,
                                 D3DCOLOR topColor, D3DCOLOR bottomColor) {
    if (!dev || w <= 0.0f || h <= 0.0f) return;
    const Vertex2D verts[4] = {
        {x,     y,     0.0f, 1.0f, topColor},
        {x + w, y,     0.0f, 1.0f, topColor},
        {x,     y + h, 0.0f, 1.0f, bottomColor},
        {x + w, y + h, 0.0f, 1.0f, bottomColor},
    };
    SetColorOnlyStage(dev);
    dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, verts, sizeof(Vertex2D));
}

void Renderer::DrawRectOutline(IDirect3DDevice9* dev, float x, float y, float w, float h,
                               D3DCOLOR color, float thickness) {
    if (!dev || w <= 0.0f || h <= 0.0f || thickness <= 0.0f) return;
    DrawFilledRect(dev, x, y, w, thickness, color);
    DrawFilledRect(dev, x, y + h - thickness, w, thickness, color);
    DrawFilledRect(dev, x, y + thickness, thickness, h - 2.0f * thickness, color);
    DrawFilledRect(dev, x + w - thickness, y + thickness, thickness, h - 2.0f * thickness, color);
}

void Renderer::DrawLockIcon(IDirect3DDevice9* dev, float x, float y, D3DCOLOR bodyColor, D3DCOLOR shackleColor) {
    if (!dev) return;
    constexpr D3DCOLOR kDark = 0xE8120E0A;
    // Shackle arch (9x11 total footprint)
    DrawFilledRect(dev, x + 2.0f, y + 0.0f, 5.0f, 1.0f, kDark);
    DrawFilledRect(dev, x + 1.0f, y + 1.0f, 1.0f, 4.0f, kDark);
    DrawFilledRect(dev, x + 7.0f, y + 1.0f, 1.0f, 4.0f, kDark);
    DrawFilledRect(dev, x + 2.0f, y + 1.0f, 5.0f, 1.0f, shackleColor);
    DrawFilledRect(dev, x + 2.0f, y + 2.0f, 1.0f, 3.0f, shackleColor);
    DrawFilledRect(dev, x + 6.0f, y + 2.0f, 1.0f, 3.0f, shackleColor);

    // Body with dark outline and keyhole
    DrawFilledRect(dev, x + 0.0f, y + 4.0f, 9.0f, 7.0f, kDark);
    DrawFilledRect(dev, x + 1.0f, y + 5.0f, 7.0f, 5.0f, bodyColor);
    DrawFilledRect(dev, x + 4.0f, y + 6.0f, 1.0f, 3.0f, kDark);
}

void Renderer::DrawSearchIcon(IDirect3DDevice9* dev, float x, float y, D3DCOLOR color) {
    if (!dev) return;
    // Compact 9x9 magnifying glass pixel icon
    DrawFilledRect(dev, x + 1.0f, y + 0.0f, 4.0f, 1.0f, color);
    DrawFilledRect(dev, x + 1.0f, y + 5.0f, 4.0f, 1.0f, color);
    DrawFilledRect(dev, x + 0.0f, y + 1.0f, 1.0f, 4.0f, color);
    DrawFilledRect(dev, x + 5.0f, y + 1.0f, 1.0f, 4.0f, color);
    DrawFilledRect(dev, x + 5.0f, y + 5.0f, 1.0f, 1.0f, color);
    DrawFilledRect(dev, x + 6.0f, y + 6.0f, 1.0f, 1.0f, color);
    DrawFilledRect(dev, x + 7.0f, y + 7.0f, 2.0f, 2.0f, color);
}

void Renderer::DrawClearIcon(IDirect3DDevice9* dev, float x, float y, D3DCOLOR color) {
    if (!dev) return;
    // Compact 7x7 'x' icon
    for (int i = 0; i < 7; ++i) {
        DrawFilledRect(dev, x + static_cast<float>(i), y + static_cast<float>(i), 1.0f, 1.0f, color);
        DrawFilledRect(dev, x + static_cast<float>(6 - i), y + static_cast<float>(i), 1.0f, 1.0f, color);
    }
}

void Renderer::DrawLockButtonSprite(IDirect3DDevice9* dev, float x, float y, bool active, bool hovered, bool pressed) {
    if (!dev) return;
    const int row = active ? 0 : 1; // Row 0 = closed padlock (active), Row 1 = open padlock (inactive)
    const int col = pressed ? 2 : (hovered ? 1 : 0);

    IDirect3DTexture9* atlas = GetOrCreateLockButtonAtlas(dev);
    if (atlas) {
        constexpr float kAtlasSize = 64.0f;
        constexpr float kCellW     = 16.0f;
        constexpr float kCellH     = 18.0f;

        const float fx = static_cast<float>(static_cast<int>(x)) - 0.5f;
        const float fy = static_cast<float>(static_cast<int>(y)) - 0.5f;
        const float fw = static_cast<float>(kLockBtnWidth);
        const float fh = static_cast<float>(kLockBtnHeight);

        const float u0 = (static_cast<float>(col) * kCellW) / kAtlasSize;
        const float v0 = (static_cast<float>(row) * kCellH) / kAtlasSize;
        const float u1 = (static_cast<float>(col) * kCellW + fw) / kAtlasSize;
        const float v1 = (static_cast<float>(row) * kCellH + fh) / kAtlasSize;

        const Vertex2DTex verts[4] = {
            {fx,      fy,      0.0f, 1.0f, 0xFFFFFFFFu, u0, v0},
            {fx + fw, fy,      0.0f, 1.0f, 0xFFFFFFFFu, u1, v0},
            {fx,      fy + fh, 0.0f, 1.0f, 0xFFFFFFFFu, u0, v1},
            {fx + fw, fy + fh, 0.0f, 1.0f, 0xFFFFFFFFu, u1, v1},
        };
        SetTexturedStage(dev, atlas);
        dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, verts, sizeof(Vertex2DTex));
        SetColorOnlyStage(dev);
        return;
    }

    // Pixel-exact untextured fallback if texture creation is unavailable.
    const uint32_t* sprite = kLockButtonSprites[row][col];
    for (int py = 0; py < kLockBtnHeight; ++py) {
        for (int px = 0; px < kLockBtnWidth; ++px) {
            const uint32_t argb = sprite[py * kLockBtnWidth + px];
            if ((argb >> 24) > 0) {
                DrawFilledRect(dev, x + static_cast<float>(px), y + static_cast<float>(py), 1.0f, 1.0f, argb);
            }
        }
    }
}

void Renderer::DrawTextLabel(IDirect3DDevice9* dev, const wchar_t* text, float x, float y,
                             D3DCOLOR color, bool bold, bool shadow) {
    if (!dev || !text || !text[0]) return;
    const TextTexEntry e = GetOrCreateTextTexture(dev, text, bold);
    if (!e.tex) return;

    const float fx = static_cast<float>(static_cast<int>(x)) - 0.5f;
    const float fy = static_cast<float>(static_cast<int>(y)) - 0.5f;
    const float fw = static_cast<float>(e.width);
    const float fh = static_cast<float>(e.height);
    const float uMax = (e.texW > 0) ? (fw / static_cast<float>(e.texW)) : 1.0f;
    const float vMax = (e.texH > 0) ? (fh / static_cast<float>(e.texH)) : 1.0f;

    SetTexturedStage(dev, e.tex);

    if (shadow) {
        const D3DCOLOR shCol = ((color >> 24) > 0x80) ? 0xD8000000u : (color & 0xFF000000u);
        const Vertex2DTex sverts[4] = {
            {fx + 1.0f,      fy + 1.0f,      0.0f, 1.0f, shCol, 0.0f, 0.0f},
            {fx + fw + 1.0f, fy + 1.0f,      0.0f, 1.0f, shCol, uMax, 0.0f},
            {fx + 1.0f,      fy + fh + 1.0f, 0.0f, 1.0f, shCol, 0.0f, vMax},
            {fx + fw + 1.0f, fy + fh + 1.0f, 0.0f, 1.0f, shCol, uMax, vMax},
        };
        dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, sverts, sizeof(Vertex2DTex));
    }

    const Vertex2DTex verts[4] = {
        {fx,      fy,      0.0f, 1.0f, color, 0.0f, 0.0f},
        {fx + fw, fy,      0.0f, 1.0f, color, uMax, 0.0f},
        {fx,      fy + fh, 0.0f, 1.0f, color, 0.0f, vMax},
        {fx + fw, fy + fh, 0.0f, 1.0f, color, uMax, vMax},
    };
    dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, verts, sizeof(Vertex2DTex));
    SetColorOnlyStage(dev);
}

void Renderer::MeasureTextLabel(const wchar_t* text, bool bold, int& outW, int& outH) {
    outW = 0;
    outH = 0;
    if (!text || !text[0]) return;

    const std::wstring key = MakeCacheKey(text, bold);
    auto it = g_textCache.find(key);
    if (it != g_textCache.end()) {
        outW = it->second.width;
        outH = it->second.height;
        return;
    }

    EnsureFonts();
    HDC hdc = CreateCompatibleDC(nullptr);
    if (!hdc) return;
    HGDIOBJ oldFont = SelectObject(hdc, bold ? g_fontBold : g_fontNormal);
    RECT rc{0, 0, 0, 0};
    DrawTextW(hdc, text, -1, &rc, DT_CALCRECT | DT_NOPREFIX | DT_SINGLELINE);
    outW = (rc.right - rc.left) + 2;
    outH = (rc.bottom - rc.top) + 2;
    SelectObject(hdc, oldFont);
    DeleteDC(hdc);
}

} // namespace ui
