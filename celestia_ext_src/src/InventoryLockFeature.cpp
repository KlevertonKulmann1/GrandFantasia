#include "InventoryLockFeature.hpp"
#include "ColorPopoverSprites.hpp"
#include "CoopArenaHudFeature.hpp"
#include "D3D9Hook.hpp"
#include "GameStructs.hpp"
#include "HookEngine.hpp"
#include "ItemTimerFeature.hpp"
#include "LockButtonSprites.hpp"
#include "Logger.hpp"
#include "RowLockSprites.hpp"
#include "RunwayWrapFeature.hpp"
#include "SlotLockManager.hpp"
#include "UIRenderer.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <cwctype>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace feat {
namespace {

enum class AnchorSide { Left, Right };

struct PanelConfig {
    int            containerType;
    uintptr_t      globalPtrAddr;
    size_t         maxWidOffset;
    bool           hasToggleButton;
    int            anchorWid;
    AnchorSide     anchorSide;
    int            anchorGap;
    AnchorSide     rowTabSide;
    bool           hasSearchBar;
    int            searchHelpWid;
    int            searchMinTitleGap;
    int            searchMaxWidth;
    const wchar_t* title;
};

constexpr std::array<PanelConfig, 3> kPanels = {{
    { 0, gf::addr::g_pInventoryUI,    0xB0, true,  7000, AnchorSide::Left,  4, AnchorSide::Right, true,  9000,  88, 184, L"Mochila e Sprite"  },
    { 8, gf::addr::g_pElfInventoryUI, 0xB0, false,    0, AnchorSide::Left,  0, AnchorSide::Left,  false,    0,   0,   0, L"Mochila do Sprite" },
    { 4, gf::addr::g_pStorageUI,      0xBC, true,  7000, AnchorSide::Right, 4, AnchorSide::Left,  true,  9000,  72, 150, L"Banco"             },
}};

constexpr size_t kMaxTrackedRows = 24;

struct VisibleSlotRect {
    uint16_t    bagId      = 0;
    uint16_t    slotIdx    = 0;
    uint32_t    itemId     = 0;
    uint16_t    stackCount = 0;
    gf::RectI32 rect{};
};

struct VisibleSlotRow {
    int32_t             top       = 0;
    int32_t             bottom    = 0;
    bool                allLocked = false;
    gf::RectI32         drawRect{};
    gf::RectI32         hitRect{};
    std::vector<size_t> slotIndices;
};

struct PanelRuntimeState {
    bool                         visible   = false;
    bool                         hasButton = false;
    bool                         hasSearch = false;
    bool                         editMode  = false;
    gf::RectI32                  winRect{};
    gf::RectI32                  panelRect{};
    gf::RectI32                  btnRect{};
    gf::RectI32                  searchRect{};
    gf::RectI32                  searchClearRect{};
    std::vector<VisibleSlotRect> slots;
    std::vector<VisibleSlotRow>  rows;
    std::vector<gf::RectI32>     occluders;
    std::vector<gf::RectI32>     visibleClips;
};

struct SearchBoxState {
    std::wstring query;
    size_t       caretPos = 0;
};

std::mutex                              g_uiMutex;
std::array<PanelRuntimeState, 3>        g_panelStates{};
std::array<SearchBoxState, 3>           g_searchStates{};
std::array<std::array<float, kMaxTrackedRows>, 3> g_rowSlideAnim{};
std::array<bool, 3>                     g_panelWasVisible{};
DWORD                                   g_lastAnimTick      = 0;
int                                     g_focusedSearchIdx  = -1;
std::unordered_map<uint32_t, std::wstring> g_itemNameCache;
bool                                    g_brushActive       = false;
int                                     g_brushPanelIdx     = -1;
int                                     g_pressedBtnIdx     = -1;
int                                     g_pressedRowPanelIdx = -1;
int                                     g_pressedRowIdx     = -1;
bool                                    g_brushTargetState  = true;
bool                                    g_swallowNextLBtnUp = false;
bool                                    g_swallowNextRBtnUp = false;
bool                                    g_swallowNextMBtnUp = false;
bool                                    g_suppressDiLmb     = false;
bool                                    g_suppressDiRmb     = false;
bool                                    g_suppressDiMmb     = false;
int32_t                                 g_mouseX            = -1;
int32_t                                 g_mouseY            = -1;

struct BorderColorPreset {
    uint16_t       hue;
    D3DCOLOR       swatchColor;
    const wchar_t* name;
};

constexpr std::array<BorderColorPreset, 12> kBorderPresets = {{
    {   0u, 0xFFF6A200u, L"Dourado"   },
    {  23u, 0xFFC8D000u, L"Oliva"     },
    {  46u, 0xFF94FF04u, L"Lima"      },
    {  90u, 0xFF31FF50u, L"Esmeralda" },
    { 127u, 0xFF00D3A2u, L"Turquesa"  },
    { 157u, 0xFF009CD9u, L"Celeste"   },
    { 192u, 0xFF334FFFu, L"Safira"    },
    { 238u, 0xFF9B00FBu, L"Violeta"   },
    { 269u, 0xFFD200B3u, L"Magenta"   },
    { 296u, 0xFFFF0B6Eu, L"Rosa"      },
    { 323u, 0xFFFF4740u, L"Rubi"      },
    { 341u, 0xFFFF6C22u, L"Laranja"   },
}};

struct ColorPopoverLayout {
    bool                        visible = false;
    gf::RectI32                 panelRect{};
    gf::RectI32                 closeRect{};
    std::array<gf::RectI32, 12> swatchRects{};
    gf::RectI32                 sliderFrameRect{};
    gf::RectI32                 sliderHitRect{};
    gf::RectI32                 hueBarRect{};
};

int                g_colorPopoverPanelIdx = -1;
bool               g_colorHueDragging     = false;
bool               g_colorClosePressed    = false;
ColorPopoverLayout g_colorPopoverLayout{};

void CloseColorPopover() {
    g_colorPopoverPanelIdx = -1;
    g_colorHueDragging     = false;
    g_colorClosePressed    = false;
    g_colorPopoverLayout   = {};
}

using UpdateMouseButtonsFn = void (__cdecl*)();
hook::InlineHook     g_hkUpdateMouseButtons{};
UpdateMouseButtonsFn g_origUpdateMouseButtons = nullptr;

void RawClientToViewport(HWND hWnd, int32_t rawX, int32_t rawY, int32_t& outX, int32_t& outY) {
    RECT rc{};
    int vpW = 0, vpH = 0;
    dx9::GetViewportSize(vpW, vpH);
    if (hWnd && GetClientRect(hWnd, &rc) && rc.right > 0 && rc.bottom > 0 && vpW > 0 && vpH > 0) {
        outX = static_cast<int32_t>((static_cast<int64_t>(rawX) * vpW) / rc.right);
        outY = static_cast<int32_t>((static_cast<int64_t>(rawY) * vpH) / rc.bottom);
    } else {
        outX = rawX;
        outY = rawY;
    }
}

void ClientToViewportCoords(HWND hWnd, LPARAM lParam, int32_t& outX, int32_t& outY) {
    const int32_t rawX = static_cast<int16_t>(LOWORD(lParam));
    const int32_t rawY = static_cast<int16_t>(HIWORD(lParam));
    RawClientToViewport(hWnd, rawX, rawY, outX, outY);
}

bool IsPointOccluded(const PanelRuntimeState& st, int32_t x, int32_t y) {
    for (const auto& occ : st.occluders) {
        if (occ.contains(x, y)) return true;
    }
    return false;
}

bool FindSlotInPanel(const PanelRuntimeState& st, int32_t x, int32_t y, VisibleSlotRect& outSlot) {
    if (IsPointOccluded(st, x, y)) return false;
    for (const auto& s : st.slots) {
        if (s.rect.contains(x, y)) {
            outSlot = s;
            return true;
        }
    }
    return false;
}

bool FindRowTabInPanel(const PanelRuntimeState& st, int32_t x, int32_t y, size_t& outRowIdx) {
    if (!st.visible || st.winRect.contains(x, y) || IsPointOccluded(st, x, y)) {
        return false;
    }
    for (size_t r = 0; r < st.rows.size(); ++r) {
        if (st.rows[r].hitRect.contains(x, y)) {
            outRowIdx = r;
            return true;
        }
    }
    return false;
}

void ComputeRowTabRects(const PanelConfig& cfg, const gf::RectI32& winRect, VisibleSlotRow& row, float slideT) {
    constexpr int32_t kPeekPx = 7;
    constexpr int32_t kFullPx = 15; // Leaves 1px behind the window border so there is no gap.
    const float clamped = (std::max)(0.0f, (std::min)(1.0f, slideT));
    const int32_t exposed = kPeekPx + static_cast<int32_t>(std::lround(clamped * static_cast<float>(kFullPx - kPeekPx)));
    const int32_t rowH    = row.bottom - row.top;
    const int32_t tabTop  = row.top + (rowH - ui::kRowLockBtnHeight) / 2;
    const int32_t tabBot  = tabTop + ui::kRowLockBtnHeight;

    if (cfg.rowTabSide == AnchorSide::Right) {
        const int32_t tabRight = winRect.right + exposed;
        row.drawRect = { tabRight - ui::kRowLockBtnWidth, tabTop, tabRight, tabBot };
        row.hitRect  = { winRect.right, tabTop, tabRight, tabBot };
    } else {
        const int32_t tabLeft = winRect.left - exposed;
        row.drawRect = { tabLeft, tabTop, tabLeft + ui::kRowLockBtnWidth, tabBot };
        row.hitRect  = { tabLeft, tabTop, winRect.left, tabBot };
    }
}

wchar_t FoldLatinChar(wchar_t ch) {
    ch = static_cast<wchar_t>(std::towlower(ch));
    switch (ch) {
        case L'\x00E0': case L'\x00E1': case L'\x00E2': case L'\x00E3': case L'\x00E4': case L'\x00E5': return L'a';
        case L'\x00E7': return L'c';
        case L'\x00E8': case L'\x00E9': case L'\x00EA': case L'\x00EB': return L'e';
        case L'\x00EC': case L'\x00ED': case L'\x00EE': case L'\x00EF': return L'i';
        case L'\x00F1': return L'n';
        case L'\x00F2': case L'\x00F3': case L'\x00F4': case L'\x00F5': case L'\x00F6': return L'o';
        case L'\x00F9': case L'\x00FA': case L'\x00FB': case L'\x00FC': return L'u';
        case L'\x00FD': case L'\x00FF': return L'y';
        default: return ch;
    }
}

std::wstring NormalizeSearchText(const std::wstring& s) {
    std::wstring out;
    out.reserve(s.size());
    for (wchar_t ch : s) {
        out.push_back(FoldLatinChar(ch));
    }
    return out;
}

std::vector<std::wstring> SplitSearchTokens(const std::wstring& query) {
    std::vector<std::wstring> tokens;
    const std::wstring norm = NormalizeSearchText(query);
    size_t i = 0;
    while (i < norm.size()) {
        while (i < norm.size() && norm[i] == L' ') ++i;
        if (i >= norm.size()) break;
        size_t j = i;
        while (j < norm.size() && norm[j] != L' ') ++j;
        tokens.push_back(norm.substr(i, j - i));
        i = j;
    }
    return tokens;
}

const std::wstring& GetNormalizedItemName(uint32_t itemId) {
    static const std::wstring kEmpty;
    if (itemId == 0) return kEmpty;

    auto it = g_itemNameCache.find(itemId);
    if (it != g_itemNameCache.end()) {
        return it->second;
    }

    std::wstring normName;
    const uint8_t* itemData = gf::GetItemData(itemId);
    const char* rawPtr = nullptr;
    uint32_t rawLen = 0;
    gf::GetItemDataNameRaw(itemData, rawPtr, rawLen);
    if (rawPtr && rawLen > 0) {
        int needed = MultiByteToWideChar(1252, 0, rawPtr, static_cast<int>(rawLen), nullptr, 0);
        if (needed <= 0) {
            needed = MultiByteToWideChar(CP_ACP, 0, rawPtr, static_cast<int>(rawLen), nullptr, 0);
        }
        if (needed > 0) {
            std::wstring wide(static_cast<size_t>(needed), L'\0');
            int written = MultiByteToWideChar(1252, 0, rawPtr, static_cast<int>(rawLen), &wide[0], needed);
            if (written <= 0) {
                MultiByteToWideChar(CP_ACP, 0, rawPtr, static_cast<int>(rawLen), &wide[0], needed);
            }
            normName = NormalizeSearchText(wide);
        }
    }

    if (g_itemNameCache.size() > 8192) {
        g_itemNameCache.clear();
    }
    auto ins = g_itemNameCache.emplace(itemId, std::move(normName));
    return ins.first->second;
}

bool MatchesSearchTokens(uint32_t itemId, const std::vector<std::wstring>& tokens) {
    if (tokens.empty()) return true;
    if (itemId == 0) return false;
    const std::wstring& norm = GetNormalizedItemName(itemId);
    if (norm.empty()) return false;
    for (const auto& tok : tokens) {
        if (norm.find(tok) == std::wstring::npos) {
            return false;
        }
    }
    return true;
}

void SubtractRectFromList(std::vector<gf::RectI32>& rects, const gf::RectI32& cut) {
    std::vector<gf::RectI32> next;
    next.reserve(rects.size() + 4);
    for (const auto& r : rects) {
        const int32_t il = (std::max)(r.left, cut.left);
        const int32_t it = (std::max)(r.top, cut.top);
        const int32_t ir = (std::min)(r.right, cut.right);
        const int32_t ib = (std::min)(r.bottom, cut.bottom);
        if (il >= ir || it >= ib) {
            next.push_back(r);
            continue;
        }
        if (r.top < it)    next.push_back({r.left, r.top, r.right, it});
        if (ib < r.bottom) next.push_back({r.left, ib, r.right, r.bottom});
        if (r.left < il)   next.push_back({r.left, it, il, ib});
        if (ir < r.right)  next.push_back({ir, it, r.right, ib});
    }
    rects.swap(next);
}

void CollectWindowOcclusionRects(uint8_t* wnd,
                                 const gf::RectI32* rootBounds,
                                 int vpW,
                                 int vpH,
                                 int depth,
                                 int& nodeBudget,
                                 std::vector<gf::RectI32>& outOccluders) {
    if (depth > 4 || nodeBudget <= 0 || !gf::IsValidPtr(wnd) || !gf::IsBaseWndVisible(wnd)) return;
    --nodeBudget;

    gf::RectI32 r{};
    const bool hasRect = gf::GetBaseWndRect(wnd, r);
    const bool isFullScreen = hasRect && (r.width() >= vpW - 16 && r.height() >= vpH - 16);
    if (hasRect && !isFullScreen) {
        if (!rootBounds ||
            r.left < rootBounds->left || r.top < rootBounds->top ||
            r.right > rootBounds->right || r.bottom > rootBounds->bottom) {
            outOccluders.push_back(r);
        }
    }

    const gf::RectI32* nextBounds = rootBounds;
    if (!nextBounds && hasRect && !isFullScreen) {
        nextBounds = &r;
    }

    uint8_t* const* chBegin = nullptr;
    uint8_t* const* chEnd   = nullptr;
    if (!gf::GetBaseWndChildren(wnd, chBegin, chEnd)) return;
    for (uint8_t* const* it = chBegin; it < chEnd && nodeBudget > 0; ++it) {
        CollectWindowOcclusionRects(*it, nextBounds, vpW, vpH, depth + 1, nodeBudget, outOccluders);
    }
}

void AddOccludingWindowRoot(uint8_t* winRoot,
                            uint8_t* selfRoot,
                            uint8_t* desktopRoot,
                            int vpW,
                            int vpH,
                            std::vector<gf::RectI32>& outOccluders) {
    if (!gf::IsValidPtr(winRoot) || winRoot == selfRoot || winRoot == desktopRoot) return;
    if (!gf::IsBaseWndVisible(winRoot)) return;
    int budget = 96;
    CollectWindowOcclusionRects(winRoot, nullptr, vpW, vpH, 0, budget, outOccluders);
}

void CollectOccludingRectsAbove(uint8_t* selfRoot, std::vector<gf::RectI32>& outOccluders) {
    outOccluders.clear();
    int vpW = 1024, vpH = 768;
    dx9::GetViewportSize(vpW, vpH);

    uint8_t* desktopRoot = *reinterpret_cast<uint8_t* const*>(gf::addr::g_pRootWnd);
    auto* const* vecBegin = *reinterpret_cast<uint8_t* const* const*>(gf::addr::g_uiWindowVecBegin);
    auto* const* vecEnd   = *reinterpret_cast<uint8_t* const* const*>(gf::addr::g_uiWindowVecEnd);

    if (gf::IsValidPtr(vecBegin) && gf::IsValidPtr(vecEnd) && vecEnd >= vecBegin) {
        const ptrdiff_t count = vecEnd - vecBegin;
        if (count > 0 && count <= 512) {
            std::ptrdiff_t selfIdx = -1;
            for (std::ptrdiff_t k = 0; k < count; ++k) {
                uint8_t* win = vecBegin[k];
                if (gf::IsValidPtr(win) && gf::GetBaseWndRoot(win) == selfRoot) {
                    selfIdx = k;
                    break;
                }
            }
            if (selfIdx >= 0) {
                for (std::ptrdiff_t k = selfIdx + 1; k < count; ++k) {
                    uint8_t* win = vecBegin[k];
                    if (!gf::IsValidPtr(win) || gf::IsTransparentHudOverlay(win)) continue;
                    AddOccludingWindowRoot(gf::GetBaseWndRoot(win), selfRoot, desktopRoot, vpW, vpH, outOccluders);
                }
            }
        }
    }

    auto* const* ovBegin = *reinterpret_cast<uint8_t* const* const*>(gf::addr::g_uiOverlayVecBegin);
    auto* const* ovEnd   = *reinterpret_cast<uint8_t* const* const*>(gf::addr::g_uiOverlayVecEnd);
    if (gf::IsValidPtr(ovBegin) && gf::IsValidPtr(ovEnd) && ovEnd >= ovBegin) {
        const std::ptrdiff_t count = ovEnd - ovBegin;
        if (count > 0 && count <= 256) {
            for (std::ptrdiff_t k = 0; k < count; ++k) {
                uint8_t* win = ovBegin[k];
                if (!gf::IsValidPtr(win) || gf::IsTransparentHudOverlay(win)) continue;
                AddOccludingWindowRoot(gf::GetBaseWndRoot(win), selfRoot, desktopRoot, vpW, vpH, outOccluders);
            }
        }
    }

    auto tryAddWnd = [&](uint8_t* baseWnd) {
        AddOccludingWindowRoot(baseWnd, selfRoot, desktopRoot, vpW, vpH, outOccluders);
    };

    uint8_t* topWnd = *reinterpret_cast<uint8_t* const*>(gf::addr::g_pTopWnd);
    if (gf::IsValidPtr(topWnd)) {
        tryAddWnd(topWnd);
    }

    uint8_t* richTip = *reinterpret_cast<uint8_t* const*>(gf::addr::g_pItemTooltipWnd);
    if (gf::IsValidPtr(richTip)) {
        tryAddWnd(gf::GetBaseWndRoot(richTip));
        tryAddWnd(*reinterpret_cast<uint8_t* const*>(richTip + 0xA8));
    }
    uint8_t* simpleTip = *reinterpret_cast<uint8_t* const*>(gf::addr::g_pSimpleTooltipWnd);
    if (gf::IsValidPtr(simpleTip)) {
        tryAddWnd(gf::GetBaseWndRoot(simpleTip));
    }

    uint8_t* dragMgr = *reinterpret_cast<uint8_t* const*>(gf::addr::g_pDragMgr);
    if (gf::IsValidPtr(dragMgr) && *reinterpret_cast<const uint8_t*>(dragMgr + 0x04) != 0) {
        tryAddWnd(*reinterpret_cast<uint8_t* const*>(dragMgr + 0x0C));
    }

    ItemTimerFeature::CollectOverlayOccluderRect(&outOccluders);
    CoopArenaHudFeature::CollectOverlayOccluderRect(&outOccluders);
}

void DrawTooltip(IDirect3DDevice9* dev, const gf::RectI32& anchor, const wchar_t* panelTitle) {
    wchar_t header[96]{};
    std::swprintf(header, 96, L"Cor da Borda (%ls)", panelTitle);

    const wchar_t* line2 = L"Clique para escolher a cor dos slots travados.";
    const wchar_t* line3 = L"Travar linha: abas laterais | Slot: Alt + Clique do Meio.";
    const wchar_t* line4 = L"Slots travados ficam protegidos ao clicar em Organizar.";

    int w1 = 0, h1 = 0, w2 = 0, h2 = 0, w3 = 0, h3 = 0, w4 = 0, h4 = 0;
    ui::Renderer::MeasureTextLabel(header, true,  w1, h1);
    ui::Renderer::MeasureTextLabel(line2,  false, w2, h2);
    ui::Renderer::MeasureTextLabel(line3,  false, w3, h3);
    ui::Renderer::MeasureTextLabel(line4,  false, w4, h4);

    const int padX = 8;
    const int padY = 6;
    const int tipW = std::max({w1, w2, w3, w4}) + padX * 2;
    const int tipH = h1 + h2 + h3 + h4 + padY * 2 + 6;

    int vpW = 1024, vpH = 768;
    dx9::GetViewportSize(vpW, vpH);

    int x = anchor.left + (anchor.width() - tipW) / 2;
    int y = anchor.top - tipH - 6;
    if (x < 4) x = 4;
    if (x + tipW > vpW - 4) x = vpW - tipW - 4;
    if (y < 4) y = anchor.bottom + 6;

    const float fx = static_cast<float>(x);
    const float fy = static_cast<float>(y);
    const float fw = static_cast<float>(tipW);
    const float fh = static_cast<float>(tipH);

    ui::Renderer::DrawFilledRect(dev, fx, fy, fw, fh, 0xEE181410);
    ui::Renderer::DrawRectOutline(dev, fx, fy, fw, fh, 0xFFC8A055, 1.0f);

    float cy = fy + static_cast<float>(padY);
    ui::Renderer::DrawTextLabel(dev, header, fx + padX, cy, 0xFFFFD875, true);
    cy += static_cast<float>(h1 + 2);
    ui::Renderer::DrawTextLabel(dev, line2,  fx + padX, cy, 0xFFFFE57F, false);
    cy += static_cast<float>(h2 + 2);
    ui::Renderer::DrawTextLabel(dev, line3,  fx + padX, cy, 0xFFB0D8FF, false);
    cy += static_cast<float>(h3 + 2);
    ui::Renderer::DrawTextLabel(dev, line4,  fx + padX, cy, 0xFFE6DEC8, false);
}

void DrawSpriteLockButton(IDirect3DDevice9* dev, const gf::RectI32& r, bool active, bool hovered, bool pressed) {
    ui::Renderer::DrawLockButtonSprite(
        dev, static_cast<float>(r.left), static_cast<float>(r.top), active, hovered, pressed);
}

int AngularHueDiff(uint16_t a, uint16_t b) {
    int d = std::abs(static_cast<int>(a) - static_cast<int>(b));
    if (d > 180) d = 360 - d;
    return d;
}

uint16_t ComputeHueFromBarX(const gf::RectI32& bar, int32_t mouseX) {
    const int32_t w = (std::max)(2, bar.width());
    int32_t rel = mouseX - bar.left;
    if (rel < 0) rel = 0;
    if (rel > w - 1) rel = w - 1;
    const float t = static_cast<float>(rel) / static_cast<float>(w - 1);
    const long deg = std::lround(t * 359.0f);
    return static_cast<uint16_t>((deg < 0 ? 0 : (deg > 359 ? 359 : deg)) % 360);
}

void ComputeColorPopoverLayout(const gf::RectI32& anchor, int vpW, int vpH, ColorPopoverLayout& out) {
    constexpr int32_t kPopW = ui::kPopoverBgWidth;
    constexpr int32_t kPopH = ui::kPopoverBgHeight;

    const int32_t anchorCenterX = anchor.left + anchor.width() / 2;
    int32_t x = anchorCenterX - ui::kPopoverBgTailTipX;
    if (x < 4) x = 4;
    if (x + kPopW > vpW - 4) x = vpW - kPopW - 4;

    int32_t y = anchor.top - kPopH + 2;
    if (y < 4) y = anchor.bottom + 4;
    if (y + kPopH > vpH - 4) y = vpH - kPopH - 4;

    out.visible   = true;
    out.panelRect = {x, y, x + kPopW, y + kPopH};
    out.closeRect = {
        x + 165,
        y + 6,
        x + 165 + ui::kPopoverCloseSize,
        y + 6 + ui::kPopoverCloseSize,
    };

    // 12 swatches (6 cols x 2 rows) of 22x22 centered horizontally in cream interior
    for (size_t i = 0; i < kBorderPresets.size(); ++i) {
        const int32_t col = static_cast<int32_t>(i % 6);
        const int32_t row = static_cast<int32_t>(i / 6);
        const int32_t sx  = x + 15 + col * 29;
        const int32_t sy  = y + 33 + row * 28;
        out.swatchRects[i] = {sx, sy, sx + ui::kPopoverSwatchSize, sy + ui::kPopoverSwatchSize};
    }

    const int32_t sliderX = x + 8;
    const int32_t sliderY = y + 101;
    out.sliderFrameRect = {
        sliderX,
        sliderY,
        sliderX + ui::kPopoverSliderFrameWidth,
        sliderY + ui::kPopoverSliderFrameHeight,
    };
    out.sliderHitRect = {
        sliderX - 2,
        sliderY - 6,
        sliderX + ui::kPopoverSliderFrameWidth + 2,
        sliderY + ui::kPopoverSliderFrameHeight + 6,
    };
    out.hueBarRect = {
        sliderX + 4,
        sliderY - 5,
        sliderX + 4 + ui::kPopoverSliderMaskWidth,
        sliderY - 5 + ui::kPopoverSliderThumbHeight,
    };
}

void DrawColorPopover(IDirect3DDevice9* dev,
                      const ColorPopoverLayout& lo,
                      uint16_t curHue,
                      int32_t mx,
                      int32_t my,
                      bool closePressed) {
    if (!lo.visible) return;

    const float fx = static_cast<float>(lo.panelRect.left);
    const float fy = static_cast<float>(lo.panelRect.top);
    ui::Renderer::DrawColorPopoverBg(dev, fx, fy);

    const bool closeHovered = lo.closeRect.contains(mx, my);
    ui::Renderer::DrawColorPopoverClose(
        dev,
        static_cast<float>(lo.closeRect.left),
        static_cast<float>(lo.closeRect.top),
        closeHovered,
        closePressed);

    int bestIdx  = -1;
    int bestDiff = 999;
    for (size_t i = 0; i < kBorderPresets.size(); ++i) {
        const int d = AngularHueDiff(kBorderPresets[i].hue, curHue);
        if (d < bestDiff) {
            bestDiff = d;
            bestIdx  = static_cast<int>(i);
        }
    }
    const int selectedIdx = (bestDiff <= 8) ? bestIdx : -1;

    for (size_t i = 0; i < kBorderPresets.size(); ++i) {
        const auto& r = lo.swatchRects[i];
        ui::Renderer::DrawColorPopoverSwatch(
            dev,
            static_cast<float>(r.left),
            static_cast<float>(r.top),
            kBorderPresets[i].swatchColor,
            static_cast<int>(i) == selectedIdx);
    }

    ui::Renderer::DrawColorPopoverSlider(
        dev,
        static_cast<float>(lo.sliderFrameRect.left),
        static_cast<float>(lo.sliderFrameRect.top),
        curHue);
}

void DrawRowTooltip(IDirect3DDevice9* dev,
                    const gf::RectI32& anchor,
                    AnchorSide side,
                    size_t rowNumber,
                    bool allLocked) {
    wchar_t header[64]{};
    std::swprintf(header, 64, L"Linha %u (%ls)",
                  static_cast<unsigned>(rowNumber),
                  allLocked ? L"Travada" : L"Destravada");
    const wchar_t* line2 = allLocked
        ? L"Clique para destravar todos os slots desta linha."
        : L"Clique para travar todos os slots desta linha.";

    int w1 = 0, h1 = 0, w2 = 0, h2 = 0;
    ui::Renderer::MeasureTextLabel(header, true, w1, h1);
    ui::Renderer::MeasureTextLabel(line2, false, w2, h2);

    const int padX = 8;
    const int padY = 6;
    const int tipW = (std::max)(w1, w2) + padX * 2;
    const int tipH = h1 + h2 + padY * 2 + 2;

    int vpW = 1024, vpH = 768;
    dx9::GetViewportSize(vpW, vpH);

    int x = (side == AnchorSide::Right) ? (anchor.right + 6) : (anchor.left - tipW - 6);
    if (x + tipW > vpW - 4) x = anchor.left - tipW - 6;
    if (x < 4) x = anchor.right + 6;
    if (x + tipW > vpW - 4) x = vpW - tipW - 4;

    int y = anchor.top + (anchor.height() - tipH) / 2;
    if (y < 4) y = 4;
    if (y + tipH > vpH - 4) y = vpH - tipH - 4;

    const float fx = static_cast<float>(x);
    const float fy = static_cast<float>(y);
    const float fw = static_cast<float>(tipW);
    const float fh = static_cast<float>(tipH);

    ui::Renderer::DrawFilledRect(dev, fx, fy, fw, fh, 0xEE181410);
    ui::Renderer::DrawRectOutline(dev, fx, fy, fw, fh, 0xFFC8A055, 1.0f);
    ui::Renderer::DrawTextLabel(dev, header, fx + padX, fy + padY, 0xFFFFD875, true);
    ui::Renderer::DrawTextLabel(dev, line2, fx + padX, fy + padY + static_cast<float>(h1 + 2), 0xFFF2EAD8, false);
}

void DrawSearchBar(IDirect3DDevice9* dev,
                   const RECT& parentScissor,
                   const PanelRuntimeState& st,
                   const SearchBoxState& sb,
                   bool focused,
                   bool hovered,
                   bool clearHovered) {
    if (!st.hasSearch) return;

    const float x = static_cast<float>(st.searchRect.left);
    const float y = static_cast<float>(st.searchRect.top);
    const float w = static_cast<float>(st.searchRect.width());
    const float h = static_cast<float>(st.searchRect.height());

    const D3DCOLOR fillCol   = focused ? 0xF2231C14u : (hovered ? 0xEC1C1610u : 0xE415110Cu);
    const D3DCOLOR borderCol = focused ? 0xFFE0B450u : (hovered ? 0xFF9C8768u : 0xFF6B5D4Au);

    ui::Renderer::DrawFilledRect(dev, x + 1.0f, y + 1.0f, w - 2.0f, h - 2.0f, fillCol);
    ui::Renderer::DrawRectOutline(dev, x, y, w, h, borderCol, 1.0f);

    // Subtle sunken bevel inside the dark input box
    ui::Renderer::DrawFilledRect(dev, x + 1.0f, y + 1.0f, w - 2.0f, 1.0f, 0x77000000u);
    ui::Renderer::DrawFilledRect(dev, x + 1.0f, y + 1.0f, 1.0f, h - 2.0f, 0x77000000u);
    ui::Renderer::DrawFilledRect(dev, x + 1.0f, y + h - 2.0f, w - 2.0f, 1.0f, 0x28FFF0D0u);

    const D3DCOLOR iconCol = focused ? 0xFFFFD875u : 0xFFB8A98Eu;
    ui::Renderer::DrawSearchIcon(dev, x + 4.0f, y + 4.0f, iconCol);

    const int32_t textLeft  = st.searchRect.left + 15;
    const int32_t textRight = sb.query.empty() ? (st.searchRect.right - 4) : (st.searchClearRect.left - 2);
    const int32_t availW    = textRight - textLeft;

    if (availW > 6) {
        RECT textScissor{};
        textScissor.left   = (std::max)(static_cast<int>(parentScissor.left), static_cast<int>(textLeft));
        textScissor.top    = (std::max)(static_cast<int>(parentScissor.top), static_cast<int>(st.searchRect.top + 1));
        textScissor.right  = (std::min)(static_cast<int>(parentScissor.right), static_cast<int>(textRight));
        textScissor.bottom = (std::min)(static_cast<int>(parentScissor.bottom), static_cast<int>(st.searchRect.bottom - 1));

        if (textScissor.right > textScissor.left && textScissor.bottom > textScissor.top) {
            dev->SetScissorRect(&textScissor);

            const float textY = static_cast<float>(st.searchRect.top + 1);
            if (sb.query.empty()) {
                ui::Renderer::DrawTextLabel(
                    dev, L"Buscar...", static_cast<float>(textLeft), textY,
                    focused ? 0xAA9E917Bu : 0x998F826Eu, false, false);
                if (focused && ((GetTickCount() / 530u) % 2u) == 0u) {
                    ui::Renderer::DrawFilledRect(dev, static_cast<float>(textLeft), y + 3.0f, 1.0f, h - 6.0f, 0xFFFFE599u);
                }
            } else {
                const size_t safeCaret = (std::min)(sb.caretPos, sb.query.size());
                int caretPx = 0, dummyH = 0;
                if (safeCaret > 0) {
                    const std::wstring prefix = sb.query.substr(0, safeCaret);
                    ui::Renderer::MeasureTextLabel(prefix.c_str(), false, caretPx, dummyH);
                    if (caretPx >= 2) caretPx -= 2; // compensate 2px label padding
                }

                int32_t scrollX = 0;
                if (caretPx > availW - 4) {
                    scrollX = caretPx - (availW - 4);
                }

                const float drawX = static_cast<float>(textLeft - scrollX);
                ui::Renderer::DrawTextLabel(dev, sb.query.c_str(), drawX, textY, 0xFFFFF8E8u, false, true);

                if (focused && ((GetTickCount() / 530u) % 2u) == 0u) {
                    const float caretX = static_cast<float>(textLeft + caretPx - scrollX);
                    ui::Renderer::DrawFilledRect(dev, caretX, y + 3.0f, 1.0f, h - 6.0f, 0xFFFFE599u);
                }
            }

            dev->SetScissorRect(&parentScissor);
        }
    }

    if (!sb.query.empty()) {
        const D3DCOLOR clearCol = clearHovered ? 0xFFFFD875u : 0xFFB8A98Eu;
        ui::Renderer::DrawClearIcon(
            dev,
            static_cast<float>(st.searchClearRect.left + 3),
            static_cast<float>(st.searchRect.top + 4),
            clearCol);
    }
}

void CollectPanelRuntime(uint8_t* mgr, const PanelConfig& cfg, PanelRuntimeState& out) {
    out.slots.clear();
    out.rows.clear();
    out.occluders.clear();
    out.visibleClips.clear();
    out.hasButton = false;
    out.hasSearch = false;
    out.visible   = false;
    out.winRect         = {};
    out.panelRect       = {};
    out.searchRect      = {};
    out.searchClearRect = {};

    uint8_t* uiObj = gf::GetUISingleton(cfg.globalPtrAddr);
    uint8_t* root  = gf::GetBaseWndRoot(uiObj);
    if (!uiObj || !root || !gf::IsBaseWndVisible(root)) {
        out.editMode = false;
        return;
    }

    out.visible = true;
    gf::GetBaseWndRect(root, out.winRect);
    out.panelRect = out.winRect;

    if (cfg.hasSearchBar) {
        uint8_t* helpWnd = gf::GetChildWnd(root, cfg.searchHelpWid);
        if (gf::IsValidPtr(helpWnd) && gf::IsBaseWndVisible(helpWnd)) {
            gf::RectI32 helpRect{};
            if (gf::GetBaseWndRect(helpWnd, helpRect)) {
                const int32_t rightX   = helpRect.left - 5;
                const int32_t minLeftX = out.panelRect.left + cfg.searchMinTitleGap;
                int32_t barW = (std::min)(static_cast<int32_t>(cfg.searchMaxWidth), rightX - minLeftX);
                if (barW < 72 && (rightX - (out.panelRect.left + 72)) >= 72) {
                    barW = 72;
                }
                if (barW >= 56 && helpRect.height() >= 12) {
                    out.searchRect.left   = rightX - barW;
                    out.searchRect.right  = rightX;
                    out.searchRect.top    = helpRect.top;
                    out.searchRect.bottom = helpRect.bottom;
                    out.hasSearch         = true;
                    out.searchClearRect   = { rightX - 14, helpRect.top + 1, rightX - 1, helpRect.bottom - 1 };
                }
            }
        }
    }

    if (cfg.hasToggleButton) {
        uint8_t* anchorWnd = gf::GetChildWnd(root, cfg.anchorWid);
        if (gf::IsValidPtr(anchorWnd) && gf::IsBaseWndVisible(anchorWnd)) {
            gf::RectI32 anchorRect{};
            if (gf::GetBaseWndRect(anchorWnd, anchorRect)) {
                constexpr int32_t btnW = ui::kLockBtnWidth;
                constexpr int32_t btnH = ui::kLockBtnHeight;
                if (cfg.anchorSide == AnchorSide::Left) {
                    out.btnRect.left   = anchorRect.left - btnW - cfg.anchorGap;
                    out.btnRect.right  = anchorRect.left - cfg.anchorGap;
                } else {
                    out.btnRect.left   = anchorRect.right + cfg.anchorGap;
                    out.btnRect.right  = anchorRect.right + cfg.anchorGap + btnW;
                }
                out.btnRect.top    = anchorRect.top + (anchorRect.height() - btnH) / 2;
                out.btnRect.bottom = out.btnRect.top + btnH;
                out.hasButton = true;
                if (out.hasButton) {
                    out.panelRect.left   = (std::min)(out.panelRect.left, out.btnRect.left);
                    out.panelRect.top    = (std::min)(out.panelRect.top, out.btnRect.top);
                    out.panelRect.right  = (std::max)(out.panelRect.right, out.btnRect.right);
                    out.panelRect.bottom = (std::max)(out.panelRect.bottom, out.btnRect.bottom);
                }
            }
        }
    }

    const uint32_t maxWid = gf::GetMaxSlotWindowIdAt(uiObj, cfg.maxWidOffset);
    if (maxWid >= 2001u && maxWid <= 2500u) {
        out.slots.reserve(maxWid - 2001u + 1u);
        for (uint32_t wid = 2001u; wid <= maxWid; ++wid) {
            uint8_t* slotWnd = gf::GetChildWnd(root, static_cast<int>(wid));
            if (!gf::IsValidPtr(slotWnd) || !gf::IsBaseWndVisible(slotWnd)) continue;

            gf::RectI32 r{};
            if (!gf::GetBaseWndRect(slotWnd, r)) continue;

            uint16_t bagId = 0, slotIdx = 0;
            if (!gf::SlotToBagAndIndex(mgr, cfg.containerType, static_cast<int>(wid - 2001u), bagId, slotIdx)) {
                continue;
            }
            if (cfg.containerType == 4 && !gf::IsStorageBagActive(mgr, bagId)) {
                continue;
            }

            const uint8_t* itemPtr    = gf::GetSlotItemPtr(mgr, cfg.containerType, bagId, slotIdx);
            const uint32_t itemId     = gf::GetItemId(itemPtr);
            const uint16_t stackCount = (itemId != 0) ? gf::GetSlotDisplayCount(slotWnd) : 0;
            uint8_t*       countWnd   = gf::GetSlotCountTextWnd(slotWnd);
            if (countWnd && stackCount > 0) {
                const bool locked = SlotLockManager::IsLocked(cfg.containerType, bagId, slotIdx);
                gf::SetBaseWndVisible(countWnd, !locked);
            }

            out.slots.push_back({bagId, slotIdx, itemId, stackCount, r});
            out.panelRect.left   = (std::min)(out.panelRect.left, r.left);
            out.panelRect.top    = (std::min)(out.panelRect.top, r.top);
            out.panelRect.right  = (std::max)(out.panelRect.right, r.right);
            out.panelRect.bottom = (std::max)(out.panelRect.bottom, r.bottom);
        }
    }

    // Group visible slots by visual row (top coordinate within 4px tolerance).
    for (size_t sIdx = 0; sIdx < out.slots.size(); ++sIdx) {
        const auto& s = out.slots[sIdx];
        VisibleSlotRow* matchedRow = nullptr;
        for (auto& row : out.rows) {
            if (std::abs(row.top - s.rect.top) <= 4) {
                matchedRow = &row;
                break;
            }
        }
        if (!matchedRow) {
            out.rows.emplace_back();
            matchedRow = &out.rows.back();
            matchedRow->top    = s.rect.top;
            matchedRow->bottom = s.rect.bottom;
        } else {
            matchedRow->top    = (std::min)(matchedRow->top, s.rect.top);
            matchedRow->bottom = (std::max)(matchedRow->bottom, s.rect.bottom);
        }
        matchedRow->slotIndices.push_back(sIdx);
    }

    std::sort(out.rows.begin(), out.rows.end(), [](const VisibleSlotRow& a, const VisibleSlotRow& b) {
        return a.top < b.top;
    });

    for (auto& row : out.rows) {
        std::sort(row.slotIndices.begin(), row.slotIndices.end(), [&](size_t a, size_t b) {
            return out.slots[a].rect.left < out.slots[b].rect.left;
        });
        bool all = !row.slotIndices.empty();
        for (size_t sIdx : row.slotIndices) {
            const auto& s = out.slots[sIdx];
            if (!SlotLockManager::IsLocked(cfg.containerType, s.bagId, s.slotIdx)) {
                all = false;
                break;
            }
        }
        row.allLocked = all;
    }

    CollectOccludingRectsAbove(root, out.occluders);
    if (out.panelRect.width() > 0 && out.panelRect.height() > 0) {
        out.visibleClips.push_back(out.panelRect);
        for (const auto& occ : out.occluders) {
            SubtractRectFromList(out.visibleClips, occ);
            if (out.visibleClips.empty()) break;
        }
    }
}

void __cdecl HookedUpdateMouseButtons() {
    if (g_origUpdateMouseButtons) {
        g_origUpdateMouseButtons();
    }

    uint8_t* diMouse = *reinterpret_cast<uint8_t* const*>(gf::addr::g_pDiMouseObj);
    uint8_t* gameBtnBits = reinterpret_cast<uint8_t*>(gf::addr::g_mouseButtonBits);
    if (!gf::IsValidPtr(diMouse)) return;

    const bool lmbDown = (diMouse[0x81] != 0);
    const bool mmbDown = (diMouse[0x91] != 0);
    const bool rmbDown = (diMouse[0xA1] != 0);

    bool overButton       = false;
    bool overRowTab       = false;
    bool overSearchBar    = false;
    bool overColorPopover = false;
    bool colorHueDragging = false;
    bool overEditSlot     = false;
    bool overAnySlot      = false;
    bool brushActive      = false;
    bool searchFocused    = false;
    const bool dragging = gf::IsUiDragging();
    int32_t curX = 0;
    int32_t curY = 0;
    {
        std::lock_guard<std::mutex> lock(g_uiMutex);
        const int32_t rawX = *reinterpret_cast<const int32_t*>(gf::addr::g_mouseCursorX);
        const int32_t rawY = *reinterpret_cast<const int32_t*>(gf::addr::g_mouseCursorY);
        int32_t vpX = g_mouseX;
        int32_t vpY = g_mouseY;
        RawClientToViewport(dx9::GetGameHwnd(), rawX, rawY, vpX, vpY);
        g_mouseX = vpX;
        g_mouseY = vpY;
        curX = vpX;
        curY = vpY;

        brushActive      = g_brushActive;
        searchFocused    = (g_focusedSearchIdx >= 0);
        colorHueDragging = g_colorHueDragging;
        overColorPopover = (g_colorPopoverPanelIdx >= 0) &&
                           g_colorPopoverLayout.visible &&
                           g_colorPopoverLayout.panelRect.contains(vpX, vpY);
        for (const auto& st : g_panelStates) {
            if (!st.visible) continue;
            if (st.hasButton && st.btnRect.contains(vpX, vpY) && !IsPointOccluded(st, vpX, vpY)) {
                overButton = true;
            }
            size_t dummyRow = 0;
            if (!dragging && !brushActive && !overColorPopover && FindRowTabInPanel(st, vpX, vpY, dummyRow)) {
                overRowTab = true;
            }
            if (st.hasSearch && !overColorPopover && st.searchRect.contains(vpX, vpY) && !IsPointOccluded(st, vpX, vpY)) {
                overSearchBar = true;
            }
            VisibleSlotRect dummy{};
            if (!overColorPopover && FindSlotInPanel(st, vpX, vpY, dummy)) {
                overAnySlot = true;
                if (st.editMode) {
                    overEditSlot = true;
                }
            }
        }
    }

    bool timerSuppressLmb = false;
    bool timerSuppressRmb = false;
    bool timerSuppressKey = false;
    bool timerHandledDrop = false;
    ItemTimerFeature::GetInputSuppression(curX, curY, dragging,
                                          timerSuppressLmb, timerSuppressRmb,
                                          timerSuppressKey, timerHandledDrop);

    bool coopSuppressLmb = false;
    bool coopSuppressRmb = false;
    CoopArenaHudFeature::GetInputSuppression(curX, curY, dragging, coopSuppressLmb, coopSuppressRmb);

    if (searchFocused || timerSuppressKey) {
        uint8_t* diKey = *reinterpret_cast<uint8_t* const*>(gf::addr::g_pDiKeyObj);
        if (gf::IsValidPtr(diKey)) {
            std::memset(diKey + 0x21, 0, 0x40);
        }
    }

    const bool altHeld  = (GetAsyncKeyState(VK_MENU) & 0x8000) != 0;

    const bool wantSuppressLmb = coopSuppressLmb || timerSuppressLmb || overButton || overRowTab || overSearchBar || overColorPopover ||
                                 colorHueDragging || brushActive || (overEditSlot && !dragging);
    const bool wantSuppressRmb = coopSuppressRmb || timerSuppressRmb || overButton || overRowTab || overSearchBar || overColorPopover ||
                                 colorHueDragging || brushActive || (overEditSlot && !dragging);
    const bool wantSuppressMmb = overColorPopover || colorHueDragging || brushActive ||
                                 (overEditSlot && !dragging) || (altHeld && overAnySlot && !dragging);

    if (!lmbDown) {
        g_suppressDiLmb = false;
    } else if (wantSuppressLmb) {
        g_suppressDiLmb = true;
    }
    if (!rmbDown) {
        g_suppressDiRmb = false;
    } else if (wantSuppressRmb) {
        g_suppressDiRmb = true;
    }
    if (!mmbDown) {
        g_suppressDiMmb = false;
    } else if (wantSuppressMmb) {
        g_suppressDiMmb = true;
    }

    if (wantSuppressLmb || g_suppressDiLmb || timerHandledDrop) {
        diMouse[0x81] = 0;
        diMouse[0x83] = 0;
        *gameBtnBits &= static_cast<uint8_t>(~(0x01u | 0x08u | 0x40u));
    }
    if (wantSuppressRmb || g_suppressDiRmb) {
        diMouse[0xA1] = 0;
        diMouse[0xA3] = 0;
        *gameBtnBits &= static_cast<uint8_t>(~(0x04u | 0x10u | 0x80u));
    }
    if (wantSuppressMmb || g_suppressDiMmb) {
        diMouse[0x91] = 0;
        diMouse[0x93] = 0;
        *gameBtnBits &= static_cast<uint8_t>(~(0x02u | 0x20u));
        gameBtnBits[1] &= static_cast<uint8_t>(~0x01u);
    }
}

} // namespace

bool InventoryLockFeature::InstallInputHook() {
    return hook::Install(
        g_hkUpdateMouseButtons,
        reinterpret_cast<void*>(gf::addr::fnUpdateMouseButtons),
        reinterpret_cast<void*>(HookedUpdateMouseButtons),
        reinterpret_cast<void**>(&g_origUpdateMouseButtons));
}

void InventoryLockFeature::RemoveInputHook() {
    hook::Remove(g_hkUpdateMouseButtons);
    g_origUpdateMouseButtons = nullptr;
}

void InventoryLockFeature::OnLostDevice() {
    ui::Renderer::OnLostDevice();
    ItemTimerFeature::OnLostDevice();
    CoopArenaHudFeature::OnLostDevice();
}

void InventoryLockFeature::OnRender(IDirect3DDevice9* dev) {
    uint8_t* player = gf::GetLocalPlayer();
    uint8_t* mgr    = gf::GetItemContainerMgr();

    if (!player || !mgr || gf::IsLoadingScreenActive()) {
        std::lock_guard<std::mutex> lock(g_uiMutex);
        for (size_t i = 0; i < kPanels.size(); ++i) {
            auto& st = g_panelStates[i];
            st.visible   = false;
            st.hasButton = false;
            st.hasSearch = false;
            st.editMode  = false;
            st.slots.clear();
            st.rows.clear();
            st.occluders.clear();
            st.visibleClips.clear();
            g_panelWasVisible[i] = false;
            g_rowSlideAnim[i].fill(0.0f);
            g_searchStates[i].query.clear();
            g_searchStates[i].caretPos = 0;
        }
        g_focusedSearchIdx   = -1;
        g_brushActive        = false;
        g_brushPanelIdx      = -1;
        g_pressedBtnIdx      = -1;
        g_pressedRowPanelIdx = -1;
        g_pressedRowIdx      = -1;
        CloseColorPopover();
        CoopArenaHudFeature::OnRender(dev, 0, 0);
        return;
    }

    SlotLockManager::EnsureLoadedForCurrentChar();
    const uint16_t activeBorderHue = SlotLockManager::GetBorderHue();
    ui::Renderer::SetBorderHue(activeBorderHue);

    std::array<PanelRuntimeState, 3> localStates;
    {
        std::lock_guard<std::mutex> lock(g_uiMutex);
        for (size_t i = 0; i < kPanels.size(); ++i) {
            localStates[i].editMode = g_panelStates[i].editMode;
        }
    }

    for (size_t i = 0; i < kPanels.size(); ++i) {
        CollectPanelRuntime(mgr, kPanels[i], localStates[i]);
    }

    static std::array<bool, 3> s_loggedPanels{};
    for (size_t i = 0; i < kPanels.size(); ++i) {
        if (localStates[i].visible && !s_loggedPanels[i]) {
            s_loggedPanels[i] = true;
            celog::Write("Panel[%u] ctype=%d first visible: hasBtn=%d btn=(%d,%d,%d,%d) slots=%u occ=%u clips=%u",
                         static_cast<unsigned>(i), kPanels[i].containerType,
                         localStates[i].hasButton ? 1 : 0,
                         localStates[i].btnRect.left, localStates[i].btnRect.top,
                         localStates[i].btnRect.right, localStates[i].btnRect.bottom,
                         static_cast<unsigned>(localStates[i].slots.size()),
                         static_cast<unsigned>(localStates[i].occluders.size()),
                         static_cast<unsigned>(localStates[i].visibleClips.size()));
        }
    }

    int vpW = 1024, vpH = 768;
    dx9::GetViewportSize(vpW, vpH);

    int32_t mx = -1, my = -1;
    bool brushActive = false;
    int pressedBtnIdx = -1;
    int pressedRowPanelIdx = -1;
    int pressedRowIdx = -1;
    int hoveredRowPanelIdx = -1;
    int hoveredRowIdx = -1;
    int focusedSearchIdx = -1;
    ColorPopoverLayout localPopover{};
    int popoverPanelIdx = -1;
    bool colorHueDragging = false;
    bool colorClosePressed = false;
    bool ptrOverPopover = false;
    std::array<SearchBoxState, 3> localSearchStates{};
    const bool uiDragging = gf::IsUiDragging();
    {
        std::lock_guard<std::mutex> lock(g_uiMutex);
        mx               = g_mouseX;
        my               = g_mouseY;
        brushActive      = g_brushActive;
        pressedBtnIdx    = g_pressedBtnIdx;
        pressedRowPanelIdx = g_pressedRowPanelIdx;
        pressedRowIdx    = g_pressedRowIdx;
        focusedSearchIdx = g_focusedSearchIdx;

        if (g_colorPopoverPanelIdx >= 0 && g_colorPopoverPanelIdx < static_cast<int>(kPanels.size())) {
            const auto& pst = localStates[static_cast<size_t>(g_colorPopoverPanelIdx)];
            if (pst.visible && pst.hasButton) {
                ComputeColorPopoverLayout(pst.btnRect, vpW, vpH, g_colorPopoverLayout);
                popoverPanelIdx = g_colorPopoverPanelIdx;
            } else {
                CloseColorPopover();
            }
        } else {
            g_colorPopoverLayout = {};
        }
        localPopover      = g_colorPopoverLayout;
        colorHueDragging  = g_colorHueDragging;
        colorClosePressed = g_colorClosePressed;
        ptrOverPopover    = localPopover.visible && localPopover.panelRect.contains(mx, my);

        const DWORD nowTick = GetTickCount();
        float dt = (g_lastAnimTick != 0 && (nowTick - g_lastAnimTick) < 1000u)
            ? static_cast<float>(nowTick - g_lastAnimTick) * 0.001f
            : 0.016f;
        if (dt > 0.05f) dt = 0.05f;
        g_lastAnimTick = nowTick;

        for (size_t i = 0; i < kPanels.size(); ++i) {
            auto& st = localStates[i];
            const bool justOpened = st.visible && !g_panelWasVisible[i];
            g_panelWasVisible[i] = st.visible;

            if (st.visible) {
                for (size_t r = 0; r < st.rows.size(); ++r) {
                    const float prevT = (r < kMaxTrackedRows)
                        ? (justOpened ? (st.rows[r].allLocked ? 1.0f : 0.0f) : g_rowSlideAnim[i][r])
                        : (st.rows[r].allLocked ? 1.0f : 0.0f);
                    ComputeRowTabRects(kPanels[i], st.winRect, st.rows[r], prevT);
                }
                for (size_t r = 0; r < st.rows.size(); ++r) {
                    const bool isHovered = !uiDragging && !brushActive && !ptrOverPopover && !colorHueDragging &&
                                           !st.winRect.contains(mx, my) &&
                                           !IsPointOccluded(st, mx, my) &&
                                           st.rows[r].hitRect.contains(mx, my);
                    const bool isPressed = (pressedRowPanelIdx == static_cast<int>(i)) &&
                                           (pressedRowIdx == static_cast<int>(r));
                    if (isHovered && hoveredRowPanelIdx < 0) {
                        hoveredRowPanelIdx = static_cast<int>(i);
                        hoveredRowIdx      = static_cast<int>(r);
                    }
                    const float target = (st.rows[r].allLocked || isHovered || isPressed) ? 1.0f : 0.0f;
                    float slideT = target;
                    if (r < kMaxTrackedRows) {
                        if (justOpened) {
                            g_rowSlideAnim[i][r] = target;
                        } else {
                            const float cur  = g_rowSlideAnim[i][r];
                            const float step = dt * 9.5f;
                            if (cur < target) {
                                g_rowSlideAnim[i][r] = (std::min)(target, cur + step);
                            } else if (cur > target) {
                                g_rowSlideAnim[i][r] = (std::max)(target, cur - step);
                            }
                        }
                        slideT = g_rowSlideAnim[i][r];
                    }
                    ComputeRowTabRects(kPanels[i], st.winRect, st.rows[r], slideT);
                }
                if (st.rows.size() < kMaxTrackedRows) {
                    for (size_t r = st.rows.size(); r < kMaxTrackedRows; ++r) {
                        g_rowSlideAnim[i][r] = 0.0f;
                    }
                }
            } else {
                g_rowSlideAnim[i].fill(0.0f);
                if (g_pressedRowPanelIdx == static_cast<int>(i)) {
                    g_pressedRowPanelIdx = -1;
                    g_pressedRowIdx      = -1;
                }
            }

            g_panelStates[i].visible         = st.visible;
            g_panelStates[i].hasButton       = st.hasButton;
            g_panelStates[i].hasSearch       = st.hasSearch;
            g_panelStates[i].winRect         = st.winRect;
            g_panelStates[i].panelRect       = st.panelRect;
            g_panelStates[i].btnRect         = st.btnRect;
            g_panelStates[i].searchRect      = st.searchRect;
            g_panelStates[i].searchClearRect = st.searchClearRect;
            g_panelStates[i].slots           = st.slots;
            g_panelStates[i].rows            = st.rows;
            g_panelStates[i].occluders       = st.occluders;
            g_panelStates[i].visibleClips    = st.visibleClips;
            if (!st.visible) {
                g_panelStates[i].editMode = false;
                g_searchStates[i].query.clear();
                g_searchStates[i].caretPos = 0;
                if (g_focusedSearchIdx == static_cast<int>(i)) {
                    g_focusedSearchIdx = -1;
                }
                if (g_brushPanelIdx == static_cast<int>(i)) {
                    g_brushActive   = false;
                    g_brushPanelIdx = -1;
                }
                if (g_pressedBtnIdx == static_cast<int>(i)) {
                    g_pressedBtnIdx = -1;
                }
            }
        }
        // Mochila (panel 0) toggle button also drives Mochila do Sprite (panel 1) when open.
        if (!g_panelStates[0].visible) {
            g_panelStates[0].editMode = false;
            g_panelStates[1].editMode = false;
        } else {
            g_panelStates[1].editMode = g_panelStates[1].visible && g_panelStates[0].editMode;
        }
        for (size_t i = 0; i < kPanels.size(); ++i) {
            localStates[i].editMode = g_panelStates[i].editMode;
            localSearchStates[i]    = g_searchStates[i];
        }
        pressedRowPanelIdx = g_pressedRowPanelIdx;
        pressedRowIdx      = g_pressedRowIdx;
        focusedSearchIdx   = g_focusedSearchIdx;
    }

    int hoveredBtnIdx = -1;
    for (size_t i = 0; i < kPanels.size(); ++i) {
        const auto& st = localStates[i];
        if (!st.visible || st.visibleClips.empty()) continue;

        const bool ptrInsidePanel = !IsPointOccluded(st, mx, my) && !ptrOverPopover && !colorHueDragging;
        const int ctype = kPanels[i].containerType;
        const bool btnHovered = st.hasButton && ptrInsidePanel && st.btnRect.contains(mx, my);
        if (btnHovered) {
            hoveredBtnIdx = static_cast<int>(i);
        }

        const bool searchFocused      = (focusedSearchIdx == static_cast<int>(i));
        const bool searchHovered      = st.hasSearch && ptrInsidePanel && st.searchRect.contains(mx, my);
        const bool searchClearHovered = st.hasSearch && !localSearchStates[i].query.empty() &&
                                        ptrInsidePanel && st.searchClearRect.contains(mx, my);
        // Mochila (panel 0) search bar also filters Mochila do Sprite (panel 1).
        const size_t queryIdx = (i == 1) ? 0u : i;
        const std::vector<std::wstring> searchTokens = SplitSearchTokens(localSearchStates[queryIdx].query);
        const bool searchActive = !searchTokens.empty();

        dev->SetRenderState(D3DRS_SCISSORTESTENABLE, TRUE);
        for (const auto& clip : st.visibleClips) {
            RECT scissor{};
            scissor.left   = (std::max)(0, static_cast<int>(clip.left));
            scissor.top    = (std::max)(0, static_cast<int>(clip.top));
            scissor.right  = (std::min)(vpW, static_cast<int>(clip.right));
            scissor.bottom = (std::min)(vpH, static_cast<int>(clip.bottom));
            if (scissor.right <= scissor.left || scissor.bottom <= scissor.top) continue;

            dev->SetScissorRect(&scissor);

            for (const auto& s : st.slots) {
                if (s.rect.right <= scissor.left || s.rect.left >= scissor.right ||
                    s.rect.bottom <= scissor.top || s.rect.top >= scissor.bottom) {
                    continue;
                }

                const bool locked      = SlotLockManager::IsLocked(ctype, s.bagId, s.slotIdx);
                const bool hasItem     = (s.itemId != 0);
                const bool matchedItem = searchActive && hasItem && MatchesSearchTokens(s.itemId, searchTokens);
                const bool dimSlot     = searchActive && hasItem && !matchedItem;

                const float sx = static_cast<float>(s.rect.left);
                const float sy = static_cast<float>(s.rect.top);
                const float sw = static_cast<float>(s.rect.width());
                const float sh = static_cast<float>(s.rect.height());

                if (dimSlot) {
                    // Gently dim only non-matching slots that actually hold an item.
                    ui::Renderer::DrawFilledRect(dev, sx + 1.0f, sy + 1.0f, sw - 2.0f, sh - 2.0f, 0x78080604u);
                }

                if (!locked) {
                    if (matchedItem) {
                        ui::Renderer::DrawRectOutline(dev, sx, sy, sw, sh, 0xCCFFE27Au, 1.0f);
                    } else if (st.editMode) {
                        ui::Renderer::DrawRectOutline(dev, sx, sy, sw, sh, 0x5556CCF2, 1.0f);
                    }
                }
            }

            // Draw contiguous horizontal lock frames per row (1 slot = 4 corners, 2+ slots = outer corners + center clasps).
            for (const auto& row : st.rows) {
                const size_t nCols = row.slotIndices.size();
                size_t k = 0;
                while (k < nCols) {
                    const auto& firstSlot = st.slots[row.slotIndices[k]];
                    if (!SlotLockManager::IsLocked(ctype, firstSlot.bagId, firstSlot.slotIdx)) {
                        ++k;
                        continue;
                    }

                    size_t endK = k;
                    while (endK + 1 < nCols) {
                        const auto& prevSlot = st.slots[row.slotIndices[endK]];
                        const auto& nextSlot = st.slots[row.slotIndices[endK + 1]];
                        if (!SlotLockManager::IsLocked(ctype, nextSlot.bagId, nextSlot.slotIdx)) break;
                        if ((nextSlot.rect.left - prevSlot.rect.right) > 6) break;
                        ++endK;
                    }

                    int32_t spanLeft   = firstSlot.rect.left;
                    int32_t spanTop    = firstSlot.rect.top;
                    int32_t spanRight  = st.slots[row.slotIndices[endK]].rect.right;
                    int32_t spanBottom = firstSlot.rect.bottom;
                    bool anyUndimmed   = false;
                    for (size_t c = k; c <= endK; ++c) {
                        const auto& cs = st.slots[row.slotIndices[c]];
                        spanTop    = (std::min)(spanTop, cs.rect.top);
                        spanBottom = (std::max)(spanBottom, cs.rect.bottom);
                        const bool hasItem     = (cs.itemId != 0);
                        const bool matchedItem = searchActive && hasItem && MatchesSearchTokens(cs.itemId, searchTokens);
                        const bool dimSlot     = searchActive && hasItem && !matchedItem;
                        if (!dimSlot) anyUndimmed = true;
                    }

                    if (spanRight > scissor.left && spanLeft < scissor.right &&
                        spanBottom > scissor.top && spanTop < scissor.bottom) {
                        const D3DCOLOR cornerTint = anyUndimmed ? 0xFFFFFFFFu : 0x88999999u;
                        ui::Renderer::DrawSlotLockSpanFrame(
                            dev,
                            static_cast<float>(spanLeft),
                            static_cast<float>(spanTop),
                            static_cast<float>(spanRight - spanLeft),
                            static_cast<float>(spanBottom - spanTop),
                            endK > k,
                            cornerTint);
                    }

                    k = endK + 1;
                }
            }

            // Redraw stack counts above lock corners/clasps and draw edit-mode hover highlights.
            for (const auto& s : st.slots) {
                if (s.rect.right <= scissor.left || s.rect.left >= scissor.right ||
                    s.rect.bottom <= scissor.top || s.rect.top >= scissor.bottom) {
                    continue;
                }

                const bool locked      = SlotLockManager::IsLocked(ctype, s.bagId, s.slotIdx);
                const bool hovered     = st.editMode && ptrInsidePanel && s.rect.contains(mx, my);
                const bool hasItem     = (s.itemId != 0);
                const bool matchedItem = searchActive && hasItem && MatchesSearchTokens(s.itemId, searchTokens);
                const bool dimSlot     = searchActive && hasItem && !matchedItem;

                const float sx = static_cast<float>(s.rect.left);
                const float sy = static_cast<float>(s.rect.top);
                const float sw = static_cast<float>(s.rect.width());
                const float sh = static_cast<float>(s.rect.height());

                if (locked && s.stackCount > 0) {
                    const D3DCOLOR numTint = dimSlot ? 0x99CCCCCCu : 0xFFFFFFFFu;
                    ui::Renderer::DrawStackCount(dev, s.stackCount, sx + sw - 1.0f, sy + sh + 1.0f, numTint);
                }

                if (hovered) {
                    ui::Renderer::DrawFilledRect(dev, sx + 1.0f, sy + 1.0f, sw - 2.0f, sh - 2.0f, 0x26FFFFFF);
                    ui::Renderer::DrawRectOutline(dev, sx, sy, sw, sh, 0xE0FFFFFF, 1.0f);
                }
            }

            if (st.hasButton) {
                const bool btnActive  = (popoverPanelIdx == static_cast<int>(i));
                const bool btnPressed = (pressedBtnIdx == static_cast<int>(i));
                DrawSpriteLockButton(dev, st.btnRect, btnActive, btnHovered, btnPressed);
            }

            if (st.hasSearch) {
                DrawSearchBar(dev, scissor, st, localSearchStates[i],
                              searchFocused, searchHovered, searchClearHovered);
            }
        }

        // Row lock tabs protrude from behind winRect and stay clipped by winRect + occluders.
        const bool mirrorRowTab = (kPanels[i].rowTabSide == AnchorSide::Left);
        for (size_t r = 0; r < st.rows.size(); ++r) {
            const auto& row = st.rows[r];
            std::vector<gf::RectI32> tabClips;
            tabClips.push_back(row.drawRect);
            SubtractRectFromList(tabClips, st.winRect);
            for (const auto& occ : st.occluders) {
                SubtractRectFromList(tabClips, occ);
                if (tabClips.empty()) break;
            }
            if (tabClips.empty()) continue;

            const bool rowHovered = (hoveredRowPanelIdx == static_cast<int>(i)) &&
                                    (hoveredRowIdx == static_cast<int>(r));
            const bool rowPressed = (pressedRowPanelIdx == static_cast<int>(i)) &&
                                    (pressedRowIdx == static_cast<int>(r));

            for (const auto& clip : tabClips) {
                RECT scissor{};
                scissor.left   = (std::max)(0, static_cast<int>(clip.left));
                scissor.top    = (std::max)(0, static_cast<int>(clip.top));
                scissor.right  = (std::min)(vpW, static_cast<int>(clip.right));
                scissor.bottom = (std::min)(vpH, static_cast<int>(clip.bottom));
                if (scissor.right <= scissor.left || scissor.bottom <= scissor.top) continue;

                dev->SetScissorRect(&scissor);
                ui::Renderer::DrawRowLockButtonSprite(
                    dev,
                    static_cast<float>(row.drawRect.left),
                    static_cast<float>(row.drawRect.top),
                    row.allLocked, rowHovered, rowPressed, mirrorRowTab);
            }
        }
        dev->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);
    }

    // Pass 2: Draw color popover / tooltip on top of all panels.
    if (localPopover.visible) {
        DrawColorPopover(dev, localPopover, activeBorderHue, mx, my, colorClosePressed);
    }
    if (hoveredBtnIdx >= 0 && !brushActive && !uiDragging && !ptrOverPopover && !colorHueDragging &&
        hoveredBtnIdx != popoverPanelIdx) {
        const auto idx = static_cast<size_t>(hoveredBtnIdx);
        DrawTooltip(dev, localStates[idx].btnRect, kPanels[idx].title);
    } else if (hoveredRowPanelIdx >= 0 && hoveredRowIdx >= 0 && !brushActive && !uiDragging && !ptrOverPopover && !colorHueDragging) {
        const auto pIdx = static_cast<size_t>(hoveredRowPanelIdx);
        const auto rIdx = static_cast<size_t>(hoveredRowIdx);
        if (rIdx < localStates[pIdx].rows.size()) {
            const auto& row = localStates[pIdx].rows[rIdx];
            DrawRowTooltip(dev, row.hitRect, kPanels[pIdx].rowTabSide, rIdx + 1, row.allLocked);
        }
    }

    CoopArenaHudFeature::OnRender(dev, mx, my);
    RunwayWrapFeature::OnRender(dev);
    ItemTimerFeature::OnRender(dev, mx, my);
}

void InventoryLockFeature::CollectVisibleWindowClips(uint8_t* selfRoot, const gf::RectI32& targetRect, std::vector<gf::RectI32>& outClips) {
    outClips.clear();
    if (!gf::IsValidPtr(selfRoot)) return;
    std::vector<gf::RectI32> occs;
    CollectOccludingRectsAbove(selfRoot, occs);
    {
        std::lock_guard<std::mutex> lock(g_uiMutex);
        if (g_colorPopoverPanelIdx >= 0 && g_colorPopoverLayout.visible) {
            occs.push_back(g_colorPopoverLayout.panelRect);
        }
    }
    outClips.push_back(targetRect);
    for (const auto& occ : occs) {
        SubtractRectFromList(outClips, occ);
    }
}

bool InventoryLockFeature::OnWndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam, LRESULT& outResult) {
    bool timerHandled = false;
    bool allowTimerInput = false;
    {
        std::lock_guard<std::mutex> lock(g_uiMutex);
        if (msg == WM_MOUSEMOVE || msg == WM_LBUTTONDOWN || msg == WM_LBUTTONUP ||
            msg == WM_LBUTTONDBLCLK || msg == WM_RBUTTONDOWN || msg == WM_RBUTTONUP ||
            msg == WM_RBUTTONDBLCLK || msg == WM_MBUTTONDOWN || msg == WM_MBUTTONUP ||
            msg == WM_MBUTTONDBLCLK) {
            ClientToViewportCoords(hWnd, lParam, g_mouseX, g_mouseY);
        }
        allowTimerInput = !g_brushActive && !g_colorHueDragging &&
                          !(g_colorPopoverPanelIdx >= 0 && g_colorPopoverLayout.visible &&
                            g_colorPopoverLayout.panelRect.contains(g_mouseX, g_mouseY));
    }
    if (allowTimerInput) {
        if (CoopArenaHudFeature::OnWndProc(hWnd, msg, wParam, lParam, outResult)) {
            if (msg == WM_LBUTTONDOWN || msg == WM_RBUTTONDOWN) {
                std::lock_guard<std::mutex> lock(g_uiMutex);
                g_focusedSearchIdx = -1;
            }
            return true;
        }
        timerHandled = ItemTimerFeature::OnWndProc(hWnd, msg, wParam, lParam, outResult);
        if (timerHandled) {
            if (msg == WM_LBUTTONDOWN || msg == WM_RBUTTONDOWN) {
                std::lock_guard<std::mutex> lock(g_uiMutex);
                g_focusedSearchIdx = -1;
            }
            return true;
        }
    }

    std::lock_guard<std::mutex> lock(g_uiMutex);

    if (msg == WM_KILLFOCUS || msg == WM_CAPTURECHANGED) {
        if (g_brushActive || g_colorHueDragging) {
            g_brushActive      = false;
            g_brushPanelIdx    = -1;
            g_colorHueDragging = false;
            SlotLockManager::Save();
        }
        g_colorClosePressed  = false;
        g_focusedSearchIdx   = -1;
        g_pressedBtnIdx      = -1;
        g_pressedRowPanelIdx = -1;
        g_pressedRowIdx      = -1;
        g_swallowNextLBtnUp  = false;
        g_swallowNextRBtnUp  = false;
        g_swallowNextMBtnUp  = false;
        return false;
    }

    if (msg == WM_LBUTTONUP) {
        g_pressedBtnIdx      = -1;
        g_pressedRowPanelIdx = -1;
        g_pressedRowIdx      = -1;
        const bool wasClosePressed = g_colorClosePressed;
        g_colorClosePressed = false;
        if (wasClosePressed && g_colorPopoverPanelIdx >= 0 && g_colorPopoverLayout.visible &&
            g_colorPopoverLayout.closeRect.contains(g_mouseX, g_mouseY)) {
            CloseColorPopover();
        }
        const bool wasBrush = g_brushActive || g_colorHueDragging;
        if (g_brushActive || g_colorHueDragging) {
            g_brushActive      = false;
            g_brushPanelIdx    = -1;
            g_colorHueDragging = false;
            SlotLockManager::Save();
        }
        if (wasBrush || wasClosePressed || g_swallowNextLBtnUp) {
            g_swallowNextLBtnUp = false;
            outResult = 0;
            return true;
        }
        return false;
    }

    if (msg == WM_RBUTTONUP) {
        if (g_swallowNextRBtnUp) {
            g_swallowNextRBtnUp = false;
            outResult = 0;
            return true;
        }
        return false;
    }

    if (msg == WM_MBUTTONUP) {
        if (g_swallowNextMBtnUp) {
            g_swallowNextMBtnUp = false;
            outResult = 0;
            return true;
        }
        return false;
    }

    if (g_focusedSearchIdx >= 0 && g_focusedSearchIdx < static_cast<int>(kPanels.size()) &&
        g_panelStates[static_cast<size_t>(g_focusedSearchIdx)].visible &&
        g_panelStates[static_cast<size_t>(g_focusedSearchIdx)].hasSearch) {
        if (msg == WM_KEYDOWN || msg == WM_SYSKEYDOWN || msg == WM_KEYUP || msg == WM_SYSKEYUP ||
            msg == WM_CHAR || msg == WM_SYSCHAR) {
            if (msg == WM_SYSKEYDOWN && wParam == VK_F4 && (GetAsyncKeyState(VK_MENU) & 0x8000) != 0) {
                return false;
            }

            constexpr size_t kMaxSearchLen = 48;
            auto& sb = g_searchStates[static_cast<size_t>(g_focusedSearchIdx)];
            if (sb.caretPos > sb.query.size()) sb.caretPos = sb.query.size();

            if (msg == WM_KEYDOWN) {
                const bool ctrlDown = (GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0;
                if (wParam == VK_ESCAPE) {
                    sb.query.clear();
                    sb.caretPos        = 0;
                    g_focusedSearchIdx = -1;
                } else if (wParam == VK_RETURN) {
                    g_focusedSearchIdx = -1;
                } else if (wParam == VK_BACK) {
                    if (ctrlDown) {
                        sb.query.clear();
                        sb.caretPos = 0;
                    } else if (sb.caretPos > 0) {
                        sb.query.erase(sb.caretPos - 1, 1);
                        --sb.caretPos;
                    }
                } else if (wParam == VK_DELETE) {
                    if (sb.caretPos < sb.query.size()) {
                        sb.query.erase(sb.caretPos, 1);
                    }
                } else if (wParam == VK_LEFT) {
                    if (sb.caretPos > 0) --sb.caretPos;
                } else if (wParam == VK_RIGHT) {
                    if (sb.caretPos < sb.query.size()) ++sb.caretPos;
                } else if (wParam == VK_HOME) {
                    sb.caretPos = 0;
                } else if (wParam == VK_END) {
                    sb.caretPos = sb.query.size();
                } else if (ctrlDown && wParam == 'V') {
                    if (OpenClipboard(hWnd)) {
                        HANDLE hData = GetClipboardData(CF_UNICODETEXT);
                        if (hData) {
                            const auto* clip = static_cast<const wchar_t*>(GlobalLock(hData));
                            if (clip) {
                                for (const wchar_t* p = clip; *p && sb.query.size() < kMaxSearchLen; ++p) {
                                    if (*p >= 0x20 && *p != 0x7F) {
                                        sb.query.insert(sb.caretPos, 1, *p);
                                        ++sb.caretPos;
                                    }
                                }
                                GlobalUnlock(hData);
                            }
                        }
                        CloseClipboard();
                    }
                } else if (ctrlDown && wParam == 'X') {
                    sb.query.clear();
                    sb.caretPos = 0;
                }
            } else if (msg == WM_CHAR) {
                const bool ctrlDown = (GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0;
                if (!ctrlDown && wParam >= 0x20 && wParam != 0x7F && sb.query.size() < kMaxSearchLen) {
                    wchar_t wch = L'\0';
                    if (wParam <= 0xFF) {
                        const char ch = static_cast<char>(wParam & 0xFF);
                        if (MultiByteToWideChar(CP_ACP, 0, &ch, 1, &wch, 1) <= 0) {
                            wch = static_cast<wchar_t>(wParam);
                        }
                    } else {
                        wch = static_cast<wchar_t>(wParam);
                    }
                    if (wch >= 0x20 && wch != 0x7F) {
                        sb.query.insert(sb.caretPos, 1, wch);
                        ++sb.caretPos;
                    }
                }
            }

            outResult = 0;
            return true;
        }
    } else {
        g_focusedSearchIdx = -1;
    }

    if (msg == WM_KEYDOWN && wParam == VK_ESCAPE) {
        if (g_colorPopoverPanelIdx >= 0) {
            if (g_colorHueDragging) {
                SlotLockManager::Save();
            }
            CloseColorPopover();
            outResult = 0;
            return true;
        }
        bool anyEdit = false;
        for (auto& st : g_panelStates) {
            if (st.editMode) {
                st.editMode = false;
                anyEdit = true;
            }
        }
        if (anyEdit) {
            if (g_brushActive) {
                g_brushActive   = false;
                g_brushPanelIdx = -1;
                SlotLockManager::Save();
            }
            outResult = 0;
            return true;
        }
        return false;
    }

    if (msg == WM_LBUTTONDOWN || msg == WM_LBUTTONDBLCLK) {
        g_focusedSearchIdx = -1;

        // 0a. Check open border-color popover controls before anything underneath.
        if (g_colorPopoverPanelIdx >= 0 && g_colorPopoverLayout.visible &&
            g_colorPopoverLayout.panelRect.contains(g_mouseX, g_mouseY)) {
            if (msg == WM_LBUTTONDOWN) {
                if (g_colorPopoverLayout.closeRect.contains(g_mouseX, g_mouseY)) {
                    g_colorClosePressed = true;
                } else if (g_colorPopoverLayout.sliderHitRect.contains(g_mouseX, g_mouseY)) {
                    const uint16_t hue = ComputeHueFromBarX(g_colorPopoverLayout.hueBarRect, g_mouseX);
                    SlotLockManager::SetBorderHue(hue, false);
                    ui::Renderer::SetBorderHue(hue);
                    g_colorHueDragging = true;
                } else {
                    for (size_t p = 0; p < kBorderPresets.size(); ++p) {
                        if (g_colorPopoverLayout.swatchRects[p].contains(g_mouseX, g_mouseY)) {
                            const uint16_t hue = kBorderPresets[p].hue;
                            SlotLockManager::SetBorderHue(hue, true);
                            ui::Renderer::SetBorderHue(hue);
                            break;
                        }
                    }
                }
            }
            g_swallowNextLBtnUp = true;
            outResult = 0;
            return true;
        }

        // 0b. Left-clicking the padlock button toggles the border-color popover directly.
        for (size_t i = 0; i < kPanels.size(); ++i) {
            const auto& st = g_panelStates[i];
            if (st.visible && st.hasButton && st.btnRect.contains(g_mouseX, g_mouseY) &&
                !IsPointOccluded(st, g_mouseX, g_mouseY)) {
                if (msg == WM_LBUTTONDOWN) {
                    if (g_colorPopoverPanelIdx == static_cast<int>(i)) {
                        CloseColorPopover();
                    } else {
                        g_colorPopoverPanelIdx = static_cast<int>(i);
                    }
                    if (g_brushActive) {
                        g_brushActive   = false;
                        g_brushPanelIdx = -1;
                        SlotLockManager::Save();
                    }
                }
                g_pressedBtnIdx     = static_cast<int>(i);
                g_swallowNextLBtnUp = true;
                outResult = 0;
                return true;
            }
        }

        // Clicking outside closes any open color popover.
        if (g_colorPopoverPanelIdx >= 0) {
            CloseColorPopover();
        }

        // 0. Check inventory/sprite/bank search bars first (respecting Z-order occlusion).
        for (size_t i = 0; i < kPanels.size(); ++i) {
            const auto& st = g_panelStates[i];
            if (!st.visible || !st.hasSearch) continue;
            if (st.searchRect.contains(g_mouseX, g_mouseY) && !IsPointOccluded(st, g_mouseX, g_mouseY)) {
                auto& sb = g_searchStates[i];
                if (!sb.query.empty() && st.searchClearRect.contains(g_mouseX, g_mouseY)) {
                    sb.query.clear();
                    sb.caretPos = 0;
                } else {
                    sb.caretPos = sb.query.size();
                }
                g_focusedSearchIdx = static_cast<int>(i);
                if (g_brushActive) {
                    g_brushActive   = false;
                    g_brushPanelIdx = -1;
                    SlotLockManager::Save();
                }
                g_swallowNextLBtnUp = true;
                outResult = 0;
                return true;
            }
        }

        // 1b. Check per-row sliding lock tabs on the left/right edges of visible panels.
        if (!gf::IsUiDragging()) {
            for (size_t i = 0; i < kPanels.size(); ++i) {
                const auto& st = g_panelStates[i];
                size_t rowIdx = 0;
                if (FindRowTabInPanel(st, g_mouseX, g_mouseY, rowIdx)) {
                    if (msg == WM_LBUTTONDOWN) {
                        const int ctype = kPanels[i].containerType;
                        const auto& row = st.rows[rowIdx];
                        const bool nextLocked = !row.allLocked;
                        for (size_t sIdx : row.slotIndices) {
                            if (sIdx < st.slots.size()) {
                                const auto& slot = st.slots[sIdx];
                                SlotLockManager::SetLocked(ctype, slot.bagId, slot.slotIdx, nextLocked, false);
                            }
                        }
                        SlotLockManager::Save();
                        if (g_brushActive) {
                            g_brushActive   = false;
                            g_brushPanelIdx = -1;
                        }
                    }
                    g_pressedRowPanelIdx = static_cast<int>(i);
                    g_pressedRowIdx      = static_cast<int>(rowIdx);
                    g_swallowNextLBtnUp  = true;
                    outResult = 0;
                    return true;
                }
            }
        }

        // 2. Check slot clicks in whichever panel currently has editMode active.
        if (!gf::IsUiDragging()) {
            for (size_t i = 0; i < kPanels.size(); ++i) {
                const auto& st = g_panelStates[i];
                if (!st.visible || !st.editMode) continue;

                VisibleSlotRect slot{};
                if (FindSlotInPanel(st, g_mouseX, g_mouseY, slot)) {
                    const int ctype = kPanels[i].containerType;
                    const bool nextState = !SlotLockManager::IsLocked(ctype, slot.bagId, slot.slotIdx);
                    SlotLockManager::SetLocked(ctype, slot.bagId, slot.slotIdx, nextState, false);
                    g_brushActive       = true;
                    g_brushPanelIdx     = static_cast<int>(i);
                    g_brushTargetState  = nextState;
                    g_swallowNextLBtnUp = true;
                    outResult = 0;
                    return true;
                }
            }
        }
        return false;
    }

    if (msg == WM_MOUSEMOVE) {
        if (g_colorHueDragging && g_colorPopoverPanelIdx >= 0 && g_colorPopoverLayout.visible) {
            if ((wParam & MK_LBUTTON) == 0) {
                g_colorHueDragging = false;
                SlotLockManager::Save();
                return false;
            }
            const uint16_t hue = ComputeHueFromBarX(g_colorPopoverLayout.hueBarRect, g_mouseX);
            SlotLockManager::SetBorderHue(hue, false);
            ui::Renderer::SetBorderHue(hue);
            outResult = 0;
            return true;
        }
        if (g_brushActive && g_brushPanelIdx >= 0 && g_brushPanelIdx < static_cast<int>(kPanels.size())) {
            if ((wParam & MK_LBUTTON) == 0) {
                g_brushActive   = false;
                g_brushPanelIdx = -1;
                SlotLockManager::Save();
                return false;
            }
            const auto idx = static_cast<size_t>(g_brushPanelIdx);
            const auto& st = g_panelStates[idx];
            if (st.visible && st.editMode) {
                VisibleSlotRect slot{};
                if (FindSlotInPanel(st, g_mouseX, g_mouseY, slot)) {
                    SlotLockManager::SetLocked(kPanels[idx].containerType,
                                               slot.bagId, slot.slotIdx, g_brushTargetState, false);
                }
            }
            outResult = 0;
            return true;
        }
        return false;
    }

    if (msg == WM_RBUTTONDOWN || msg == WM_RBUTTONDBLCLK) {
        g_focusedSearchIdx = -1;

        if (g_colorPopoverPanelIdx >= 0 && g_colorPopoverLayout.visible) {
            if (g_colorPopoverLayout.panelRect.contains(g_mouseX, g_mouseY)) {
                g_swallowNextRBtnUp = true;
                outResult = 0;
                return true;
            }
            CloseColorPopover();
        }

        // Swallow right-clicks on the padlock button so background UI does not react.
        for (size_t i = 0; i < kPanels.size(); ++i) {
            const auto& st = g_panelStates[i];
            if (st.visible && st.hasButton && st.btnRect.contains(g_mouseX, g_mouseY) &&
                !IsPointOccluded(st, g_mouseX, g_mouseY)) {
                g_swallowNextRBtnUp = true;
                outResult = 0;
                return true;
            }
        }

        // Right-clicking the search box quickly clears the filter and focuses it.
        for (size_t i = 0; i < kPanels.size(); ++i) {
            const auto& st = g_panelStates[i];
            if (!st.visible || !st.hasSearch) continue;
            if (st.searchRect.contains(g_mouseX, g_mouseY) && !IsPointOccluded(st, g_mouseX, g_mouseY)) {
                if (msg == WM_RBUTTONDOWN) {
                    g_searchStates[i].query.clear();
                    g_searchStates[i].caretPos = 0;
                    g_focusedSearchIdx = static_cast<int>(i);
                }
                g_swallowNextRBtnUp = true;
                outResult = 0;
                return true;
            }
        }

        // Swallow right-clicks on row lock tabs so background UI does not react.
        for (size_t i = 0; i < kPanels.size(); ++i) {
            size_t dummyRow = 0;
            if (FindRowTabInPanel(g_panelStates[i], g_mouseX, g_mouseY, dummyRow)) {
                g_swallowNextRBtnUp = true;
                outResult = 0;
                return true;
            }
        }

        // Edit mode right-click toggles single slot.
        for (size_t i = 0; i < kPanels.size(); ++i) {
            const auto& st = g_panelStates[i];
            if (!st.visible || !st.editMode) continue;
            VisibleSlotRect slot{};
            if (FindSlotInPanel(st, g_mouseX, g_mouseY, slot)) {
                if (msg == WM_RBUTTONDOWN) {
                    SlotLockManager::ToggleLocked(kPanels[i].containerType, slot.bagId, slot.slotIdx);
                }
                g_swallowNextRBtnUp = true;
                outResult = 0;
                return true;
            }
        }
        return false;
    }

    if (msg == WM_MBUTTONDOWN || msg == WM_MBUTTONDBLCLK) {
        // Quick shortcut outside/inside edit mode: Alt + Middle-Click (scroll wheel click) on any visible slot.
        if ((GetAsyncKeyState(VK_MENU) & 0x8000) != 0 && !gf::IsUiDragging()) {
            for (size_t i = 0; i < kPanels.size(); ++i) {
                const auto& st = g_panelStates[i];
                if (!st.visible) continue;
                VisibleSlotRect slot{};
                if (FindSlotInPanel(st, g_mouseX, g_mouseY, slot)) {
                    if (msg == WM_MBUTTONDOWN) {
                        SlotLockManager::ToggleLocked(kPanels[i].containerType, slot.bagId, slot.slotIdx);
                    }
                    g_swallowNextMBtnUp = true;
                    outResult = 0;
                    return true;
                }
            }
        }
        return false;
    }

    return false;
}

} // namespace feat
