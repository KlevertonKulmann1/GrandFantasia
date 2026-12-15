#include "UIRenderer.hpp"
#include "LockButtonSprites.hpp"
#include "Logger.hpp"
#include "RowLockSprites.hpp"

#include <cstdio>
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
IDirect3DTexture9*                             g_rowLockAtlas = nullptr;
bool                                           g_rowLockAtlasAttempted = false;
HFONT g_fontNormal = nullptr;
HFONT g_fontBold   = nullptr;
HFONT g_fontStack  = nullptr;

IDirect3DTexture9* CreateBlankAtlasTexture(IDirect3DDevice9* dev, int size, D3DLOCKED_RECT& outLocked, const char* tag) {
    DWORD lockFlags = 0;
    IDirect3DTexture9* tex = nullptr;
    HRESULT hr = dev->CreateTexture(static_cast<UINT>(size), static_cast<UINT>(size), 1, 0,
                                    D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &tex, nullptr);
    if (FAILED(hr) || !tex) {
        lockFlags = D3DLOCK_DISCARD;
        hr = dev->CreateTexture(static_cast<UINT>(size), static_cast<UINT>(size), 1, D3DUSAGE_DYNAMIC,
                                D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &tex, nullptr);
    }
    if (FAILED(hr) || !tex) {
        celog::Write("%s CreateTexture failed: hr=0x%lx", tag, static_cast<unsigned long>(hr));
        return nullptr;
    }
    const HRESULT hrLock = tex->LockRect(0, &outLocked, nullptr, lockFlags);
    if (FAILED(hrLock)) {
        celog::Write("%s LockRect failed: hr=0x%lx", tag, static_cast<unsigned long>(hrLock));
        tex->Release();
        return nullptr;
    }
    auto* dstRows = static_cast<uint8_t*>(outLocked.pBits);
    for (int y = 0; y < size; ++y) {
        std::memset(dstRows + y * outLocked.Pitch, 0, static_cast<size_t>(size) * 4);
    }
    return tex;
}

void BlitSpriteToAtlas(const D3DLOCKED_RECT& lr, int dstX0, int dstY0, const uint32_t* sprite, int w, int h) {
    auto* dstRows = static_cast<uint8_t*>(lr.pBits);
    for (int y = 0; y < h; ++y) {
        auto* dst = reinterpret_cast<uint32_t*>(dstRows + (dstY0 + y) * lr.Pitch);
        for (int x = 0; x < w; ++x) {
            dst[dstX0 + x] = sprite[y * w + x];
        }
    }
}

IDirect3DTexture9* GetOrCreateLockButtonAtlas(IDirect3DDevice9* dev) {
    if (g_lockBtnAtlas) return g_lockBtnAtlas;
    if (g_lockAtlasAttempted || !dev) return nullptr;
    g_lockAtlasAttempted = true;

    constexpr int kAtlasSize = 64;
    constexpr int kCellW     = 16;
    constexpr int kCellH     = 18;
    D3DLOCKED_RECT lr{};
    IDirect3DTexture9* tex = CreateBlankAtlasTexture(dev, kAtlasSize, lr, "LockBtnAtlas");
    if (!tex) return nullptr;

    for (int row = 0; row < 2; ++row) {
        for (int col = 0; col < 3; ++col) {
            BlitSpriteToAtlas(lr, col * kCellW, row * kCellH,
                              kLockButtonSprites[row][col], kLockBtnWidth, kLockBtnHeight);
        }
    }
    tex->UnlockRect(0);
    celog::Write("LockBtnAtlas created cleanly (64x64)");
    g_lockBtnAtlas = tex;
    return g_lockBtnAtlas;
}

IDirect3DTexture9* GetOrCreateRowLockAtlas(IDirect3DDevice9* dev) {
    if (g_rowLockAtlas) return g_rowLockAtlas;
    if (g_rowLockAtlasAttempted || !dev) return nullptr;
    g_rowLockAtlasAttempted = true;

    constexpr int kAtlasSize = 64;
    D3DLOCKED_RECT lr{};
    IDirect3DTexture9* tex = CreateBlankAtlasTexture(dev, kAtlasSize, lr, "RowLockAtlas");
    if (!tex) return nullptr;

    // 6 row-lock tab states at y=0 / y=18, x=0 / 18 / 36 (with 2px spacing)
    for (int row = 0; row < 2; ++row) {
        for (int col = 0; col < 3; ++col) {
            BlitSpriteToAtlas(lr, col * 18, row * 18,
                              kRowLockButtonSprites[row][col], kRowLockBtnWidth, kRowLockBtnHeight);
        }
    }
    // 4 slot-lock 12x12 corner brackets at y=36, x=0 / 14 / 28 / 42
    for (int c = 0; c < 4; ++c) {
        BlitSpriteToAtlas(lr, c * 14, 36, kSlotLockCorners[c], kSlotCornerSize, kSlotCornerSize);
    }
    // 2 slot-lock 18x5 centered clasp ornaments at y=50, x=0 / 20
    for (int c = 0; c < 2; ++c) {
        BlitSpriteToAtlas(lr, c * 20, 50, kSlotLockClasps[c], kSlotClaspWidth, kSlotClaspHeight);
    }
    tex->UnlockRect(0);
    celog::Write("RowLockAtlas created cleanly (64x64)");
    g_rowLockAtlas = tex;
    return g_rowLockAtlas;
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
    if (!g_fontStack) {
        g_fontStack = CreateFontW(
            -11, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
            NONANTIALIASED_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Arial");
    }
}

std::wstring MakeCacheKey(const wchar_t* text, bool bold, bool outlined = false) {
    std::wstring k = outlined ? L"S:" : (bold ? L"B:" : L"N:");
    if (text) k += text;
    return k;
}

TextTexEntry GetOrCreateTextTexture(IDirect3DDevice9* dev, const wchar_t* text, bool bold, bool outlined = false) {
    const std::wstring key = MakeCacheKey(text, bold, outlined);
    auto it = g_textCache.find(key);
    if (it != g_textCache.end()) {
        return it->second;
    }

    if (g_textCache.size() >= 384) {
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

    HFONT font = outlined ? g_fontStack : (bold ? g_fontBold : g_fontNormal);
    HGDIOBJ oldFont = SelectObject(hdc, font);
    if (outlined) {
        SetTextCharacterExtra(hdc, 2);
    }

    RECT calcRc{0, 0, 0, 0};
    DrawTextW(hdc, text, -1, &calcRc, DT_CALCRECT | DT_NOPREFIX | DT_SINGLELINE);
    const int dibPad = outlined ? 2 : 1;
    const int dibW   = (calcRc.right - calcRc.left) + dibPad * 2;
    const int dibH   = (calcRc.bottom - calcRc.top) + dibPad * 2;

    if (dibW <= dibPad * 2 || dibH <= dibPad * 2) {
        SelectObject(hdc, oldFont);
        DeleteDC(hdc);
        return entry;
    }

    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize        = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth       = dibW;
    bmi.bmiHeader.biHeight      = -dibH; // top-down
    bmi.bmiHeader.biPlanes      = 1;
    bmi.bmiHeader.biBitCount    = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    uint32_t* dibPixels = nullptr;
    HBITMAP bmp = CreateDIBSection(hdc, &bmi, DIB_RGB_COLORS, reinterpret_cast<void**>(&dibPixels), nullptr, 0);
    if (!bmp || !dibPixels) {
        static bool s_loggedDib = false;
        if (!s_loggedDib) {
            s_loggedDib = true;
            celog::Write("CreateDIBSection failed: w=%d h=%d err=%lu", dibW, dibH, GetLastError());
        }
        if (bmp) DeleteObject(bmp);
        SelectObject(hdc, oldFont);
        DeleteDC(hdc);
        return entry;
    }

    HGDIOBJ oldBmp = SelectObject(hdc, bmp);
    std::memset(dibPixels, 0, static_cast<size_t>(dibW) * static_cast<size_t>(dibH) * 4);

    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, RGB(255, 255, 255));
    RECT drawRc{dibPad, dibPad, dibW - dibPad, dibH - dibPad};
    DrawTextW(hdc, text, -1, &drawRc, DT_LEFT | DT_TOP | DT_NOPREFIX | DT_SINGLELINE);
    GdiFlush();

    auto sampleDib = [&](int x, int y) -> uint8_t {
        if (x < 0 || y < 0 || x >= dibW || y >= dibH) return 0;
        const uint32_t px = dibPixels[y * dibW + x];
        const uint8_t r = static_cast<uint8_t>((px >> 16) & 0xFF);
        const uint8_t g = static_cast<uint8_t>((px >> 8) & 0xFF);
        const uint8_t b = static_cast<uint8_t>(px & 0xFF);
        return (r > g) ? ((r > b) ? r : b) : ((g > b) ? g : b);
    };

    int srcMinX = 0, srcMinY = 0;
    int w = dibW, h = dibH;
    if (outlined) {
        int minX = dibW, minY = dibH, maxX = -1, maxY = -1;
        for (int y = 0; y < dibH; ++y) {
            for (int x = 0; x < dibW; ++x) {
                if (sampleDib(x, y) > 0) {
                    if (x < minX) minX = x;
                    if (y < minY) minY = y;
                    if (x > maxX) maxX = x;
                    if (y > maxY) maxY = y;
                }
            }
        }
        if (maxX < minX || maxY < minY) {
            SelectObject(hdc, oldBmp);
            DeleteObject(bmp);
            SelectObject(hdc, oldFont);
            DeleteDC(hdc);
            return entry;
        }
        srcMinX = minX - 1;
        srcMinY = minY - 1;
        w = (maxX - minX + 1) + 2;
        h = (maxY - minY + 1) + 2;
    }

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
                for (int x = 0; x < texW; ++x) {
                    if (x >= w) {
                        dst[x] = 0;
                        continue;
                    }
                    const int sx = srcMinX + x;
                    const int sy = srcMinY + y;
                    const uint8_t a = sampleDib(sx, sy);
                    if (!outlined) {
                        if (a > 0) ++nonZero;
                        dst[x] = (static_cast<uint32_t>(a) << 24) | 0x00FFFFFFu;
                    } else {
                        uint8_t outA = a;
                        for (int dy = -1; dy <= 1; ++dy) {
                            for (int dx = -1; dx <= 1; ++dx) {
                                const uint8_t nb = sampleDib(sx + dx, sy + dy);
                                if (nb > outA) outA = nb;
                            }
                        }
                        if (outA > 0) ++nonZero;
                        dst[x] = (static_cast<uint32_t>(outA) << 24) |
                                 (static_cast<uint32_t>(a) << 16) |
                                 (static_cast<uint32_t>(a) << 8) |
                                 static_cast<uint32_t>(a);
                    }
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

void DrawAtlasQuad(IDirect3DDevice9* dev, IDirect3DTexture9* atlas, float atlasSize,
                   float x, float y, int srcX, int srcY, int w, int h,
                   D3DCOLOR color = 0xFFFFFFFFu, bool mirrorX = false) {
    const float fx = static_cast<float>(static_cast<int>(x)) - 0.5f;
    const float fy = static_cast<float>(static_cast<int>(y)) - 0.5f;
    const float fw = static_cast<float>(w);
    const float fh = static_cast<float>(h);

    float u0 = static_cast<float>(srcX) / atlasSize;
    float u1 = static_cast<float>(srcX + w) / atlasSize;
    if (mirrorX) {
        const float tmp = u0;
        u0 = u1;
        u1 = tmp;
    }
    const float v0 = static_cast<float>(srcY) / atlasSize;
    const float v1 = static_cast<float>(srcY + h) / atlasSize;

    const Vertex2DTex verts[4] = {
        {fx,      fy,      0.0f, 1.0f, color, u0, v0},
        {fx + fw, fy,      0.0f, 1.0f, color, u1, v0},
        {fx,      fy + fh, 0.0f, 1.0f, color, u0, v1},
        {fx + fw, fy + fh, 0.0f, 1.0f, color, u1, v1},
    };
    SetTexturedStage(dev, atlas);
    dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, verts, sizeof(Vertex2DTex));
    SetColorOnlyStage(dev);
}

void DrawPixelSpriteFallback(IDirect3DDevice9* dev, float x, float y,
                             const uint32_t* sprite, int w, int h, bool mirrorX = false) {
    for (int py = 0; py < h; ++py) {
        for (int px = 0; px < w; ++px) {
            const int sx = mirrorX ? (w - 1 - px) : px;
            const uint32_t argb = sprite[py * w + sx];
            if ((argb >> 24) > 0) {
                Renderer::DrawFilledRect(dev, x + static_cast<float>(px), y + static_cast<float>(py), 1.0f, 1.0f, argb);
            }
        }
    }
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
    if (g_rowLockAtlas) {
        g_rowLockAtlas->Release();
        g_rowLockAtlas = nullptr;
    }
    g_rowLockAtlasAttempted = false;
}

void Renderer::ReleaseAll() {
    OnLostDevice();

    if (g_fontNormal) { DeleteObject(g_fontNormal); g_fontNormal = nullptr; }
    if (g_fontBold)   { DeleteObject(g_fontBold);   g_fontBold   = nullptr; }
    if (g_fontStack)  { DeleteObject(g_fontStack);  g_fontStack  = nullptr; }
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
        DrawAtlasQuad(dev, atlas, 64.0f, x, y, col * 16, row * 18, kLockBtnWidth, kLockBtnHeight);
        return;
    }

    DrawPixelSpriteFallback(dev, x, y, kLockButtonSprites[row][col], kLockBtnWidth, kLockBtnHeight);
}

void Renderer::DrawRowLockButtonSprite(IDirect3DDevice9* dev, float x, float y,
                                       bool locked, bool hovered, bool pressed, bool mirrorX) {
    if (!dev) return;
    const int row = locked ? 0 : 1; // Row 0 = closed padlock (row locked), Row 1 = open padlock
    const int col = pressed ? 2 : (hovered ? 1 : 0);

    IDirect3DTexture9* atlas = GetOrCreateRowLockAtlas(dev);
    if (atlas) {
        DrawAtlasQuad(dev, atlas, 64.0f, x, y, col * 18, row * 18,
                      kRowLockBtnWidth, kRowLockBtnHeight, 0xFFFFFFFFu, mirrorX);
        return;
    }

    DrawPixelSpriteFallback(dev, x, y, kRowLockButtonSprites[row][col],
                            kRowLockBtnWidth, kRowLockBtnHeight, mirrorX);
}

void Renderer::DrawSlotLockCorners(IDirect3DDevice9* dev, float x, float y, float w, float h, D3DCOLOR tint) {
    DrawSlotLockSpanFrame(dev, x, y, w, h, false, tint);
}

void Renderer::DrawSlotLockSpanFrame(IDirect3DDevice9* dev, float x, float y, float w, float h,
                                     bool withCenterClasps, D3DCOLOR tint) {
    if (!dev || w < static_cast<float>(kSlotCornerSize) || h < static_cast<float>(kSlotCornerSize)) return;

    const float cs = static_cast<float>(kSlotCornerSize);
    const float coords[4][2] = {
        {x,          y},
        {x + w - cs, y},
        {x,          y + h - cs},
        {x + w - cs, y + h - cs},
    };

    const bool drawClasps = withCenterClasps &&
                            w >= static_cast<float>(kSlotClaspWidth + 16) &&
                            h >= static_cast<float>(kSlotClaspHeight * 2);
    const float claspX = static_cast<float>(static_cast<int>(x) + (static_cast<int>(w) - kSlotClaspWidth + 1) / 2);
    const float claspTopY = y;
    const float claspBotY = y + h - static_cast<float>(kSlotClaspHeight);

    IDirect3DTexture9* atlas = GetOrCreateRowLockAtlas(dev);
    if (atlas) {
        for (int c = 0; c < 4; ++c) {
            DrawAtlasQuad(dev, atlas, 64.0f, coords[c][0], coords[c][1],
                          c * 14, 36, kSlotCornerSize, kSlotCornerSize, tint);
        }
        if (drawClasps) {
            DrawAtlasQuad(dev, atlas, 64.0f, claspX, claspTopY,
                          0, 50, kSlotClaspWidth, kSlotClaspHeight, tint);
            DrawAtlasQuad(dev, atlas, 64.0f, claspX, claspBotY,
                          20, 50, kSlotClaspWidth, kSlotClaspHeight, tint);
        }
        return;
    }

    for (int c = 0; c < 4; ++c) {
        DrawPixelSpriteFallback(dev, coords[c][0], coords[c][1], kSlotLockCorners[c],
                                kSlotCornerSize, kSlotCornerSize);
    }
    if (drawClasps) {
        DrawPixelSpriteFallback(dev, claspX, claspTopY, kSlotLockClasps[0], kSlotClaspWidth, kSlotClaspHeight);
        DrawPixelSpriteFallback(dev, claspX, claspBotY, kSlotLockClasps[1], kSlotClaspWidth, kSlotClaspHeight);
    }
}

void Renderer::DrawStackCount(IDirect3DDevice9* dev, uint16_t count, float rightX, float bottomY, D3DCOLOR color) {
    if (!dev || count == 0) return;
    wchar_t buf[16]{};
    std::swprintf(buf, 16, L"%u", static_cast<unsigned>(count));

    const TextTexEntry e = GetOrCreateTextTexture(dev, buf, false, true);
    if (!e.tex) return;

    const float fx = static_cast<float>(static_cast<int>(rightX) - e.width) - 0.5f;
    const float fy = static_cast<float>(static_cast<int>(bottomY) - e.height) - 0.5f;
    const float fw = static_cast<float>(e.width);
    const float fh = static_cast<float>(e.height);
    const float uMax = (e.texW > 0) ? (fw / static_cast<float>(e.texW)) : 1.0f;
    const float vMax = (e.texH > 0) ? (fh / static_cast<float>(e.texH)) : 1.0f;

    const Vertex2DTex verts[4] = {
        {fx,      fy,      0.0f, 1.0f, color, 0.0f, 0.0f},
        {fx + fw, fy,      0.0f, 1.0f, color, uMax, 0.0f},
        {fx,      fy + fh, 0.0f, 1.0f, color, 0.0f, vMax},
        {fx + fw, fy + fh, 0.0f, 1.0f, color, uMax, vMax},
    };
    SetTexturedStage(dev, e.tex);
    dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, verts, sizeof(Vertex2DTex));
    SetColorOnlyStage(dev);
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
