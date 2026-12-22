#include "UIRenderer.hpp"
#include "ActionBarCharSprites.hpp"
#include "ColorPopoverSprites.hpp"
#include "CoopArenaHudSprites.hpp"
#include "ItemTimerUiSprites.hpp"
#include "LockButtonSprites.hpp"
#include "Logger.hpp"
#include "RowLockSprites.hpp"
#include "TimerSkillIconSprite.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <unordered_map>
#include <vector>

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
IDirect3DTexture9*                             g_colorPopoverAtlas = nullptr;
bool                                           g_colorPopoverAtlasAttempted = false;
IDirect3DTexture9*                             g_stackDigitsAtlas = nullptr;
bool                                           g_stackDigitsAtlasAttempted = false;
IDirect3DTexture9*                             g_timerSkillIconTex = nullptr;
bool                                           g_timerSkillIconAttempted = false;
IDirect3DTexture9*                             g_actionBarCharAtlas = nullptr;
bool                                           g_actionBarCharAttempted = false;
IDirect3DTexture9*                             g_timerUiSheetTex = nullptr;
bool                                           g_timerUiSheetAttempted = false;
IDirect3DTexture9*                             g_coopHudSheetTex = nullptr;
bool                                           g_coopHudSheetAttempted = false;
uint16_t                                       g_borderHue = 0;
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

float HueToRgbChannel(float p, float q, float t) {
    if (t < 0.0f) t += 1.0f;
    if (t > 1.0f) t -= 1.0f;
    if (t < 1.0f / 6.0f) return p + (q - p) * 6.0f * t;
    if (t < 0.5f)        return q;
    if (t < 2.0f / 3.0f) return p + (q - p) * (2.0f / 3.0f - t) * 6.0f;
    return p;
}

uint32_t HslToArgbBytes(float h, float s, float l, uint32_t alphaByte) {
    const float q = (l < 0.5f) ? (l * (1.0f + s)) : (l + s - l * s);
    const float p = 2.0f * l - q;
    const auto toByte = [](float v) -> uint32_t {
        const long iv = std::lround(v * 255.0f);
        return static_cast<uint32_t>(iv < 0 ? 0 : (iv > 255 ? 255 : iv));
    };
    const uint32_t nr = toByte(HueToRgbChannel(p, q, h + 1.0f / 3.0f));
    const uint32_t ng = toByte(HueToRgbChannel(p, q, h));
    const uint32_t nb = toByte(HueToRgbChannel(p, q, h - 1.0f / 3.0f));
    return (alphaByte << 24) | (nr << 16) | (ng << 8) | nb;
}

uint32_t RotateHueARGB(uint32_t argb, uint16_t hueDegrees) {
    const uint32_t a = (argb >> 24) & 0xFFu;
    if (hueDegrees == 0 || a == 0) return argb;

    const float r = static_cast<float>((argb >> 16) & 0xFFu) / 255.0f;
    const float g = static_cast<float>((argb >> 8)  & 0xFFu) / 255.0f;
    const float b = static_cast<float>(argb & 0xFFu) / 255.0f;

    const float maxC = (std::max)({r, g, b});
    const float minC = (std::min)({r, g, b});
    const float d    = maxC - minC;
    if (d <= 0.0001f) return argb;

    const float l = 0.5f * (maxC + minC);
    const float s = (l > 0.5f) ? (d / (2.0f - maxC - minC)) : (d / (maxC + minC));
    float h = 0.0f;
    if (maxC == r) {
        h = (g - b) / d + (g < b ? 6.0f : 0.0f);
    } else if (maxC == g) {
        h = (b - r) / d + 2.0f;
    } else {
        h = (r - g) / d + 4.0f;
    }
    h = std::fmod((h / 6.0f) + static_cast<float>(hueDegrees) / 360.0f, 1.0f);
    if (h < 0.0f) h += 1.0f;

    return HslToArgbBytes(h, s, l, a);
}

void BlitSpriteToAtlas(const D3DLOCKED_RECT& lr, int dstX0, int dstY0, const uint32_t* sprite, int w, int h, uint16_t hueDegrees = 0) {
    auto* dstRows = static_cast<uint8_t*>(lr.pBits);
    for (int y = 0; y < h; ++y) {
        auto* dst = reinterpret_cast<uint32_t*>(dstRows + (dstY0 + y) * lr.Pitch);
        for (int x = 0; x < w; ++x) {
            dst[dstX0 + x] = RotateHueARGB(sprite[y * w + x], hueDegrees);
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
    // 4 slot-lock 12x12 corner brackets at y=36, x=0 / 14 / 28 / 42 (Hue-rotated)
    for (int c = 0; c < 4; ++c) {
        BlitSpriteToAtlas(lr, c * 14, 36, kSlotLockCorners[c], kSlotCornerSize, kSlotCornerSize, g_borderHue);
    }
    // 2 slot-lock 18x5 centered clasp ornaments at y=50, x=0 / 20 (Hue-rotated)
    for (int c = 0; c < 2; ++c) {
        BlitSpriteToAtlas(lr, c * 20, 50, kSlotLockClasps[c], kSlotClaspWidth, kSlotClaspHeight, g_borderHue);
    }
    tex->UnlockRect(0);
    celog::Write("RowLockAtlas created cleanly (64x64)");
    g_rowLockAtlas = tex;
    return g_rowLockAtlas;
}

IDirect3DTexture9* GetOrCreateColorPopoverAtlas(IDirect3DDevice9* dev) {
    if (g_colorPopoverAtlas) return g_colorPopoverAtlas;
    if (g_colorPopoverAtlasAttempted || !dev) return nullptr;
    g_colorPopoverAtlasAttempted = true;

    constexpr int kAtlasSize = 256;
    D3DLOCKED_RECT lr{};
    IDirect3DTexture9* tex = CreateBlankAtlasTexture(dev, kAtlasSize, lr, "ColorPopoverAtlas");
    if (!tex) return nullptr;

    // 1. Speech bubble background at (0, 0), 196x142
    BlitSpriteToAtlas(lr, 0, 0, kPopoverBg, kPopoverBgWidth, kPopoverBgHeight);
    // 2. Slider frame at (0, 144), 180x12
    BlitSpriteToAtlas(lr, 0, 144, kPopoverSliderFrame, kPopoverSliderFrameWidth, kPopoverSliderFrameHeight);
    // 3. Hue spectrum gradient masked by slider-mask at (0, 158), 172x8
    auto* dstRows = static_cast<uint8_t*>(lr.pBits);
    for (int py = 0; py < kPopoverSliderMaskHeight; ++py) {
        auto* dst = reinterpret_cast<uint32_t*>(dstRows + (158 + py) * lr.Pitch);
        for (int px = 0; px < kPopoverSliderMaskWidth; ++px) {
            const uint8_t alpha = kPopoverSliderMaskAlpha[py * kPopoverSliderMaskWidth + px];
            if (alpha == 0) {
                dst[px] = 0;
                continue;
            }
            const float h = std::fmod(
                39.5f / 360.0f + static_cast<float>(px) / static_cast<float>(kPopoverSliderMaskWidth - 1),
                1.0f);
            dst[px] = HslToArgbBytes(h, 1.0f, 0.50f, static_cast<uint32_t>(alpha));
        }
    }
    // 4. Close buttons (default/hover/pressed) at (198, 0 / 20 / 40), 18x18 each
    for (int c = 0; c < 3; ++c) {
        BlitSpriteToAtlas(lr, 198, c * 20, kPopoverCloseSprites[c], kPopoverCloseSize, kPopoverCloseSize);
    }
    // 5. Swatch frames (default/selected) at (198, 60 / 84), 22x22 each
    for (int c = 0; c < 2; ++c) {
        BlitSpriteToAtlas(lr, 198, 60 + c * 24, kPopoverSwatchFrames[c], kPopoverSwatchSize, kPopoverSwatchSize);
    }
    // 6. Slider thumb at (222, 60), 16x22
    BlitSpriteToAtlas(lr, 222, 60, kPopoverSliderThumb, kPopoverSliderThumbWidth, kPopoverSliderThumbHeight);
    // 7. White rounded swatch mask at (222, 84), 16x16 (vertex tint fills preset color)
    for (int py = 0; py < kPopoverSwatchMaskSize; ++py) {
        auto* dst = reinterpret_cast<uint32_t*>(dstRows + (84 + py) * lr.Pitch);
        for (int px = 0; px < kPopoverSwatchMaskSize; ++px) {
            const uint8_t alpha = kPopoverSwatchMaskAlpha[py * kPopoverSwatchMaskSize + px];
            dst[222 + px] = (alpha > 0) ? ((static_cast<uint32_t>(alpha) << 24) | 0x00FFFFFFu) : 0u;
        }
    }

    tex->UnlockRect(0);
    celog::Write("ColorPopoverAtlas created cleanly (256x256)");
    g_colorPopoverAtlas = tex;
    return g_colorPopoverAtlas;
}

constexpr int kStackDigitCellW = 7;
constexpr int kStackDigitCellH = 13;

void EnsureFonts();

IDirect3DTexture9* GetOrCreateStackDigitsAtlas(IDirect3DDevice9* dev) {
    if (g_stackDigitsAtlas) return g_stackDigitsAtlas;
    if (g_stackDigitsAtlasAttempted || !dev) return nullptr;
    g_stackDigitsAtlasAttempted = true;

    EnsureFonts();
    HDC hdc = CreateCompatibleDC(nullptr);
    if (!hdc) return nullptr;

    constexpr int kScratch = 24;
    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize        = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth       = kScratch;
    bmi.bmiHeader.biHeight      = -kScratch;
    bmi.bmiHeader.biPlanes      = 1;
    bmi.bmiHeader.biBitCount    = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    uint32_t* dibPixels = nullptr;
    HBITMAP bmp = CreateDIBSection(hdc, &bmi, DIB_RGB_COLORS, reinterpret_cast<void**>(&dibPixels), nullptr, 0);
    if (!bmp || !dibPixels) {
        if (bmp) DeleteObject(bmp);
        DeleteDC(hdc);
        return nullptr;
    }

    HGDIOBJ oldBmp  = SelectObject(hdc, bmp);
    HGDIOBJ oldFont = SelectObject(hdc, g_fontStack);
    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, RGB(255, 255, 255));

    struct DigitMask {
        std::array<uint8_t, kScratch * kScratch> px{};
        int minX = kScratch;
        int maxX = -1;
        int minY = kScratch;
        int maxY = -1;
    };
    std::array<DigitMask, 10> masks{};
    int globalMinY = kScratch;
    int globalMaxY = -1;

    for (int d = 0; d < 10; ++d) {
        std::memset(dibPixels, 0, static_cast<size_t>(kScratch) * kScratch * 4);
        wchar_t ch[2] = {static_cast<wchar_t>(L'0' + d), L'\0'};
        RECT drawRc{4, 4, kScratch, kScratch};
        DrawTextW(hdc, ch, 1, &drawRc, DT_LEFT | DT_TOP | DT_NOPREFIX | DT_SINGLELINE | DT_NOCLIP);
        GdiFlush();

        auto& m = masks[static_cast<size_t>(d)];
        for (int y = 0; y < kScratch; ++y) {
            for (int x = 0; x < kScratch; ++x) {
                const uint32_t col = dibPixels[y * kScratch + x];
                const uint8_t r = static_cast<uint8_t>((col >> 16) & 0xFF);
                const uint8_t g = static_cast<uint8_t>((col >> 8) & 0xFF);
                const uint8_t b = static_cast<uint8_t>(col & 0xFF);
                const uint8_t v = (std::max)({r, g, b});
                m.px[static_cast<size_t>(y * kScratch + x)] = v;
                if (v > 0) {
                    if (x < m.minX) m.minX = x;
                    if (x > m.maxX) m.maxX = x;
                    if (y < m.minY) m.minY = y;
                    if (y > m.maxY) m.maxY = y;
                    if (y < globalMinY) globalMinY = y;
                    if (y > globalMaxY) globalMaxY = y;
                }
            }
        }
    }

    SelectObject(hdc, oldFont);
    SelectObject(hdc, oldBmp);
    DeleteObject(bmp);
    DeleteDC(hdc);

    if (globalMaxY < globalMinY) return nullptr;

    constexpr int kAtlasSize = 64;
    D3DLOCKED_RECT lr{};
    IDirect3DTexture9* tex = CreateBlankAtlasTexture(dev, kAtlasSize, lr, "StackDigitsAtlas");
    if (!tex) return nullptr;

    const int globalInkH  = (globalMaxY - globalMinY + 1);
    const int outlinedH   = globalInkH + 2;
    const int dstOffY     = (std::max)(0, (kStackDigitCellH - 1) - outlinedH);
    auto* dstRows         = static_cast<uint8_t*>(lr.pBits);

    for (int d = 0; d < 10; ++d) {
        const auto& m = masks[static_cast<size_t>(d)];
        if (m.maxX < m.minX) continue;

        const int inkW      = (m.maxX - m.minX + 1);
        const int outlinedW = inkW + 2;
        const int dstOffX   = (std::max)(0, (kStackDigitCellW - outlinedW + 1) / 2);
        const int cellX     = (d % 6) * 10;
        const int cellY     = (d / 6) * 14;

        auto sampleMask = [&](int sx, int sy) -> uint8_t {
            if (sx < 0 || sy < 0 || sx >= kScratch || sy >= kScratch) return 0;
            return m.px[static_cast<size_t>(sy * kScratch + sx)];
        };

        for (int cy = 0; cy < kStackDigitCellH; ++cy) {
            if (cy < dstOffY || cy >= dstOffY + outlinedH) continue;
            auto* dst = reinterpret_cast<uint32_t*>(dstRows + (cellY + cy) * lr.Pitch);
            for (int cx = 0; cx < kStackDigitCellW; ++cx) {
                if (cx < dstOffX || cx >= dstOffX + outlinedW) continue;
                const int sx = (m.minX - 1) + (cx - dstOffX);
                const int sy = (globalMinY - 1) + (cy - dstOffY);
                const uint8_t a = sampleMask(sx, sy);
                uint8_t outA = a;
                for (int dy = -1; dy <= 1; ++dy) {
                    for (int dx = -1; dx <= 1; ++dx) {
                        const uint8_t nb = sampleMask(sx + dx, sy + dy);
                        if (nb > outA) outA = nb;
                    }
                }
                dst[cellX + cx] = (static_cast<uint32_t>(outA) << 24) |
                                  (static_cast<uint32_t>(a) << 16) |
                                  (static_cast<uint32_t>(a) << 8) |
                                  static_cast<uint32_t>(a);
            }
        }
    }

    tex->UnlockRect(0);
    celog::Write("StackDigitsAtlas created cleanly (64x64, cell=%dx%d)", kStackDigitCellW, kStackDigitCellH);
    g_stackDigitsAtlas = tex;
    return g_stackDigitsAtlas;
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

    HFONT font = bold ? g_fontBold : g_fontNormal;
    HGDIOBJ oldFont = SelectObject(hdc, font);

    RECT calcRc{0, 0, 0, 0};
    DrawTextW(hdc, text, -1, &calcRc, DT_CALCRECT | DT_NOPREFIX | DT_SINGLELINE);
    const int dibPad = 1;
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
    if (g_colorPopoverAtlas) {
        g_colorPopoverAtlas->Release();
        g_colorPopoverAtlas = nullptr;
    }
    g_colorPopoverAtlasAttempted = false;
    if (g_stackDigitsAtlas) {
        g_stackDigitsAtlas->Release();
        g_stackDigitsAtlas = nullptr;
    }
    g_stackDigitsAtlasAttempted = false;
    if (g_timerSkillIconTex) {
        g_timerSkillIconTex->Release();
        g_timerSkillIconTex = nullptr;
    }
    g_timerSkillIconAttempted = false;
    if (g_actionBarCharAtlas) {
        g_actionBarCharAtlas->Release();
        g_actionBarCharAtlas = nullptr;
    }
    g_actionBarCharAttempted = false;
    if (g_timerUiSheetTex) {
        g_timerUiSheetTex->Release();
        g_timerUiSheetTex = nullptr;
    }
    g_timerUiSheetAttempted = false;
    if (g_coopHudSheetTex) {
        g_coopHudSheetTex->Release();
        g_coopHudSheetTex = nullptr;
    }
    g_coopHudSheetAttempted = false;
}

void Renderer::ReleaseAll() {
    OnLostDevice();

    if (g_fontNormal) { DeleteObject(g_fontNormal); g_fontNormal = nullptr; }
    if (g_fontBold)   { DeleteObject(g_fontBold);   g_fontBold   = nullptr; }
    if (g_fontStack)  { DeleteObject(g_fontStack);  g_fontStack  = nullptr; }
}

void Renderer::SetBorderHue(uint16_t hueDegrees) {
    const uint16_t norm = static_cast<uint16_t>(hueDegrees % 360u);
    if (g_borderHue == norm) return;
    g_borderHue = norm;
    if (g_rowLockAtlas) {
        g_rowLockAtlas->Release();
        g_rowLockAtlas = nullptr;
    }
    g_rowLockAtlasAttempted = false;
    if (g_colorPopoverAtlas) {
        g_colorPopoverAtlas->Release();
        g_colorPopoverAtlas = nullptr;
    }
    g_colorPopoverAtlasAttempted = false;
    if (g_stackDigitsAtlas) {
        g_stackDigitsAtlas->Release();
        g_stackDigitsAtlas = nullptr;
    }
    g_stackDigitsAtlasAttempted = false;
    if (g_timerSkillIconTex) {
        g_timerSkillIconTex->Release();
        g_timerSkillIconTex = nullptr;
    }
    g_timerSkillIconAttempted = false;
    if (g_actionBarCharAtlas) {
        g_actionBarCharAtlas->Release();
        g_actionBarCharAtlas = nullptr;
    }
    g_actionBarCharAttempted = false;
    if (g_timerUiSheetTex) {
        g_timerUiSheetTex->Release();
        g_timerUiSheetTex = nullptr;
    }
    g_timerUiSheetAttempted = false;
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

void Renderer::DrawColorPopoverBg(IDirect3DDevice9* dev, float x, float y) {
    if (!dev) return;
    IDirect3DTexture9* atlas = GetOrCreateColorPopoverAtlas(dev);
    if (atlas) {
        DrawAtlasQuad(dev, atlas, 256.0f, x, y, 0, 0, kPopoverBgWidth, kPopoverBgHeight, 0xFFFFFFFFu);
        return;
    }
    DrawPixelSpriteFallback(dev, x, y, kPopoverBg, kPopoverBgWidth, kPopoverBgHeight);
}

void Renderer::DrawColorPopoverClose(IDirect3DDevice9* dev, float x, float y, bool hovered, bool pressed) {
    if (!dev) return;
    const int col = pressed ? 2 : (hovered ? 1 : 0);
    IDirect3DTexture9* atlas = GetOrCreateColorPopoverAtlas(dev);
    if (atlas) {
        DrawAtlasQuad(dev, atlas, 256.0f, x, y, 198, col * 20, kPopoverCloseSize, kPopoverCloseSize, 0xFFFFFFFFu);
        return;
    }
    DrawPixelSpriteFallback(dev, x, y, kPopoverCloseSprites[col], kPopoverCloseSize, kPopoverCloseSize);
}

void Renderer::DrawColorPopoverSwatch(IDirect3DDevice9* dev, float x, float y, D3DCOLOR fillColor, bool selected) {
    if (!dev) return;
    const int frameIdx = selected ? 1 : 0;
    IDirect3DTexture9* atlas = GetOrCreateColorPopoverAtlas(dev);
    if (atlas) {
        DrawAtlasQuad(dev, atlas, 256.0f, x, y, 198, 60 + frameIdx * 24,
                      kPopoverSwatchSize, kPopoverSwatchSize, 0xFFFFFFFFu);
        DrawAtlasQuad(dev, atlas, 256.0f, x + 3.0f, y + 3.0f, 222, 84,
                      kPopoverSwatchMaskSize, kPopoverSwatchMaskSize, fillColor);
        return;
    }
    DrawPixelSpriteFallback(dev, x, y, kPopoverSwatchFrames[frameIdx], kPopoverSwatchSize, kPopoverSwatchSize);
}

void Renderer::DrawColorPopoverSlider(IDirect3DDevice9* dev, float x, float y, uint16_t curHue) {
    if (!dev) return;
    const float thumbCenterX = (x + 4.0f) +
        (static_cast<float>(curHue % 360u) / 359.0f) * static_cast<float>(kPopoverSliderMaskWidth - 1);
    const float thumbX = thumbCenterX - static_cast<float>(kPopoverSliderThumbWidth) * 0.5f;
    const float thumbY = y - 5.0f;

    IDirect3DTexture9* atlas = GetOrCreateColorPopoverAtlas(dev);
    if (atlas) {
        DrawAtlasQuad(dev, atlas, 256.0f, x, y, 0, 144,
                      kPopoverSliderFrameWidth, kPopoverSliderFrameHeight, 0xFFFFFFFFu);
        DrawAtlasQuad(dev, atlas, 256.0f, x + 4.0f, y + 2.0f, 0, 158,
                      kPopoverSliderMaskWidth, kPopoverSliderMaskHeight, 0xFFFFFFFFu);
        DrawAtlasQuad(dev, atlas, 256.0f, thumbX, thumbY, 222, 60,
                      kPopoverSliderThumbWidth, kPopoverSliderThumbHeight, 0xFFFFFFFFu);
        return;
    }
    DrawPixelSpriteFallback(dev, x, y, kPopoverSliderFrame, kPopoverSliderFrameWidth, kPopoverSliderFrameHeight);
    DrawPixelSpriteFallback(dev, thumbX, thumbY, kPopoverSliderThumb,
                            kPopoverSliderThumbWidth, kPopoverSliderThumbHeight);
}

void Renderer::DrawStackCount(IDirect3DDevice9* dev, uint16_t count, float rightX, float bottomY, D3DCOLOR color) {
    if (!dev || count == 0) return;
    IDirect3DTexture9* atlas = GetOrCreateStackDigitsAtlas(dev);
    if (!atlas) return;

    char buf[16]{};
    const int len = std::snprintf(buf, sizeof(buf), "%u", static_cast<unsigned>(count));
    if (len <= 0) return;

    const float startX = static_cast<float>(static_cast<int>(rightX) - len * kStackDigitCellW);
    const float startY = static_cast<float>(static_cast<int>(bottomY) - kStackDigitCellH);
    for (int i = 0; i < len; ++i) {
        const int d = buf[i] - '0';
        if (d < 0 || d > 9) continue;
        const int col = d % 6;
        const int row = d / 6;
        DrawAtlasQuad(dev, atlas, 64.0f,
                      startX + static_cast<float>(i * kStackDigitCellW), startY,
                      col * 10, row * 14, kStackDigitCellW, kStackDigitCellH, color);
    }
}

void Renderer::DrawTextureRect(IDirect3DDevice9* dev, IDirect3DTexture9* tex,
                               float x, float y, float w, float h, D3DCOLOR tint) {
    if (!dev || !tex || w <= 0.0f || h <= 0.0f) return;
    const float fx = static_cast<float>(static_cast<int>(x)) - 0.5f;
    const float fy = static_cast<float>(static_cast<int>(y)) - 0.5f;
    const Vertex2DTex verts[4] = {
        {fx,     fy,     0.0f, 1.0f, tint, 0.0f, 0.0f},
        {fx + w, fy,     0.0f, 1.0f, tint, 1.0f, 0.0f},
        {fx,     fy + h, 0.0f, 1.0f, tint, 0.0f, 1.0f},
        {fx + w, fy + h, 0.0f, 1.0f, tint, 1.0f, 1.0f},
    };
    SetTexturedStage(dev, tex);
    dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, verts, sizeof(Vertex2DTex));
    SetColorOnlyStage(dev);
}

void Renderer::DrawTextureSubRect(IDirect3DDevice9* dev, IDirect3DTexture9* tex, float texW, float texH,
                                  float x, float y, float w, float h,
                                  int srcX, int srcY, int srcW, int srcH, D3DCOLOR tint) {
    if (!dev || !tex || texW <= 0.0f || texH <= 0.0f || w <= 0.0f || h <= 0.0f || srcW <= 0 || srcH <= 0) {
        return;
    }
    const float fx = static_cast<float>(static_cast<int>(x)) - 0.5f;
    const float fy = static_cast<float>(static_cast<int>(y)) - 0.5f;
    const float u0 = static_cast<float>(srcX) / texW;
    const float u1 = static_cast<float>(srcX + srcW) / texW;
    const float v0 = static_cast<float>(srcY) / texH;
    const float v1 = static_cast<float>(srcY + srcH) / texH;
    const Vertex2DTex verts[4] = {
        {fx,     fy,     0.0f, 1.0f, tint, u0, v0},
        {fx + w, fy,     0.0f, 1.0f, tint, u1, v0},
        {fx,     fy + h, 0.0f, 1.0f, tint, u0, v1},
        {fx + w, fy + h, 0.0f, 1.0f, tint, u1, v1},
    };
    SetTexturedStage(dev, tex);
    dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, verts, sizeof(Vertex2DTex));
    SetColorOnlyStage(dev);
}

void Renderer::DrawThreeSliceH(IDirect3DDevice9* dev, IDirect3DTexture9* tex, float texW, float texH,
                               float x, float y, float w, float h,
                               int srcX, int srcY, int srcW, int srcH, int capW, D3DCOLOR tint) {
    if (!dev || !tex || w <= 0.0f || h <= 0.0f) return;
    if (capW <= 0 || static_cast<float>(capW * 2) >= w || capW * 2 >= srcW) {
        DrawTextureSubRect(dev, tex, texW, texH, x, y, w, h, srcX, srcY, srcW, srcH, tint);
        return;
    }
    const float cf = static_cast<float>(capW);
    const int midSrcW = srcW - capW * 2;
    const float midDstW = w - cf * 2.0f;
    DrawTextureSubRect(dev, tex, texW, texH, x, y, cf, h, srcX, srcY, capW, srcH, tint);
    DrawTextureSubRect(dev, tex, texW, texH, x + cf, y, midDstW, h, srcX + capW, srcY, midSrcW, srcH, tint);
    DrawTextureSubRect(dev, tex, texW, texH, x + cf + midDstW, y, cf, h, srcX + srcW - capW, srcY, capW, srcH, tint);
}

void Renderer::DrawNineSlice(IDirect3DDevice9* dev, IDirect3DTexture9* tex, float texW, float texH,
                             float x, float y, float w, float h,
                             int srcX, int srcY, int srcW, int srcH,
                             int padL, int padT, int padR, int padB, D3DCOLOR tint) {
    if (!dev || !tex || w <= 0.0f || h <= 0.0f) return;
    const float fL = static_cast<float>(padL);
    const float fT = static_cast<float>(padT);
    const float fR = static_cast<float>(padR);
    const float fB = static_cast<float>(padB);
    const float midW = w - fL - fR;
    const float midH = h - fT - fB;
    const int srcMidW = srcW - padL - padR;
    const int srcMidH = srcH - padT - padB;
    if (midW <= 0.0f || midH <= 0.0f || srcMidW <= 0 || srcMidH <= 0) {
        DrawTextureSubRect(dev, tex, texW, texH, x, y, w, h, srcX, srcY, srcW, srcH, tint);
        return;
    }

    const int sx[3] = { srcX, srcX + padL, srcX + srcW - padR };
    const int sw[3] = { padL, srcMidW, padR };
    const float dx[3] = { x, x + fL, x + fL + midW };
    const float dw[3] = { fL, midW, fR };

    const int sy[3] = { srcY, srcY + padT, srcY + srcH - padB };
    const int sh[3] = { padT, srcMidH, padB };
    const float dy[3] = { y, y + fT, y + fT + midH };
    const float dh[3] = { fT, midH, fB };

    for (int r = 0; r < 3; ++r) {
        if (dh[r] <= 0.0f || sh[r] <= 0) continue;
        for (int c = 0; c < 3; ++c) {
            if (dw[c] <= 0.0f || sw[c] <= 0) continue;
            DrawTextureSubRect(dev, tex, texW, texH, dx[c], dy[r], dw[c], dh[r], sx[c], sy[r], sw[c], sh[r], tint);
        }
    }
}

void Renderer::DrawTimerSkillIcon(IDirect3DDevice9* dev, float x, float y, float w, float h,
                                  bool active, bool showDot, D3DCOLOR tint) {
    if (!dev || w <= 0.0f || h <= 0.0f) return;
    if (!g_timerSkillIconTex && !g_timerSkillIconAttempted) {
        g_timerSkillIconAttempted = true;
        D3DLOCKED_RECT lr{};
        IDirect3DTexture9* tex = CreateBlankAtlasTexture(dev, kTimerSkillIconSize, lr, "TimerSkillIcon");
        if (tex) {
            auto* rows = static_cast<uint8_t*>(lr.pBits);
            for (int py = 0; py < kTimerSkillIconSize; ++py) {
                auto* dst = reinterpret_cast<uint32_t*>(rows + py * lr.Pitch);
                for (int px = 0; px < kTimerSkillIconSize; ++px) {
                    dst[px] = kTimerSkillIconPixels[py * kTimerSkillIconSize + px];
                }
            }
            tex->UnlockRect(0);
            g_timerSkillIconTex = tex;
        }
    }

    if (g_timerSkillIconTex) {
        DrawTextureRect(dev, g_timerSkillIconTex, x, y, w, h, tint);
    } else {
        DrawFilledRect(dev, x, y, w, h, 0xFF6C5535u);
        DrawRectOutline(dev, x, y, w, h, 0xFFE8C872u, 1.0f);
    }

    if (active && showDot) {
        // Subtle green dot indicator in top-right of skill icon (avoids hotbar key labels at top-left).
        const float dotX = x + w - 8.0f;
        const float dotY = y + 2.0f;
        DrawFilledRect(dev, dotX, dotY, 6.0f, 6.0f, 0xE832D958u);
        DrawRectOutline(dev, dotX, dotY, 6.0f, 6.0f, 0xFF103A1Au, 1.0f);
    }
}

void Renderer::DrawActionBarKeyLabel(IDirect3DDevice9* dev, int menuSlotIdx, float slotX, float slotY) {
    if (!dev || menuSlotIdx < 0 || menuSlotIdx >= 36) return;

    if (!g_actionBarCharAtlas && !g_actionBarCharAttempted) {
        g_actionBarCharAttempted = true;
        D3DLOCKED_RECT lr{};
        IDirect3DTexture9* tex = CreateBlankAtlasTexture(dev, kActionBarCharAtlasW, lr, "ActionBarChars");
        if (tex) {
            auto* rows = static_cast<uint8_t*>(lr.pBits);
            std::memset(rows, 0, static_cast<size_t>(kActionBarCharAtlasW) * static_cast<size_t>(lr.Pitch));
            for (int py = 0; py < kActionBarCharAtlasH; ++py) {
                auto* dst = reinterpret_cast<uint32_t*>(rows + py * lr.Pitch);
                for (int px = 0; px < kActionBarCharAtlasW; ++px) {
                    dst[px] = kActionBarCharAtlasPixels[py * kActionBarCharAtlasW + px];
                }
            }
            tex->UnlockRect(0);
            g_actionBarCharAtlas = tex;
        }
    }
    if (!g_actionBarCharAtlas) return;

    const int keyIdx = menuSlotIdx % 12;
    const ActionBarCharGlyph& g = kActionBarCharGlyphs[keyIdx];
    const float atlasSz = static_cast<float>(kActionBarCharAtlasW);

    float drawX = slotX + static_cast<float>(g.offsetX);
    const float drawY = slotY + static_cast<float>(g.offsetY);
    if (menuSlotIdx >= 12) {
        // Secondary Menu.xml rows: C1..C= (12..23) and A1..A= (24..35)
        const wchar_t* prefix = (menuSlotIdx < 24) ? L"C" : L"A";
        DrawOutlinedTextLabel(dev, prefix, slotX + 0.0f, slotY - 1.0f, 0xFFFFFFFFu, 0xFF000000u, true);
        drawX = slotX + 7.0f + static_cast<float>(g.offsetX);
    }

    DWORD prevMinFilter = D3DTEXF_LINEAR;
    DWORD prevMagFilter = D3DTEXF_LINEAR;
    dev->GetSamplerState(0, D3DSAMP_MINFILTER, &prevMinFilter);
    dev->GetSamplerState(0, D3DSAMP_MAGFILTER, &prevMagFilter);
    dev->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_POINT);
    dev->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_POINT);
    DrawTextureSubRect(dev, g_actionBarCharAtlas, atlasSz, atlasSz,
                       drawX, drawY,
                       static_cast<float>(g.w), static_cast<float>(g.h),
                       g.srcX, 0, g.w, g.h, 0xFFFFFFFFu);
    dev->SetSamplerState(0, D3DSAMP_MINFILTER, prevMinFilter);
    dev->SetSamplerState(0, D3DSAMP_MAGFILTER, prevMagFilter);
}

void Renderer::DrawTimerUiSubRect(IDirect3DDevice9* dev, float x, float y, float w, float h,
                                  int srcX, int srcY, int srcW, int srcH, D3DCOLOR tint) {
    if (!dev || w <= 0.0f || h <= 0.0f || srcW <= 0 || srcH <= 0) return;
    if (!g_timerUiSheetTex && !g_timerUiSheetAttempted) {
        g_timerUiSheetAttempted = true;
        D3DLOCKED_RECT lr{};
        IDirect3DTexture9* tex = CreateBlankAtlasTexture(dev, kTimerUiTexSize, lr, "TimerUiSheet");
        if (tex) {
            auto* rows = static_cast<uint8_t*>(lr.pBits);
            std::memset(rows, 0, static_cast<size_t>(kTimerUiTexSize) * static_cast<size_t>(lr.Pitch));
            int px = 0;
            int py = 0;
            for (uint32_t i = 0; i < kTimerUiRunCount && py < kTimerUiSheetH; ++i) {
                uint32_t rem = kTimerUiRuns[i].count;
                const uint32_t col = kTimerUiRuns[i].argb;
                while (rem > 0 && py < kTimerUiSheetH) {
                    const int take = (std::min)(static_cast<int>(rem), kTimerUiSheetW - px);
                    auto* dst = reinterpret_cast<uint32_t*>(rows + py * lr.Pitch) + px;
                    if (col != 0) {
                        for (int k = 0; k < take; ++k) dst[k] = col;
                    }
                    px += take;
                    rem -= static_cast<uint32_t>(take);
                    if (px >= kTimerUiSheetW) {
                        px = 0;
                        ++py;
                    }
                }
            }
            tex->UnlockRect(0);
            g_timerUiSheetTex = tex;
        }
    }
    if (!g_timerUiSheetTex) return;
    DrawTextureSubRect(dev, g_timerUiSheetTex,
                       static_cast<float>(kTimerUiTexSize),
                       static_cast<float>(kTimerUiTexSize),
                       x, y, w, h, srcX, srcY, srcW, srcH, tint);
}

namespace {

// Self-contained RFC 1950/1951 zlib inflate (stored, fixed Huffman, dynamic Huffman)
// so embedded HUD sprite atlases decode with zero external DLL dependencies.
struct HuffTree {
    uint16_t counts[16]{};
    uint16_t symbols[288]{};
};

void BuildHuffTree(HuffTree& tree, const uint8_t* lengths, int numSyms) {
    std::memset(tree.counts, 0, sizeof(tree.counts));
    for (int i = 0; i < numSyms; ++i) {
        if (lengths[i] < 16) ++tree.counts[lengths[i]];
    }
    tree.counts[0] = 0;
    uint16_t offs[16]{};
    uint16_t sum = 0;
    for (int bits = 1; bits <= 15; ++bits) {
        offs[bits] = sum;
        sum = static_cast<uint16_t>(sum + tree.counts[bits]);
    }
    for (int i = 0; i < numSyms; ++i) {
        if (lengths[i] != 0 && lengths[i] < 16) {
            tree.symbols[offs[lengths[i]]++] = static_cast<uint16_t>(i);
        }
    }
}

struct BitStream {
    const uint8_t* src = nullptr;
    size_t         len = 0;
    size_t         pos = 0;
    uint32_t       tag = 0;
    int            cnt = 0;

    bool Ensure(int n) {
        while (cnt < n) {
            if (pos >= len) return false;
            tag |= static_cast<uint32_t>(src[pos++]) << cnt;
            cnt += 8;
        }
        return true;
    }

    int ReadBits(int n, int base = 0) {
        if (n == 0) return base;
        if (!Ensure(n)) return -1;
        const int val = static_cast<int>(tag & ((1u << n) - 1u));
        tag >>= n;
        cnt -= n;
        return val + base;
    }

    int DecodeSym(const HuffTree& tree) {
        int sum = 0;
        int cur = 0;
        for (int lenBits = 1; lenBits <= 15; ++lenBits) {
            const int b = ReadBits(1);
            if (b < 0) return -1;
            cur = 2 * cur + b;
            const int count = tree.counts[lenBits];
            sum += count;
            cur -= count;
            if (cur < 0) {
                const int idx = sum + cur;
                return (idx >= 0 && idx < 288) ? static_cast<int>(tree.symbols[idx]) : -1;
            }
        }
        return -1;
    }
};

bool DecompressZlib(const uint8_t* src, size_t srcLen, uint8_t* dst, size_t dstCap, size_t& outLen) {
    outLen = 0;
    if (!src || srcLen < 6 || !dst) return false;
    const uint8_t cmf = src[0];
    const uint8_t flg = src[1];
    if ((cmf & 0x0Fu) != 8u || (((static_cast<uint16_t>(cmf) << 8) | flg) % 31u) != 0u || (flg & 0x20u) != 0u) {
        return false;
    }

    static constexpr uint8_t kClcOrder[19] = {
        16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15
    };
    static constexpr uint8_t kLenBits[30] = {
        0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2,
        3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0, 6
    };
    static constexpr uint16_t kLenBase[30] = {
        3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31,
        35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258, 323
    };
    static constexpr uint8_t kDistBits[30] = {
        0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6,
        7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13
    };
    static constexpr uint16_t kDistBase[30] = {
        1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193,
        257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577
    };

    HuffTree fixedLit{}, fixedDist{};
    {
        uint8_t fl[288]{};
        for (int i = 0; i <= 143; ++i) fl[i] = 8;
        for (int i = 144; i <= 255; ++i) fl[i] = 9;
        for (int i = 256; i <= 279; ++i) fl[i] = 7;
        for (int i = 280; i <= 287; ++i) fl[i] = 8;
        BuildHuffTree(fixedLit, fl, 288);
        uint8_t fd[32]{};
        for (int i = 0; i < 32; ++i) fd[i] = 5;
        BuildHuffTree(fixedDist, fd, 32);
    }

    BitStream bs{src, srcLen - 4, 2, 0, 0};
    size_t wp = 0;
    int bfinal = 0;
    HuffTree dynLit{}, dynDist{}, codeTree{};
    uint8_t lengths[320]{};

    do {
        bfinal = bs.ReadBits(1);
        const int btype = bs.ReadBits(2);
        if (bfinal < 0 || btype < 0 || btype == 3) return false;

        if (btype == 0) {
            bs.tag = 0;
            bs.cnt = 0;
            if (bs.pos + 4 > bs.len) return false;
            const uint16_t ulen = static_cast<uint16_t>(bs.src[bs.pos]) |
                                  (static_cast<uint16_t>(bs.src[bs.pos + 1]) << 8);
            const uint16_t inv = static_cast<uint16_t>(bs.src[bs.pos + 2]) |
                                 (static_cast<uint16_t>(bs.src[bs.pos + 3]) << 8);
            bs.pos += 4;
            if (ulen != static_cast<uint16_t>(~inv) || bs.pos + ulen > bs.len || wp + ulen > dstCap) {
                return false;
            }
            std::memcpy(dst + wp, bs.src + bs.pos, ulen);
            bs.pos += ulen;
            wp += ulen;
            continue;
        }

        const HuffTree* lt = &fixedLit;
        const HuffTree* dt = &fixedDist;
        if (btype == 2) {
            const int hlit  = bs.ReadBits(5, 257);
            const int hdist = bs.ReadBits(5, 1);
            const int hclen = bs.ReadBits(4, 4);
            if (hlit < 257 || hlit > 286 || hdist < 1 || hdist > 32 || hclen < 4) return false;

            std::memset(lengths, 0, sizeof(lengths));
            for (int i = 0; i < hclen; ++i) {
                const int v = bs.ReadBits(3);
                if (v < 0) return false;
                lengths[kClcOrder[i]] = static_cast<uint8_t>(v);
            }
            BuildHuffTree(codeTree, lengths, 19);

            const int total = hlit + hdist;
            int idx = 0;
            while (idx < total) {
                const int sym = bs.DecodeSym(codeTree);
                if (sym < 0) return false;
                int rep = 1;
                uint8_t val = static_cast<uint8_t>(sym);
                if (sym == 16) {
                    if (idx == 0) return false;
                    val = lengths[idx - 1];
                    rep = bs.ReadBits(2, 3);
                } else if (sym == 17) {
                    val = 0;
                    rep = bs.ReadBits(3, 3);
                } else if (sym == 18) {
                    val = 0;
                    rep = bs.ReadBits(7, 11);
                }
                if (rep < 1 || idx + rep > total) return false;
                for (int r = 0; r < rep; ++r) lengths[idx++] = val;
            }
            BuildHuffTree(dynLit, lengths, hlit);
            BuildHuffTree(dynDist, lengths + hlit, hdist);
            lt = &dynLit;
            dt = &dynDist;
        }

        for (;;) {
            const int sym = bs.DecodeSym(*lt);
            if (sym < 0) return false;
            if (sym == 256) break;
            if (sym < 256) {
                if (wp >= dstCap) return false;
                dst[wp++] = static_cast<uint8_t>(sym);
            } else {
                const int li = sym - 257;
                if (li < 0 || li >= 30) return false;
                const int matchLen = bs.ReadBits(kLenBits[li], kLenBase[li]);
                const int dsym = bs.DecodeSym(*dt);
                if (matchLen < 3 || dsym < 0 || dsym >= 30) return false;
                const int dist = bs.ReadBits(kDistBits[dsym], kDistBase[dsym]);
                if (dist <= 0 || static_cast<size_t>(dist) > wp || wp + static_cast<size_t>(matchLen) > dstCap) {
                    return false;
                }
                for (int k = 0; k < matchLen; ++k) {
                    dst[wp] = dst[wp - static_cast<size_t>(dist)];
                    ++wp;
                }
            }
        }
    } while (!bfinal);

    outLen = wp;
    return true;
}

} // namespace

void Renderer::DrawCoopHudSubRect(IDirect3DDevice9* dev, float x, float y, float w, float h,
                                  int srcX, int srcY, int srcW, int srcH, D3DCOLOR tint) {
    if (!dev || w <= 0.0f || h <= 0.0f || srcW <= 0 || srcH <= 0) return;
    if (!g_coopHudSheetTex && !g_coopHudSheetAttempted) {
        g_coopHudSheetAttempted = true;
        std::vector<uint8_t> raw(kCoopHudRawSize, 0);
        size_t decodedLen = 0;
        if (!DecompressZlib(kCoopHudZlibData, kCoopHudZlibSize, raw.data(), raw.size(), decodedLen) ||
            decodedLen != kCoopHudRawSize) {
            celog::Write("CoopHudSheet DecompressZlib failed: decoded=%u expected=%u",
                         static_cast<unsigned>(decodedLen),
                         static_cast<unsigned>(kCoopHudRawSize));
        } else {
            D3DLOCKED_RECT lr{};
            IDirect3DTexture9* tex = CreateBlankAtlasTexture(dev, kCoopHudTexSize, lr, "CoopHudSheet");
            if (tex) {
                auto* rows = static_cast<uint8_t*>(lr.pBits);
                const size_t rowBytes = static_cast<size_t>(kCoopHudSheetW) * 4u;
                for (int py = 0; py < kCoopHudSheetH; ++py) {
                    std::memcpy(rows + py * lr.Pitch,
                                raw.data() + static_cast<size_t>(py) * rowBytes,
                                rowBytes);
                }
                tex->UnlockRect(0);
                g_coopHudSheetTex = tex;
            }
        }
    }
    if (!g_coopHudSheetTex) return;
    DrawTextureSubRect(dev, g_coopHudSheetTex,
                       static_cast<float>(kCoopHudTexSize),
                       static_cast<float>(kCoopHudTexSize),
                       x, y, w, h, srcX, srcY, srcW, srcH, tint);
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

void Renderer::DrawOutlinedTextLabel(IDirect3DDevice9* dev, const wchar_t* text, float x, float y,
                                     D3DCOLOR color, D3DCOLOR outlineColor, bool bold) {
    if (!dev || !text || !text[0]) return;
    static constexpr int kOffsets[8][2] = {
        {-1, -1}, {0, -1}, {1, -1},
        {-1,  0},          {1,  0},
        {-1,  1}, {0,  1}, {1,  1},
    };
    for (const auto& off : kOffsets) {
        DrawTextLabel(dev, text, x + static_cast<float>(off[0]), y + static_cast<float>(off[1]),
                      outlineColor, bold, false);
    }
    DrawTextLabel(dev, text, x, y, color, bold, false);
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
