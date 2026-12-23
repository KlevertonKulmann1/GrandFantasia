#include "RunwayWrapFeature.hpp"

#include "D3D9Hook.hpp"
#include "GameStructs.hpp"
#include "HookEngine.hpp"
#include "InventoryLockFeature.hpp"
#include "Logger.hpp"
#include "UIRenderer.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

namespace feat {
namespace {

using TextSetTextFn = void (__thiscall*)(uint8_t* self, const char* text, uint32_t color, uint32_t unk);

constexpr int kNumCategories   = 5;
constexpr int kSlotsPerCat     = 4;
constexpr int kTotalSlots      = kNumCategories * kSlotsPerCat;
constexpr int kLineStepPx      = 13;

struct RunwayBuffEntry {
    int32_t                   windowId     = 0;
    std::wstring              text;
    uint32_t                  color        = 0xFFFFFFFFu;
    int32_t                   cachedWidth  = -1;
    std::vector<std::wstring> wrappedLines;
};

hook::InlineHook                      g_hkTextSetText{};
TextSetTextFn                         g_origTextSetText = nullptr;
std::mutex                            g_mutex;
std::array<RunwayBuffEntry, kTotalSlots> g_entries{};

std::wstring Cp1252ToWide(const char* raw) {
    if (!raw || raw[0] == '\0') return {};
    const int needed = MultiByteToWideChar(1252u, 0u, raw, -1, nullptr, 0);
    if (needed <= 1) return {};
    std::wstring out(static_cast<size_t>(needed - 1), L'\0');
    MultiByteToWideChar(1252u, 0u, raw, -1, out.data(), needed - 1);
    return out;
}

int MeasureWidth(const std::wstring& s) {
    if (s.empty()) return 0;
    int w = 0;
    int h = 0;
    ui::Renderer::MeasureTextLabel(s.c_str(), false, w, h);
    return w;
}

// Splits text into segments preserving word boundaries (' ' and post-'-' breaks).
std::vector<std::wstring> TokenizeForWrap(const std::wstring& text) {
    std::vector<std::wstring> tokens;
    std::wstring cur;
    for (wchar_t ch : text) {
        if (ch == L' ' || ch == L'\t' || ch == L'\r' || ch == L'\n') {
            if (!cur.empty()) {
                tokens.push_back(std::move(cur));
                cur.clear();
            }
        } else {
            cur.push_back(ch);
            if (ch == L'-') {
                tokens.push_back(std::move(cur));
                cur.clear();
            }
        }
    }
    if (!cur.empty()) {
        tokens.push_back(std::move(cur));
    }
    return tokens;
}

void AppendForcedBreak(const std::wstring& tok, int maxW, std::vector<std::wstring>& outLines) {
    std::wstring chunk;
    for (wchar_t ch : tok) {
        std::wstring test = chunk + ch;
        if (!chunk.empty() && MeasureWidth(test) > maxW) {
            outLines.push_back(std::move(chunk));
            chunk.assign(1, ch);
        } else {
            chunk.push_back(ch);
        }
    }
    if (!chunk.empty()) {
        outLines.push_back(std::move(chunk));
    }
}

std::vector<std::wstring> WrapTextToWidth(const std::wstring& text, int maxW) {
    std::vector<std::wstring> lines;
    if (text.empty()) return lines;
    if (maxW <= 12) {
        lines.push_back(text);
        return lines;
    }

    const std::vector<std::wstring> tokens = TokenizeForWrap(text);
    std::wstring curLine;
    for (const std::wstring& tok : tokens) {
        const bool needSpace = !curLine.empty() && curLine.back() != L'-';
        std::wstring candidate = curLine;
        if (needSpace) candidate.push_back(L' ');
        candidate += tok;

        if (MeasureWidth(candidate) <= maxW) {
            curLine = std::move(candidate);
            continue;
        }

        if (!curLine.empty()) {
            lines.push_back(std::move(curLine));
            curLine.clear();
        }

        if (MeasureWidth(tok) <= maxW) {
            curLine = tok;
        } else {
            AppendForcedBreak(tok, maxW, lines);
        }
    }
    if (!curLine.empty()) {
        lines.push_back(std::move(curLine));
    }
    return lines;
}

bool TryMapRunwayBuffSlot(uint8_t* textWnd, int32_t& outWid, int& outIndex) {
    if (!gf::IsValidPtr(textWnd)) return false;
    const uint8_t* prop = *reinterpret_cast<const uint8_t* const*>(textWnd + 0x08);
    if (!gf::IsValidPtr(prop)) return false;

    const int32_t wid = *reinterpret_cast<const int32_t*>(prop + 0x04);
    if (wid < 50020 || wid > 54023) return false;

    const int rel  = wid - 50000;
    const int cat  = rel / 1000;
    const int slot = rel % 1000;
    if (cat < 0 || cat >= kNumCategories || slot < 20 || slot > 23) return false;

    uint8_t* starWnd  = gf::GetUISingleton(gf::addr::g_pStarAvenueWnd);
    uint8_t* starRoot = gf::GetBaseWndRoot(starWnd);
    if (!starRoot) return false;
    if (gf::GetChildWnd(starRoot, wid) != textWnd) return false;

    outWid   = wid;
    outIndex = cat * kSlotsPerCat + (slot - 20);
    return true;
}

void __fastcall HookedTextSetText(uint8_t* self, void* /*edx*/, const char* text, uint32_t color, uint32_t unk) {
    int32_t wid = 0;
    int     idx = -1;
    if (TryMapRunwayBuffSlot(self, wid, idx) && idx >= 0 && idx < kTotalSlots) {
        std::wstring wtext = Cp1252ToWide(text);
        {
            std::lock_guard<std::mutex> lock(g_mutex);
            auto& entry = g_entries[static_cast<size_t>(idx)];
            entry.windowId    = wid;
            entry.text        = std::move(wtext);
            entry.color       = 0xFF000000u | (color & 0x00FFFFFFu);
            entry.cachedWidth = -1;
            entry.wrappedLines.clear();
        }
        // Clear native single-line string so it cannot overflow; keep [self+0x1C] enchant ID tooltip intact.
        g_origTextSetText(self, "", color, unk);
        return;
    }

    g_origTextSetText(self, text, color, unk);
}

} // namespace

bool RunwayWrapFeature::InstallHooks() {
    const bool ok = hook::Install(g_hkTextSetText,
                                  reinterpret_cast<void*>(gf::addr::fnTextSetText),
                                  reinterpret_cast<void*>(HookedTextSetText),
                                  reinterpret_cast<void**>(&g_origTextSetText));
    celog::Write("RunwayWrapFeature::InstallHooks=%d", ok ? 1 : 0);
    return ok;
}

void RunwayWrapFeature::RemoveHooks() {
    hook::Remove(g_hkTextSetText);
}

void RunwayWrapFeature::Shutdown() {
    std::lock_guard<std::mutex> lock(g_mutex);
    for (auto& e : g_entries) {
        e = {};
    }
}

void RunwayWrapFeature::OnRender(IDirect3DDevice9* dev) {
    if (!dev || gf::IsLoadingScreenActive()) return;

    uint8_t* starWnd  = gf::GetUISingleton(gf::addr::g_pStarAvenueWnd);
    uint8_t* starRoot = gf::GetBaseWndRoot(starWnd);
    if (!starRoot || !gf::IsBaseWndVisible(starRoot)) return;

    gf::RectI32 winRect{};
    if (!gf::GetBaseWndRect(starRoot, winRect)) return;

    std::vector<gf::RectI32> clips;
    InventoryLockFeature::CollectVisibleWindowClips(starRoot, winRect, clips);
    if (clips.empty()) return;

    struct DrawItem {
        gf::RectI32               rect;
        uint32_t                  color = 0xFFFFFFFFu;
        std::vector<std::wstring> lines;
    };
    std::vector<DrawItem> drawItems;
    drawItems.reserve(10);

    {
        std::lock_guard<std::mutex> lock(g_mutex);
        for (auto& entry : g_entries) {
            if (entry.windowId == 0 || entry.text.empty()) continue;

            uint8_t* labelWnd = gf::GetChildWnd(starRoot, entry.windowId);
            if (!labelWnd || !gf::IsBaseWndVisible(labelWnd)) continue;

            gf::RectI32 rc{};
            if (!gf::GetBaseWndRect(labelWnd, rc)) continue;

            const int maxW = rc.width() - 2;
            if (entry.cachedWidth != maxW) {
                entry.wrappedLines = WrapTextToWidth(entry.text, maxW);
                entry.cachedWidth  = maxW;
            }
            if (entry.wrappedLines.empty()) continue;

            drawItems.push_back({rc, entry.color, entry.wrappedLines});
        }
    }

    if (drawItems.empty()) return;

    int vpW = 1024;
    int vpH = 768;
    dx9::GetViewportSize(vpW, vpH);

    dev->SetRenderState(D3DRS_SCISSORTESTENABLE, TRUE);
    for (const auto& clip : clips) {
        RECT sc{};
        sc.left   = (std::max)(0, static_cast<int>(clip.left));
        sc.top    = (std::max)(0, static_cast<int>(clip.top));
        sc.right  = (std::min)(vpW, static_cast<int>(clip.right));
        sc.bottom = (std::min)(vpH, static_cast<int>(clip.bottom));
        if (sc.right <= sc.left || sc.bottom <= sc.top) continue;
        dev->SetScissorRect(&sc);

        for (const auto& item : drawItems) {
            const int totalH = static_cast<int>(item.lines.size()) * kLineStepPx;
            int y = item.rect.top + (std::max)(0, (item.rect.height() - totalH) / 2);
            const float x = static_cast<float>(item.rect.left + 1);

            for (const auto& line : item.lines) {
                ui::Renderer::DrawOutlinedTextLabel(dev, line.c_str(), x, static_cast<float>(y),
                                                    item.color, 0xE8000000u, false);
                y += kLineStepPx;
            }
        }
    }
    dev->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);
}

} // namespace feat
