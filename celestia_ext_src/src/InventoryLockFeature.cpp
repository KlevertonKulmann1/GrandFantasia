#include "InventoryLockFeature.hpp"
#include "D3D9Hook.hpp"
#include "GameStructs.hpp"
#include "HookEngine.hpp"
#include "LockButtonSprites.hpp"
#include "Logger.hpp"
#include "SlotLockManager.hpp"
#include "UIRenderer.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cwchar>
#include <mutex>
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
    const wchar_t* title;
};

constexpr std::array<PanelConfig, 3> kPanels = {{
    { 0, gf::addr::g_pInventoryUI,    0xB0, true,  7000, AnchorSide::Left,  4, L"Mochila e Sprite"  },
    { 8, gf::addr::g_pElfInventoryUI, 0xB0, false,    0, AnchorSide::Left,  0, L"Mochila do Sprite" },
    { 4, gf::addr::g_pStorageUI,      0xBC, true,  7000, AnchorSide::Right, 4, L"Banco"             },
}};

struct VisibleSlotRect {
    uint16_t    bagId   = 0;
    uint16_t    slotIdx = 0;
    gf::RectI32 rect{};
};

struct PanelRuntimeState {
    bool                         visible   = false;
    bool                         hasButton = false;
    bool                         editMode  = false;
    gf::RectI32                  panelRect{};
    gf::RectI32                  btnRect{};
    std::vector<VisibleSlotRect> slots;
    std::vector<gf::RectI32>     occluders;
    std::vector<gf::RectI32>     visibleClips;
};

std::mutex                              g_uiMutex;
std::array<PanelRuntimeState, 3>        g_panelStates{};
bool                                    g_brushActive       = false;
int                                     g_brushPanelIdx     = -1;
int                                     g_pressedBtnIdx     = -1;
bool                                    g_brushTargetState  = true;
bool                                    g_swallowNextLBtnUp = false;
bool                                    g_swallowNextRBtnUp = false;
bool                                    g_swallowNextMBtnUp = false;
bool                                    g_suppressDiLmb     = false;
bool                                    g_suppressDiRmb     = false;
bool                                    g_suppressDiMmb     = false;
int32_t                                 g_mouseX            = -1;
int32_t                                 g_mouseY            = -1;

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
                    if (!gf::IsValidPtr(win)) continue;
                    uint8_t* winRoot = gf::GetBaseWndRoot(win);
                    if (!winRoot || winRoot == selfRoot || winRoot == desktopRoot) continue;
                    if (!gf::IsBaseWndVisible(winRoot)) continue;
                    gf::RectI32 r{};
                    if (!gf::GetBaseWndRect(winRoot, r)) continue;
                    if (r.width() >= vpW - 16 && r.height() >= vpH - 16) continue;
                    outOccluders.push_back(r);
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
                if (!gf::IsValidPtr(win)) continue;
                uint8_t* winRoot = gf::GetBaseWndRoot(win);
                if (!winRoot || winRoot == selfRoot || winRoot == desktopRoot) continue;
                if (!gf::IsBaseWndVisible(winRoot)) continue;
                gf::RectI32 r{};
                if (!gf::GetBaseWndRect(winRoot, r)) continue;
                if (r.width() >= vpW - 16 && r.height() >= vpH - 16) continue;
                outOccluders.push_back(r);
            }
        }
    }

    auto tryAddTooltipWnd = [&](uint8_t* baseWnd) {
        if (gf::IsValidPtr(baseWnd) && baseWnd != selfRoot && baseWnd != desktopRoot &&
            gf::IsBaseWndVisible(baseWnd)) {
            gf::RectI32 r{};
            if (gf::GetBaseWndRect(baseWnd, r) && !(r.width() >= vpW - 16 && r.height() >= vpH - 16)) {
                outOccluders.push_back(r);
            }
        }
    };

    uint8_t* richTip = *reinterpret_cast<uint8_t* const*>(gf::addr::g_pItemTooltipWnd);
    if (gf::IsValidPtr(richTip)) {
        tryAddTooltipWnd(gf::GetBaseWndRoot(richTip));
        tryAddTooltipWnd(*reinterpret_cast<uint8_t* const*>(richTip + 0xA8));
    }
    uint8_t* simpleTip = *reinterpret_cast<uint8_t* const*>(gf::addr::g_pSimpleTooltipWnd);
    if (gf::IsValidPtr(simpleTip)) {
        tryAddTooltipWnd(gf::GetBaseWndRoot(simpleTip));
    }
}

void DrawTooltip(IDirect3DDevice9* dev, const gf::RectI32& anchor, const wchar_t* panelTitle, bool active) {
    wchar_t header[96]{};
    std::swprintf(header, 96, L"Cadeado de Slots (%ls)", panelTitle);

    const wchar_t* line2 = nullptr;
    if (active) {
        line2 = L"Modo cadeado ATIVO: clique ou arraste nos slots.";
    } else if (std::wcsstr(panelTitle, L"Banco") != nullptr) {
        line2 = L"Clique para travar/destravar slots do Banco.";
    } else {
        line2 = L"Clique para travar/destravar Mochila e Sprite.";
    }
    const wchar_t* line3 = L"Slots travados ficam protegidos ao clicar em Organizar.";
    const wchar_t* line4 = L"Atalho rapido: Alt + Clique do Meio (rodinha).";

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
    ui::Renderer::DrawTextLabel(dev, line2,  fx + padX, cy, active ? 0xFFFFE57F : 0xFFF2EAD8, false);
    cy += static_cast<float>(h2 + 2);
    ui::Renderer::DrawTextLabel(dev, line3,  fx + padX, cy, 0xFFE6DEC8, false);
    cy += static_cast<float>(h3 + 2);
    ui::Renderer::DrawTextLabel(dev, line4,  fx + padX, cy, 0xFFB0D8FF, false);
}

void DrawSpriteLockButton(IDirect3DDevice9* dev, const gf::RectI32& r, bool active, bool hovered, bool pressed) {
    ui::Renderer::DrawLockButtonSprite(
        dev, static_cast<float>(r.left), static_cast<float>(r.top), active, hovered, pressed);
}

void CollectPanelRuntime(uint8_t* mgr, const PanelConfig& cfg, PanelRuntimeState& out) {
    out.slots.clear();
    out.occluders.clear();
    out.visibleClips.clear();
    out.hasButton = false;
    out.visible   = false;
    out.panelRect = {};

    uint8_t* uiObj = gf::GetUISingleton(cfg.globalPtrAddr);
    uint8_t* root  = gf::GetBaseWndRoot(uiObj);
    if (!uiObj || !root || !gf::IsBaseWndVisible(root)) {
        out.editMode = false;
        return;
    }

    out.visible = true;
    gf::GetBaseWndRect(root, out.panelRect);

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

            out.slots.push_back({bagId, slotIdx, r});
            out.panelRect.left   = (std::min)(out.panelRect.left, r.left);
            out.panelRect.top    = (std::min)(out.panelRect.top, r.top);
            out.panelRect.right  = (std::max)(out.panelRect.right, r.right);
            out.panelRect.bottom = (std::max)(out.panelRect.bottom, r.bottom);
        }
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

    bool overButton   = false;
    bool overEditSlot = false;
    bool overAnySlot  = false;
    bool brushActive  = false;
    {
        std::lock_guard<std::mutex> lock(g_uiMutex);
        const int32_t rawX = *reinterpret_cast<const int32_t*>(gf::addr::g_mouseCursorX);
        const int32_t rawY = *reinterpret_cast<const int32_t*>(gf::addr::g_mouseCursorY);
        int32_t vpX = g_mouseX;
        int32_t vpY = g_mouseY;
        RawClientToViewport(dx9::GetGameHwnd(), rawX, rawY, vpX, vpY);
        g_mouseX = vpX;
        g_mouseY = vpY;

        brushActive = g_brushActive;
        for (const auto& st : g_panelStates) {
            if (!st.visible) continue;
            if (st.hasButton && st.btnRect.contains(vpX, vpY) && !IsPointOccluded(st, vpX, vpY)) {
                overButton = true;
            }
            VisibleSlotRect dummy{};
            if (FindSlotInPanel(st, vpX, vpY, dummy)) {
                overAnySlot = true;
                if (st.editMode) {
                    overEditSlot = true;
                }
            }
        }
    }

    const bool dragging = gf::IsUiDragging();
    const bool altHeld  = (GetAsyncKeyState(VK_MENU) & 0x8000) != 0;

    const bool wantSuppressLmb = overButton || brushActive || (overEditSlot && !dragging);
    const bool wantSuppressRmb = brushActive || (overEditSlot && !dragging);
    const bool wantSuppressMmb = brushActive || (overEditSlot && !dragging) || (altHeld && overAnySlot && !dragging);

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

    if (wantSuppressLmb || g_suppressDiLmb) {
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
}

void InventoryLockFeature::OnRender(IDirect3DDevice9* dev) {
    uint8_t* player = gf::GetLocalPlayer();
    uint8_t* mgr    = gf::GetItemContainerMgr();

    if (!player || !mgr) {
        std::lock_guard<std::mutex> lock(g_uiMutex);
        for (auto& st : g_panelStates) {
            st.visible   = false;
            st.hasButton = false;
            st.editMode  = false;
            st.slots.clear();
            st.occluders.clear();
            st.visibleClips.clear();
        }
        g_brushActive   = false;
        g_brushPanelIdx = -1;
        return;
    }

    SlotLockManager::EnsureLoadedForCurrentChar();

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

    int32_t mx = -1, my = -1;
    bool brushActive = false;
    int pressedBtnIdx = -1;
    {
        std::lock_guard<std::mutex> lock(g_uiMutex);
        for (size_t i = 0; i < kPanels.size(); ++i) {
            g_panelStates[i].visible      = localStates[i].visible;
            g_panelStates[i].hasButton    = localStates[i].hasButton;
            g_panelStates[i].panelRect    = localStates[i].panelRect;
            g_panelStates[i].btnRect      = localStates[i].btnRect;
            g_panelStates[i].slots        = localStates[i].slots;
            g_panelStates[i].occluders    = localStates[i].occluders;
            g_panelStates[i].visibleClips = localStates[i].visibleClips;
            if (!localStates[i].visible) {
                g_panelStates[i].editMode = false;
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
        }
        mx            = g_mouseX;
        my            = g_mouseY;
        brushActive   = g_brushActive;
        pressedBtnIdx = g_pressedBtnIdx;
    }

    // Pass 1: Draw slot overlays and buttons clipped by higher-Z game windows.
    int vpW = 1024, vpH = 768;
    dx9::GetViewportSize(vpW, vpH);

    int hoveredBtnIdx = -1;
    for (size_t i = 0; i < kPanels.size(); ++i) {
        const auto& st = localStates[i];
        if (!st.visible || st.visibleClips.empty()) continue;

        const bool ptrInsidePanel = !IsPointOccluded(st, mx, my);
        const int ctype = kPanels[i].containerType;
        const bool btnHovered = st.hasButton && ptrInsidePanel && st.btnRect.contains(mx, my);
        if (btnHovered) {
            hoveredBtnIdx = static_cast<int>(i);
        }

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

                const bool locked  = SlotLockManager::IsLocked(ctype, s.bagId, s.slotIdx);
                const bool hovered = st.editMode && ptrInsidePanel && s.rect.contains(mx, my);

                const float sx = static_cast<float>(s.rect.left);
                const float sy = static_cast<float>(s.rect.top);
                const float sw = static_cast<float>(s.rect.width());
                const float sh = static_cast<float>(s.rect.height());

                if (locked) {
                    ui::Renderer::DrawFilledRect(dev, sx + 1.0f, sy + 1.0f, sw - 2.0f, sh - 2.0f, 0x2AFFB830);
                    ui::Renderer::DrawRectOutline(dev, sx, sy, sw, sh, 0xDDFFC23D, 1.0f);
                    ui::Renderer::DrawLockIcon(dev, sx + sw - 10.0f, sy + 1.0f, 0xFFFFC83D, 0xFFFFF2BD);
                } else if (st.editMode) {
                    ui::Renderer::DrawRectOutline(dev, sx, sy, sw, sh, 0x5556CCF2, 1.0f);
                }

                if (hovered) {
                    ui::Renderer::DrawFilledRect(dev, sx + 1.0f, sy + 1.0f, sw - 2.0f, sh - 2.0f, 0x26FFFFFF);
                    ui::Renderer::DrawRectOutline(dev, sx, sy, sw, sh, 0xE0FFFFFF, 1.0f);
                }
            }

            if (st.hasButton) {
                const bool btnPressed = (pressedBtnIdx == static_cast<int>(i));
                DrawSpriteLockButton(dev, st.btnRect, st.editMode, btnHovered, btnPressed);
            }
        }
        dev->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);
    }

    // Pass 2: Draw tooltip on top of all panels.
    if (hoveredBtnIdx >= 0 && !brushActive && !gf::IsUiDragging()) {
        const auto idx = static_cast<size_t>(hoveredBtnIdx);
        DrawTooltip(dev, localStates[idx].btnRect, kPanels[idx].title, localStates[idx].editMode);
    }
}

bool InventoryLockFeature::OnWndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam, LRESULT& outResult) {
    std::lock_guard<std::mutex> lock(g_uiMutex);

    if (msg == WM_MOUSEMOVE || msg == WM_LBUTTONDOWN || msg == WM_LBUTTONUP ||
        msg == WM_LBUTTONDBLCLK || msg == WM_RBUTTONDOWN || msg == WM_RBUTTONUP ||
        msg == WM_RBUTTONDBLCLK || msg == WM_MBUTTONDOWN || msg == WM_MBUTTONUP ||
        msg == WM_MBUTTONDBLCLK) {
        ClientToViewportCoords(hWnd, lParam, g_mouseX, g_mouseY);
    }

    if (msg == WM_KILLFOCUS || msg == WM_CAPTURECHANGED) {
        if (g_brushActive) {
            g_brushActive   = false;
            g_brushPanelIdx = -1;
            SlotLockManager::Save();
        }
        g_pressedBtnIdx     = -1;
        g_swallowNextLBtnUp = false;
        g_swallowNextRBtnUp = false;
        g_swallowNextMBtnUp = false;
        return false;
    }

    if (msg == WM_LBUTTONUP) {
        g_pressedBtnIdx = -1;
        const bool wasBrush = g_brushActive;
        if (g_brushActive) {
            g_brushActive   = false;
            g_brushPanelIdx = -1;
            SlotLockManager::Save();
        }
        if (wasBrush || g_swallowNextLBtnUp) {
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

    if (msg == WM_KEYDOWN && wParam == VK_ESCAPE) {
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
        // 1. Check padlock toggle buttons across visible panels (respecting Z-order occlusion).
        for (size_t i = 0; i < kPanels.size(); ++i) {
            auto& st = g_panelStates[i];
            if (st.visible && st.hasButton && st.btnRect.contains(g_mouseX, g_mouseY) &&
                !IsPointOccluded(st, g_mouseX, g_mouseY)) {
                if (msg == WM_LBUTTONDOWN) {
                    const bool newEdit = !st.editMode;
                    if (i == 0) {
                        g_panelStates[0].editMode = newEdit;
                        g_panelStates[1].editMode = g_panelStates[1].visible && newEdit;
                        g_panelStates[2].editMode = false;
                    } else {
                        g_panelStates[0].editMode = false;
                        g_panelStates[1].editMode = false;
                        g_panelStates[2].editMode = newEdit;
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
