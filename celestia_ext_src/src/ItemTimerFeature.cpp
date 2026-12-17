#include "ItemTimerFeature.hpp"
#include "D3D9Hook.hpp"
#include "GameStructs.hpp"
#include "HookEngine.hpp"
#include "Logger.hpp"
#include "UIRenderer.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace feat {
namespace {

constexpr int      kNumRows              = 5;
constexpr int      kNumCols              = 5;
constexpr int      kMenuBarSlots         = 36; // Menu.xml (WindowID 0x06): 2001..2036 (1..=, C1..=, A1..=)
constexpr int      kMenuBtnBaseId        = 2001;
constexpr int      kExtraBarSlots        = 24; // ShortcutBar.xml (WindowID 0xF4): 40000..40023
constexpr int      kExtraBtnBaseId       = 40000;
constexpr int      kNumShortcutSlots     = kMenuBarSlots + kExtraBarSlots; // 60 total hotbar slots
constexpr uint32_t kDefaultIntervalSec   = 60u;     // 00:01 (1 min)
constexpr uint32_t kMinIntervalSec       = 60u;     // 00:01
constexpr uint32_t kMaxIntervalSec       = (99u * 60u + 59u) * 60u; // 99:59
constexpr uint32_t kRetryDelayMs         = 2000u;
constexpr uint32_t kGlobalUseThrottleMs  = 350u;
constexpr uint32_t kBaseVerifyWaitMs     = 1600u;
constexpr size_t   kMaxIntervalChars     = 5;       // HH:MM

constexpr int32_t  kWndWidth             = 449;
constexpr int32_t  kWndHeight            = 331;
constexpr int32_t  kTitleBarHeight       = 24;
constexpr int32_t  kSlotSize             = 34;
constexpr int32_t  kSlotGap              = 4;
constexpr int32_t  kRowHeight            = 40;
constexpr int32_t  kHelpWidth            = 324;
constexpr int32_t  kHelpHeight           = 208;

struct TimerSlot {
    uint32_t itemId = 0;
};

struct TimerRow {
    bool                             enabled   = false;
    uint32_t                         intervalSec = kDefaultIntervalSec;
    std::array<TimerSlot, kNumCols>  slots{};
    std::wstring                     editText  = L"00:01";
    size_t                           caretPos  = 5;

    // Runtime scheduler state (not persisted)
    uint32_t                         nextTryTick        = 0;
    int                              nextCol            = 0;
    bool                             sequenceActive     = false;
    bool                             retrying           = false;
    bool                             pendingVerify      = false;
    int                              pendingCol         = 0;
    uint32_t                         pendingItemId      = 0;
    int                              pendingCountBefore = 0;
    uint32_t                         pendingCdBefore    = 0;
    uint32_t                         pendingUntilTick   = 0;
};

struct WindowLayout {
    bool                      visible     = false;
    bool                      helpVisible = false;
    gf::RectI32               wndRect{};
    gf::RectI32               titleBarRect{};
    gf::RectI32               helpBtnRect{};
    gf::RectI32               closeBtnRect{};
    gf::RectI32               chevronTrackRect{};
    gf::RectI32               resetBtnRect{};
    gf::RectI32               footerCloseBtnRect{};
    gf::RectI32               helpRect{};
    gf::RectI32               helpCloseBtnRect{};
    std::vector<gf::RectI32>  hitOccluders{};
    std::vector<gf::RectI32>  renderVisibleClips{};
    std::vector<gf::RectI32>  helpVisibleClips{};

    struct RowLayout {
        gf::RectI32                        rowRect{};
        gf::RectI32                        checkHitRect{};
        gf::RectI32                        checkDrawRect{};
        gf::RectI32                        inputRect{};
        std::array<gf::RectI32, kNumCols>  slotRects{};
    };
    std::array<RowLayout, kNumRows> rows{};
};

struct SpellSlotLayout {
    bool                        visible = false;
    gf::RectI32                 iconRect{};
    gf::RectI32                 labelRect{};
    gf::RectI32                 cardRect{};
    std::vector<gf::RectI32>    visibleClips{};
    std::vector<gf::RectI32>    occluders{};
};

struct ShortcutSlotView {
    bool                     visible = false;
    gf::RectI32              rect{};
    std::vector<gf::RectI32> visibleClips{};
    std::vector<gf::RectI32> occluders{};
};

struct HoveredTooltipInfo {
    bool         active      = false;
    bool         simpleStyle = false;
    int32_t      cursorX     = 0;
    int32_t      cursorY     = 0;
    gf::RectI32  anchor{};
    std::wstring line1;
    std::wstring line2;
    std::wstring line3;
};

struct NativeUiTex {
    IDirect3DTexture9* tex       = nullptr;
    float              w         = 0.0f;
    float              h         = 0.0f;
    bool               attempted = false;
};

using ExecuteShortcutFn = void (__thiscall*)(void* wnd, int btnId);

hook::InlineHook   g_hkMenuExecute{};
ExecuteShortcutFn  g_origMenuExecute = nullptr;
hook::InlineHook   g_hkShortcutExecute{};
ExecuteShortcutFn  g_origShortcutExecute = nullptr;

std::mutex                                         g_mutex;
std::string                                        g_currentChar;
std::string                                        g_storagePath;
bool                                               g_wndOpen        = false;
bool                                               g_helpOpen       = false;
int32_t                                            g_wndX           = -1;
int32_t                                            g_wndY           = -1;
bool                                               g_draggingWnd    = false;
int32_t                                            g_dragOffsetX    = 0;
int32_t                                            g_dragOffsetY    = 0;
int                                                g_focusedRow     = -1;
bool                                               g_swallowLUp     = false;
bool                                               g_swallowRUp     = false;
bool                                               g_helpBtnPressed = false;
bool                                               g_helpClosePressed = false;
bool                                               g_closePressed   = false;
bool                                               g_resetPressed   = false;
bool                                               g_fClosePressed  = false;
uint32_t                                           g_lastTickCheck  = 0;
uint32_t                                           g_lastAnyUseTick = 0;

// Hotbar / skill-carry state
std::array<bool, kNumShortcutSlots>                g_shortcutSlots{};
std::array<ShortcutSlotView, kNumShortcutSlots>    g_shortcutViews{};
bool                                               g_carryingSkillIcon    = false;
int                                                g_carryOriginShortcut  = -1;
int32_t                                            g_carryStartX          = 0;
int32_t                                            g_carryStartY          = 0;
uint32_t                                           g_lastRmbHotbarTick    = 0;
uint32_t                                           g_suppressLmbUntilTick = 0;
uint32_t                                           g_suppressRmbUntilTick = 0;

// Z-order tracking relative to native g_uiWindowVec
std::vector<const uint8_t*>                        g_aboveRoots;
std::vector<const uint8_t*>                        g_lastVecSnapshot;

std::array<TimerRow, kNumRows>                     g_rows{};
WindowLayout                                       g_wndLayout{};
SpellSlotLayout                                    g_spellLayout{};

std::unordered_map<uint32_t, IDirect3DTexture9*>   g_iconTexCache;
std::unordered_map<uint32_t, std::wstring>         g_itemNameCache;
NativeUiTex                                        g_texMain{};
NativeUiTex                                        g_texUiObj06{};
NativeUiTex                                        g_texDetailTip{};

// ---------------------------------------------------------------------------
// Path / String / Helpers
// ---------------------------------------------------------------------------
std::string GetExeDir() {
    char buf[MAX_PATH]{};
    const DWORD len = GetModuleFileNameA(nullptr, buf, MAX_PATH);
    if (len == 0 || len >= MAX_PATH) return ".";
    std::string s(buf, len);
    const size_t pos = s.find_last_of("\\/");
    return (pos != std::string::npos) ? s.substr(0, pos) : ".";
}

std::string SanitizeCharName(const char* name) {
    std::string out;
    if (!name) return out;
    for (const unsigned char* p = reinterpret_cast<const unsigned char*>(name); *p; ++p) {
        const unsigned char c = *p;
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
            (c >= '0' && c <= '9') || c == '-' || c == '_') {
            out.push_back(static_cast<char>(c));
        } else {
            char hex[4]{};
            std::snprintf(hex, sizeof(hex), "_%02X", static_cast<unsigned int>(c));
            out += hex;
        }
    }
    return out;
}

std::string BuildStoragePath(const char* charName) {
    const std::string dir = GetExeDir() + "\\UserSetting";
    CreateDirectoryA(dir.c_str(), nullptr);
    return dir + "\\ItemTimers_" + SanitizeCharName(charName) + ".ini";
}

uint32_t ParseIntervalText(const std::wstring& s) {
    if (s.empty()) return kMinIntervalSec;

    const size_t colon = s.find(L':');
    uint64_t hours = 0;
    uint64_t mins  = 0;
    if (colon != std::wstring::npos) {
        for (size_t i = 0; i < colon; ++i) {
            if (s[i] >= L'0' && s[i] <= L'9') {
                hours = hours * 10u + static_cast<uint64_t>(s[i] - L'0');
            }
        }
        for (size_t i = colon + 1; i < s.size(); ++i) {
            if (s[i] >= L'0' && s[i] <= L'9') {
                mins = mins * 10u + static_cast<uint64_t>(s[i] - L'0');
            }
        }
    } else {
        std::wstring digits;
        for (wchar_t ch : s) {
            if (ch >= L'0' && ch <= L'9') digits.push_back(ch);
        }
        if (digits.empty()) return kMinIntervalSec;
        if (digits.size() <= 2) {
            mins = std::stoull(digits);
        } else {
            const size_t split = digits.size() - 2;
            hours = std::stoull(digits.substr(0, split));
            mins  = std::stoull(digits.substr(split));
        }
    }

    uint64_t totalMin = hours * 60u + mins;
    if (totalMin < 1u) totalMin = 1u;
    const uint64_t maxMin = kMaxIntervalSec / 60u;
    if (totalMin > maxMin) totalMin = maxMin;
    return static_cast<uint32_t>(totalMin * 60u);
}

std::wstring FormatSecondsText(uint32_t sec) {
    uint32_t totalMin = (sec + 30u) / 60u;
    if (totalMin < 1u) totalMin = 1u;
    const uint32_t maxMin = kMaxIntervalSec / 60u;
    if (totalMin > maxMin) totalMin = maxMin;

    const uint32_t hh = totalMin / 60u;
    const uint32_t mm = totalMin % 60u;
    wchar_t buf[16]{};
    std::swprintf(buf, sizeof(buf) / sizeof(wchar_t), L"%02u:%02u",
                  static_cast<unsigned>(hh), static_cast<unsigned>(mm));
    return std::wstring(buf);
}

std::wstring FormatRemainingTime(uint32_t remainMs) {
    const uint32_t sec = (remainMs + 999u) / 1000u;
    wchar_t buf[32]{};
    if (sec >= 3600u) {
        const uint32_t h = sec / 3600u;
        const uint32_t m = (sec % 3600u) / 60u;
        std::swprintf(buf, sizeof(buf) / sizeof(wchar_t), L"%uh %02um",
                      static_cast<unsigned>(h), static_cast<unsigned>(m));
    } else if (sec >= 60u) {
        const uint32_t m = sec / 60u;
        const uint32_t s = sec % 60u;
        std::swprintf(buf, sizeof(buf) / sizeof(wchar_t), L"%um %02us",
                      static_cast<unsigned>(m), static_cast<unsigned>(s));
    } else {
        std::swprintf(buf, sizeof(buf) / sizeof(wchar_t), L"%us", static_cast<unsigned>(sec));
    }
    return std::wstring(buf);
}

bool HasAnyConfiguredItem(const TimerRow& row) {
    for (const auto& s : row.slots) {
        if (s.itemId != 0) return true;
    }
    return false;
}

bool IsAnyTimerRunningLocked() {
    for (const auto& r : g_rows) {
        if (r.enabled && HasAnyConfiguredItem(r)) return true;
    }
    return false;
}

void ResetRowRuntime(TimerRow& r, uint32_t now) {
    r.nextTryTick        = now;
    r.nextCol            = 0;
    r.sequenceActive     = false;
    r.retrying           = false;
    r.pendingVerify      = false;
    r.pendingCol         = 0;
    r.pendingItemId      = 0;
    r.pendingCountBefore = 0;
    r.pendingCdBefore    = 0;
    r.pendingUntilTick   = 0;
}

void ResetAllRowRuntimesLocked(uint32_t now) {
    for (auto& r : g_rows) {
        ResetRowRuntime(r, now);
    }
}

void ResetAllStateLocked() {
    g_helpOpen            = false;
    g_wndX                = -1;
    g_wndY                = -1;
    g_focusedRow          = -1;
    g_draggingWnd         = false;
    g_carryingSkillIcon   = false;
    g_carryOriginShortcut = -1;
    g_shortcutSlots.fill(false);
    g_aboveRoots.clear();
    g_lastVecSnapshot.clear();
    for (int i = 0; i < kNumRows; ++i) {
        g_rows[i]             = TimerRow{};
        g_rows[i].intervalSec = kDefaultIntervalSec;
        g_rows[i].editText    = FormatSecondsText(kDefaultIntervalSec);
        g_rows[i].caretPos    = g_rows[i].editText.size();
    }
}

void LoadFromFileLocked(const std::string& path) {
    ResetAllStateLocked();
    FILE* f = std::fopen(path.c_str(), "r");
    if (!f) return;

    const DWORD now = GetTickCount();
    char line[256]{};
    while (std::fgets(line, sizeof(line), f)) {
        if (line[0] == '#' || line[0] == ';' || line[0] == '\r' || line[0] == '\n') continue;

        int ix = 0, iy = 0;
        if (std::sscanf(line, "pos=%d,%d", &ix, &iy) == 2) {
            g_wndX = ix;
            g_wndY = iy;
            continue;
        }
        if (std::strncmp(line, "shortcuts=", 10) == 0) {
            const char* p = line + 10;
            while (*p) {
                while (*p == ',' || *p == ' ' || *p == '\t') ++p;
                if (*p == '\0' || *p == '\r' || *p == '\n') break;
                char* endPtr = nullptr;
                const long idx = std::strtol(p, &endPtr, 10);
                if (endPtr == p) break;
                if (idx >= 0 && idx < kNumShortcutSlots) {
                    g_shortcutSlots[static_cast<size_t>(idx)] = true;
                }
                p = endPtr;
            }
            continue;
        }

        unsigned int rowIdx = 0;
        unsigned int rowOn  = 0;
        unsigned int sec    = kDefaultIntervalSec;
        unsigned int id0 = 0, id1 = 0, id2 = 0, id3 = 0, id4 = 0;
        if (std::sscanf(line, "row%u=%u,%u,%u,%u,%u,%u,%u",
                        &rowIdx, &rowOn, &sec, &id0, &id1, &id2, &id3, &id4) == 8) {
            if (rowIdx < static_cast<unsigned int>(kNumRows)) {
                auto& r = g_rows[rowIdx];
                r.enabled          = (rowOn != 0);
                r.intervalSec      = (std::max)(kMinIntervalSec, (std::min)(kMaxIntervalSec, sec));
                r.editText         = FormatSecondsText(r.intervalSec);
                r.caretPos         = r.editText.size();
                r.slots[0].itemId  = id0;
                r.slots[1].itemId  = id1;
                r.slots[2].itemId  = id2;
                r.slots[3].itemId  = id3;
                r.slots[4].itemId  = id4;
                r.nextTryTick      = now + r.intervalSec * 1000u;
                r.nextCol          = 0;
                r.sequenceActive   = false;
            }
        }
    }
    std::fclose(f);
}

void SaveToFileLocked() {
    if (g_storagePath.empty()) return;
    const std::string tmpPath = g_storagePath + ".tmp";
    FILE* f = std::fopen(tmpPath.c_str(), "w");
    if (!f) return;

    std::fputs("# CelestiaExt Item Timer Auto-Use Config\n", f);
    if (g_wndX >= 0 && g_wndY >= 0) {
        std::fprintf(f, "pos=%d,%d\n", static_cast<int>(g_wndX), static_cast<int>(g_wndY));
    }
    std::fputs("shortcuts=", f);
    bool firstSc = true;
    for (int i = 0; i < kNumShortcutSlots; ++i) {
        if (!g_shortcutSlots[static_cast<size_t>(i)]) continue;
        std::fprintf(f, "%s%d", firstSc ? "" : ",", i);
        firstSc = false;
    }
    std::fputc('\n', f);

    for (int i = 0; i < kNumRows; ++i) {
        const auto& r = g_rows[i];
        std::fprintf(f, "row%d=%u,%u,%u,%u,%u,%u,%u\n",
                     i,
                     r.enabled ? 1u : 0u,
                     static_cast<unsigned>(r.intervalSec),
                     static_cast<unsigned>(r.slots[0].itemId),
                     static_cast<unsigned>(r.slots[1].itemId),
                     static_cast<unsigned>(r.slots[2].itemId),
                     static_cast<unsigned>(r.slots[3].itemId),
                     static_cast<unsigned>(r.slots[4].itemId));
    }
    std::fclose(f);
    MoveFileExA(tmpPath.c_str(), g_storagePath.c_str(), MOVEFILE_REPLACE_EXISTING);
}

bool EnsureLoadedForCurrentCharLocked() {
    const char* charName = gf::GetLocalPlayerName();
    if (!charName) {
        if (!g_currentChar.empty()) {
            g_currentChar.clear();
            g_storagePath.clear();
            g_wndOpen = false;
            ResetAllStateLocked();
        }
        return false;
    }
    if (g_currentChar != charName) {
        g_currentChar = charName;
        g_storagePath = BuildStoragePath(charName);
        LoadFromFileLocked(g_storagePath);
    }
    return true;
}

const std::wstring& GetItemDisplayName(uint32_t itemId) {
    static const std::wstring kUnknown = L"Item";
    if (itemId == 0) return kUnknown;

    auto it = g_itemNameCache.find(itemId);
    if (it != g_itemNameCache.end()) return it->second;

    std::wstring name;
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
            name.resize(static_cast<size_t>(needed), L'\0');
            int written = MultiByteToWideChar(1252, 0, rawPtr, static_cast<int>(rawLen), &name[0], needed);
            if (written <= 0) {
                MultiByteToWideChar(CP_ACP, 0, rawPtr, static_cast<int>(rawLen), &name[0], needed);
            }
        }
    }
    if (name.empty()) {
        wchar_t buf[32]{};
        std::swprintf(buf, sizeof(buf) / sizeof(wchar_t), L"Item #%u", static_cast<unsigned>(itemId));
        name = buf;
    }
    if (g_itemNameCache.size() > 2048) g_itemNameCache.clear();
    return g_itemNameCache.emplace(itemId, std::move(name)).first->second;
}

IDirect3DTexture9* GetItemIconTexture(uint32_t itemId) {
    if (itemId == 0) return nullptr;
    auto it = g_iconTexCache.find(itemId);
    if (it != g_iconTexCache.end()) {
        return it->second;
    }
    auto* tex = static_cast<IDirect3DTexture9*>(gf::ResolveItemIconD3D9Texture(itemId));
    if (tex) {
        if (g_iconTexCache.size() > 512) g_iconTexCache.clear();
        g_iconTexCache[itemId] = tex;
    }
    return tex;
}

const NativeUiTex& GetNativeUiTex(NativeUiTex& cache, const char* ddsName) {
    if (!cache.tex && !cache.attempted) {
        cache.attempted = true;
        auto* tex = static_cast<IDirect3DTexture9*>(gf::ResolveUITexture(ddsName));
        if (tex) {
            D3DSURFACE_DESC desc{};
            if (SUCCEEDED(tex->GetLevelDesc(0, &desc)) && desc.Width > 0 && desc.Height > 0) {
                cache.tex = tex;
                cache.w   = static_cast<float>(desc.Width);
                cache.h   = static_cast<float>(desc.Height);
            }
        }
    }
    return cache;
}

// ---------------------------------------------------------------------------
// Geometry / Z-Order / Occlusion
// ---------------------------------------------------------------------------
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

bool IsPointInRects(const std::vector<gf::RectI32>& rects, int32_t x, int32_t y) {
    for (const auto& r : rects) {
        if (r.contains(x, y)) return true;
    }
    return false;
}

bool ContainsPtr(const std::vector<const uint8_t*>& v, const uint8_t* p) {
    return std::find(v.begin(), v.end(), p) != v.end();
}

void PushUniquePtr(std::vector<const uint8_t*>& v, const uint8_t* p) {
    if (gf::IsValidPtr(p) && !ContainsPtr(v, p)) {
        v.push_back(p);
    }
}

bool IsFullscreenWindow(const uint8_t* root) {
    gf::RectI32 rootRect{};
    int vpW = 0, vpH = 0;
    dx9::GetViewportSize(vpW, vpH);
    if (vpW > 0 && vpH > 0 && gf::GetBaseWndRect(root, rootRect)) {
        return rootRect.width() > (vpW * 85) / 100 && rootRect.height() > (vpH * 85) / 100;
    }
    return false;
}

void CollectVisibleRectsRecursive(const uint8_t* wnd, std::vector<gf::RectI32>& out, int depth = 0) {
    if (!gf::IsValidPtr(wnd) || depth > 20) return;
    if (!gf::IsBaseWndVisible(wnd)) return;

    gf::RectI32 r{};
    if (gf::GetBaseWndRect(wnd, r)) {
        const int32_t w = r.width();
        const int32_t h = r.height();
        if (w >= 4 && h >= 4 && w <= 4096 && h <= 4096) {
            out.push_back(r);
        }
    }
    uint8_t* const* chBegin = nullptr;
    uint8_t* const* chEnd   = nullptr;
    if (!gf::GetBaseWndChildren(wnd, chBegin, chEnd)) return;
    for (uint8_t* const* it = chBegin; it < chEnd; ++it) {
        CollectVisibleRectsRecursive(*it, out, depth + 1);
    }
}

void AddOccludingWindowRoot(const uint8_t* wnd, const uint8_t* targetRoot,
                            const uint8_t* desktopRoot, std::vector<gf::RectI32>& out) {
    if (!gf::IsValidPtr(wnd) || wnd == targetRoot || wnd == desktopRoot) return;
    if (!gf::IsBaseWndVisible(wnd)) return;
    if (IsFullscreenWindow(wnd)) return;
    CollectVisibleRectsRecursive(wnd, out);
}

std::vector<const uint8_t*> GetVisibleMainWindowRoots() {
    std::vector<const uint8_t*> roots;
    const uint8_t* desktopRoot = *reinterpret_cast<const uint8_t* const*>(gf::addr::g_pRootWnd);
    auto* const* vecBegin = *reinterpret_cast<uint8_t* const* const*>(gf::addr::g_uiWindowVecBegin);
    auto* const* vecEnd   = *reinterpret_cast<uint8_t* const* const*>(gf::addr::g_uiWindowVecEnd);
    if (!gf::IsValidPtr(vecBegin) || !gf::IsValidPtr(vecEnd) || vecEnd < vecBegin) return roots;
    const std::ptrdiff_t count = vecEnd - vecBegin;
    if (count <= 0 || count > 512) return roots;

    for (std::ptrdiff_t i = 0; i < count; ++i) {
        uint8_t* win = vecBegin[i];
        if (!gf::IsValidPtr(win) || gf::IsPermanentHudDialog(win)) continue;
        uint8_t* root = gf::GetBaseWndRoot(win);
        if (!gf::IsValidPtr(root) || root == desktopRoot) continue;
        if (!gf::IsBaseWndVisible(root) || IsFullscreenWindow(root)) continue;
        gf::RectI32 r{};
        if (gf::GetBaseWndRect(root, r) && r.width() > 620 && r.height() < 180) continue;
        roots.push_back(root);
    }
    return roots;
}

void BringTimerWndToFrontLocked() {
    g_aboveRoots.clear();
    g_lastVecSnapshot = GetVisibleMainWindowRoots();
}

void UpdateWindowZOrderLocked() {
    const std::vector<const uint8_t*> cur = GetVisibleMainWindowRoots();

    if (!g_wndOpen) {
        g_aboveRoots.clear();
        g_lastVecSnapshot = cur;
        return;
    }

    // Drop any windows from g_aboveRoots that were closed/hidden.
    for (auto it = g_aboveRoots.begin(); it != g_aboveRoots.end();) {
        if (!ContainsPtr(cur, *it)) {
            it = g_aboveRoots.erase(it);
        } else {
            ++it;
        }
    }

    // Any newly opened visible floating dialog, or dialog explicitly promoted above prevTop, rises above us.
    const uint8_t* prevTop = g_lastVecSnapshot.empty() ? nullptr : g_lastVecSnapshot.back();
    for (const uint8_t* r : cur) {
        if (!ContainsPtr(g_lastVecSnapshot, r)) {
            PushUniquePtr(g_aboveRoots, r);
        }
    }
    if (!cur.empty() && prevTop != nullptr && cur.back() != prevTop && ContainsPtr(cur, prevTop)) {
        // Every window from old prevTop's new position + 1 up to cur.back() moved above prevTop.
        bool seenPrevTop = false;
        for (const uint8_t* r : cur) {
            if (seenPrevTop) {
                PushUniquePtr(g_aboveRoots, r);
            } else if (r == prevTop) {
                seenPrevTop = true;
            }
        }
        PushUniquePtr(g_aboveRoots, cur.back());
    }

    g_lastVecSnapshot = cur;
}

void PromoteClickedNativeWindowAboveTimerLocked(int32_t mx, int32_t my) {
    const std::vector<const uint8_t*> cur = GetVisibleMainWindowRoots();
    for (auto it = cur.rbegin(); it != cur.rend(); ++it) {
        std::vector<gf::RectI32> rects;
        CollectVisibleRectsRecursive(*it, rects);
        if (IsPointInRects(rects, mx, my)) {
            PushUniquePtr(g_aboveRoots, *it);
            return;
        }
    }
}

void CollectSystemOverlayOccluders(const uint8_t* skipRoot, bool includeDragIcon, std::vector<gf::RectI32>& out) {
    const uint8_t* desktopRoot = *reinterpret_cast<const uint8_t* const*>(gf::addr::g_pRootWnd);

    auto* const* ovBegin = *reinterpret_cast<uint8_t* const* const*>(gf::addr::g_uiOverlayVecBegin);
    auto* const* ovEnd   = *reinterpret_cast<uint8_t* const* const*>(gf::addr::g_uiOverlayVecEnd);
    if (gf::IsValidPtr(ovBegin) && gf::IsValidPtr(ovEnd) && ovEnd >= ovBegin) {
        const std::ptrdiff_t count = ovEnd - ovBegin;
        if (count > 0 && count <= 256) {
            for (std::ptrdiff_t i = 0; i < count; ++i) {
                uint8_t* win = ovBegin[i];
                if (!gf::IsValidPtr(win) || gf::IsPermanentHudDialog(win)) continue;
                AddOccludingWindowRoot(gf::GetBaseWndRoot(win), skipRoot, desktopRoot, out);
            }
        }
    }

    const uint8_t* topWnd = *reinterpret_cast<const uint8_t* const*>(gf::addr::g_pTopWnd);
    if (gf::IsValidPtr(topWnd)) {
        AddOccludingWindowRoot(topWnd, skipRoot, desktopRoot, out);
    }

    uint8_t* richTip = *reinterpret_cast<uint8_t* const*>(gf::addr::g_pItemTooltipWnd);
    if (gf::IsValidPtr(richTip)) {
        AddOccludingWindowRoot(gf::GetBaseWndRoot(richTip), skipRoot, desktopRoot, out);
        AddOccludingWindowRoot(*reinterpret_cast<uint8_t* const*>(richTip + 0xA8), skipRoot, desktopRoot, out);
    }
    uint8_t* simpleTip = *reinterpret_cast<uint8_t* const*>(gf::addr::g_pSimpleTooltipWnd);
    if (gf::IsValidPtr(simpleTip)) {
        AddOccludingWindowRoot(gf::GetBaseWndRoot(simpleTip), skipRoot, desktopRoot, out);
    }

    if (includeDragIcon) {
        uint8_t* dragMgr = *reinterpret_cast<uint8_t* const*>(gf::addr::g_pDragMgr);
        if (gf::IsValidPtr(dragMgr) && *reinterpret_cast<const uint8_t*>(dragMgr + 0x04) != 0) {
            AddOccludingWindowRoot(*reinterpret_cast<uint8_t* const*>(dragMgr + 0x0C), skipRoot, desktopRoot, out);
        }
    }
}

void CollectOccludingRectsAboveWnd(const uint8_t* targetRoot, const gf::RectI32* extraTimerRect,
                                     std::vector<gf::RectI32>& out) {
    out.clear();
    if (!gf::IsValidPtr(targetRoot)) return;

    const uint8_t* desktopRoot = *reinterpret_cast<const uint8_t* const*>(gf::addr::g_pRootWnd);
    auto* const* vecBegin = *reinterpret_cast<uint8_t* const* const*>(gf::addr::g_uiWindowVecBegin);
    auto* const* vecEnd   = *reinterpret_cast<uint8_t* const* const*>(gf::addr::g_uiWindowVecEnd);
    if (gf::IsValidPtr(vecBegin) && gf::IsValidPtr(vecEnd) && vecEnd >= vecBegin) {
        const std::ptrdiff_t count = vecEnd - vecBegin;
        if (count > 0 && count <= 512) {
            std::ptrdiff_t selfIdx = -1;
            for (std::ptrdiff_t i = 0; i < count; ++i) {
                uint8_t* win = vecBegin[i];
                if (gf::IsValidPtr(win) && gf::GetBaseWndRoot(win) == targetRoot) {
                    selfIdx = i;
                    break;
                }
            }
            if (selfIdx >= 0) {
                for (std::ptrdiff_t i = selfIdx + 1; i < count; ++i) {
                    uint8_t* win = vecBegin[i];
                    if (!gf::IsValidPtr(win) || gf::IsPermanentHudDialog(win)) continue;
                    AddOccludingWindowRoot(gf::GetBaseWndRoot(win), targetRoot, desktopRoot, out);
                }
            }
        }
    }

    CollectSystemOverlayOccluders(targetRoot, true, out);

    if (extraTimerRect) {
        out.push_back(*extraTimerRect);
    }
}

SpellSlotLayout ComputeSpellSlotLayout(const WindowLayout& timerWnd) {
    SpellSlotLayout out{};
    uint8_t* spellWnd = gf::GetSpellNormalWnd();
    if (!spellWnd) return out;
    if (gf::GetSpellNormalPage(spellWnd) != 1) return out; // Page 2/2

    uint8_t* root = gf::GetBaseWndRoot(spellWnd);
    if (!root || !gf::IsBaseWndVisible(root)) return out;

    uint8_t* iconWnd  = gf::GetChildWnd(root, 5008);
    uint8_t* labelWnd = gf::GetChildWnd(root, 4008);
    if (!iconWnd) return out;

    gf::RectI32 iconRect{};
    if (!gf::GetBaseWndRect(iconWnd, iconRect)) return out;
    if (iconRect.width() < 16 || iconRect.height() < 16 || iconRect.width() > 64) return out;

    gf::RectI32 labelRect{};
    if (!labelWnd || !gf::GetBaseWndRect(labelWnd, labelRect) || labelRect.width() <= 0) {
        labelRect = { iconRect.right + 6, iconRect.top + 6, iconRect.right + 124, iconRect.bottom - 2 };
    }

    out.visible   = true;
    out.iconRect  = iconRect;
    out.labelRect = labelRect;
    out.cardRect  = {
        iconRect.left - 4,
        iconRect.top - 4,
        (std::max)(labelRect.right + 4, iconRect.right + 130),
        iconRect.bottom + 4
    };

    const gf::RectI32* timerPtr = timerWnd.visible ? &timerWnd.wndRect : nullptr;
    CollectOccludingRectsAboveWnd(root, timerPtr, out.occluders);
    out.visibleClips.push_back(out.cardRect);
    for (const auto& occ : out.occluders) {
        SubtractRectFromList(out.visibleClips, occ);
        if (out.visibleClips.empty()) break;
    }
    return out;
}

struct HotbarSlotMeta {
    int   unifiedIdx = -1;
    int   wndId      = 0;
    int   ctrlId     = 0;
};

HotbarSlotMeta GetHotbarSlotMeta(int unifiedIdx) {
    if (unifiedIdx >= 0 && unifiedIdx < kMenuBarSlots) {
        return { unifiedIdx, gf::timer_addr::kMenuWndId, kMenuBtnBaseId + unifiedIdx };
    }
    if (unifiedIdx >= kMenuBarSlots && unifiedIdx < kNumShortcutSlots) {
        const int sub = unifiedIdx - kMenuBarSlots;
        return { unifiedIdx, gf::timer_addr::kShortcutWndId, kExtraBtnBaseId + sub };
    }
    return {};
}

bool IsFloatingDialogRoot(const uint8_t* wndRoot) {
    // Exclude invisible roots, fullscreen backdrops, and thin horizontal HUD strips (cast/exp/menu bars).
    if (!gf::IsValidPtr(wndRoot) || !gf::IsBaseWndVisible(wndRoot) || IsFullscreenWindow(wndRoot)) {
        return false;
    }
    gf::RectI32 r{};
    if (gf::GetBaseWndRect(wndRoot, r) && r.width() > 620 && r.height() < 180) {
        return false;
    }
    return true;
}

bool IsUiDialogWindowRectCovering(const uint8_t* wndRoot, int32_t x, int32_t y) {
    if (!IsFloatingDialogRoot(wndRoot)) {
        return false;
    }
    std::vector<gf::RectI32> rects;
    CollectVisibleRectsRecursive(wndRoot, rects);
    return IsPointInRects(rects, x, y);
}

void CollectHotbarOccludersAbove(const uint8_t* barRoot, const gf::RectI32* extraTimerRect,
                                 std::vector<gf::RectI32>& out) {
    out.clear();
    if (!gf::IsValidPtr(barRoot)) return;

    const uint8_t* desktopRoot = *reinterpret_cast<const uint8_t* const*>(gf::addr::g_pRootWnd);
    uint8_t* menuWnd = gf::GetGameWnd(gf::timer_addr::kMenuWndId);
    uint8_t* scWnd   = gf::GetGameWnd(gf::timer_addr::kShortcutWndId);
    const uint8_t* menuRoot = menuWnd ? gf::GetBaseWndRoot(menuWnd) : nullptr;
    const uint8_t* scRoot   = scWnd   ? gf::GetBaseWndRoot(scWnd)   : nullptr;

    auto* const* vecBegin = *reinterpret_cast<uint8_t* const* const*>(gf::addr::g_uiWindowVecBegin);
    auto* const* vecEnd   = *reinterpret_cast<uint8_t* const* const*>(gf::addr::g_uiWindowVecEnd);
    if (gf::IsValidPtr(vecBegin) && gf::IsValidPtr(vecEnd) && vecEnd >= vecBegin) {
        const std::ptrdiff_t count = vecEnd - vecBegin;
        if (count > 0 && count <= 512) {
            std::ptrdiff_t selfIdx = -1;
            for (std::ptrdiff_t i = 0; i < count; ++i) {
                uint8_t* win = vecBegin[i];
                if (gf::IsValidPtr(win) && gf::GetBaseWndRoot(win) == barRoot) {
                    selfIdx = i;
                    break;
                }
            }
            if (selfIdx >= 0) {
                for (std::ptrdiff_t i = selfIdx + 1; i < count; ++i) {
                    uint8_t* win = vecBegin[i];
                    if (!gf::IsValidPtr(win) || gf::IsPermanentHudDialog(win)) continue;
                    const uint8_t* wRoot = gf::GetBaseWndRoot(win);
                    if (!wRoot || wRoot == barRoot || wRoot == desktopRoot || wRoot == menuRoot || wRoot == scRoot) {
                        continue;
                    }
                    if (!IsFloatingDialogRoot(wRoot)) continue;
                    std::vector<gf::RectI32> dlgRects;
                    CollectVisibleRectsRecursive(wRoot, dlgRects);
                    gf::RectI32 wr{};
                    if (gf::GetBaseWndRect(wRoot, wr)) {
                        // Trim transparent drop-shadow/empty bottom margins (OptimizeRecommendedEvents 541x437 has 14px empty bottom).
                        const int32_t bottomTrim = (wr.width() == 541 && wr.height() == 437) ? 14 : 2;
                        const int32_t maxBottom  = wr.bottom - bottomTrim;
                        for (auto& dr : dlgRects) {
                            if (dr.bottom > maxBottom) {
                                dr.bottom = maxBottom;
                            }
                        }
                    }
                    for (const auto& dr : dlgRects) {
                        if (dr.width() > 0 && dr.height() > 0) {
                            out.push_back(dr);
                        }
                    }
                }
            }
        }
    }

    CollectSystemOverlayOccluders(barRoot, true, out);
    if (extraTimerRect) {
        out.push_back(*extraTimerRect);
    }
}

void ComputeHotbarSlotRangeLocked(int wndId, int baseCtrlId, int startIdx, int count,
                                  const WindowLayout& timerWnd) {
    uint8_t* barWnd = gf::GetGameWnd(wndId);
    if (!barWnd) return;
    uint8_t* root = gf::GetBaseWndRoot(barWnd);
    if (!root || !gf::IsBaseWndVisible(root)) return;

    std::vector<gf::RectI32> sharedOcc;
    const gf::RectI32* timerPtr = timerWnd.visible ? &timerWnd.wndRect : nullptr;
    CollectHotbarOccludersAbove(root, timerPtr, sharedOcc);

    for (int j = 0; j < count; ++j) {
        const int idx = startIdx + j;
        if (!g_shortcutSlots[static_cast<size_t>(idx)]) continue;
        uint8_t* btn = gf::GetChildWnd(root, baseCtrlId + j);
        if (!btn || !gf::IsBaseWndVisible(btn)) continue;
        gf::RectI32 r{};
        if (!gf::GetBaseWndRect(btn, r)) continue;
        if (r.width() < 16 || r.height() < 16 || r.width() > 64) continue;

        auto& view = g_shortcutViews[static_cast<size_t>(idx)];
        view.visible   = true;
        view.rect      = r;
        view.occluders = sharedOcc;
        view.visibleClips.push_back(r);
        for (const auto& occ : sharedOcc) {
            SubtractRectFromList(view.visibleClips, occ);
            if (view.visibleClips.empty()) break;
        }
    }
}

void ComputeShortcutSlotViewsLocked(const WindowLayout& timerWnd) {
    for (auto& v : g_shortcutViews) v = {};
    ComputeHotbarSlotRangeLocked(gf::timer_addr::kMenuWndId,     kMenuBtnBaseId,  0,             kMenuBarSlots,  timerWnd);
    ComputeHotbarSlotRangeLocked(gf::timer_addr::kShortcutWndId, kExtraBtnBaseId, kMenuBarSlots, kExtraBarSlots, timerWnd);
}

WindowLayout ComputeWindowLayoutLocked(int vpW, int vpH) {
    WindowLayout lo{};
    if (!g_wndOpen || vpW <= 0 || vpH <= 0) return lo;

    if (g_wndX < 0 || g_wndY < 0) {
        g_wndX = (vpW - kWndWidth) / 2;
        g_wndY = (vpH - kWndHeight) / 2;
    }
    g_wndX = (std::max)(4, (std::min)(vpW - kWndWidth - 4, g_wndX));
    g_wndY = (std::max)(4, (std::min)(vpH - kWndHeight - 4, g_wndY));

    const int32_t x = g_wndX;
    const int32_t y = g_wndY;
    lo.visible            = true;
    lo.helpVisible        = g_helpOpen;
    lo.wndRect            = { x, y, x + kWndWidth, y + kWndHeight };
    lo.titleBarRect       = { x, y, x + kWndWidth, y + kTitleBarHeight };
    lo.helpBtnRect        = { x + kWndWidth - 49, y + 4, x + kWndWidth - 33, y + 20 };
    lo.closeBtnRect       = { x + kWndWidth - 30, y + 4, x + kWndWidth - 14, y + 19 };

    const int32_t innerTop = y + 67;
    const int32_t slotsLeft = x + 234;
    for (int r = 0; r < kNumRows; ++r) {
        auto& rl = lo.rows[r];
        const int32_t ry = innerTop + r * kRowHeight;
        rl.rowRect       = { x + 24, ry, x + kWndWidth - 24, ry + kRowHeight - 2 };
        rl.checkDrawRect = { x + 31, ry + 13, x + 43, ry + 25 };
        rl.checkHitRect  = { x + 28, ry + 10, x + 46, ry + 28 };
        rl.inputRect     = { x + 178, ry + 10, x + 226, ry + 28 };

        const int32_t slotTop = ry + (kRowHeight - 2 - kSlotSize) / 2;
        for (int c = 0; c < kNumCols; ++c) {
            const int32_t sx = slotsLeft + c * (kSlotSize + kSlotGap);
            rl.slotRects[c] = { sx, slotTop, sx + kSlotSize, slotTop + kSlotSize };
        }
    }

    const int32_t slotsRight = slotsLeft + kNumCols * kSlotSize + (kNumCols - 1) * kSlotGap;
    lo.chevronTrackRect   = { slotsLeft, innerTop + kNumRows * kRowHeight + 3, slotsRight, innerTop + kNumRows * kRowHeight + 16 };

    const int32_t btnY = y + kWndHeight - 33;
    lo.resetBtnRect       = { x + 242, btnY, x + 330, btnY + 20 };
    lo.footerCloseBtnRect = { x + 338, btnY, x + 426, btnY + 20 };

    if (lo.helpVisible) {
        int32_t hx = x + kWndWidth + 6;
        if (hx + kHelpWidth + 4 > vpW) hx = x - kHelpWidth - 6;
        if (hx < 4) hx = 4;
        int32_t hy = y;
        if (hy + kHelpHeight + 4 > vpH) hy = vpH - kHelpHeight - 4;
        if (hy < 4) hy = 4;
        lo.helpRect         = { hx, hy, hx + kHelpWidth, hy + kHelpHeight };
        lo.helpCloseBtnRect = { hx + kHelpWidth - 22, hy + 6, hx + kHelpWidth - 6, hy + 21 };
    }

    // Build Z-order occluders above our window: promoted native windows + overlays/top/tooltips.
    const uint8_t* desktopRoot = *reinterpret_cast<const uint8_t* const*>(gf::addr::g_pRootWnd);
    for (const uint8_t* root : g_aboveRoots) {
        AddOccludingWindowRoot(root, nullptr, desktopRoot, lo.hitOccluders);
    }
    CollectSystemOverlayOccluders(nullptr, false, lo.hitOccluders);

    std::vector<gf::RectI32> renderOcc = lo.hitOccluders;
    CollectSystemOverlayOccluders(nullptr, true, renderOcc);

    lo.renderVisibleClips.push_back(lo.wndRect);
    for (const auto& occ : renderOcc) {
        SubtractRectFromList(lo.renderVisibleClips, occ);
        if (lo.renderVisibleClips.empty()) break;
    }

    if (lo.helpVisible) {
        lo.helpVisibleClips.push_back(lo.helpRect);
        for (const auto& occ : renderOcc) {
            SubtractRectFromList(lo.helpVisibleClips, occ);
            if (lo.helpVisibleClips.empty()) break;
        }
    }

    return lo;
}

bool IsHelpWndHitAtPoint(const WindowLayout& lo, int32_t x, int32_t y) {
    return lo.visible && lo.helpVisible && lo.helpRect.contains(x, y) && !IsPointInRects(lo.hitOccluders, x, y);
}

bool IsTimerWndHitAtPoint(const WindowLayout& lo, int32_t x, int32_t y) {
    if (!lo.visible || IsPointInRects(lo.hitOccluders, x, y)) return false;
    return lo.wndRect.contains(x, y) || (lo.helpVisible && lo.helpRect.contains(x, y));
}

// ---------------------------------------------------------------------------
// Execution / Retry Engine
// ---------------------------------------------------------------------------
int FindNextAvailableCol(const TimerRow& row, uint8_t* mgr, int startCol,
                           uint16_t* outBag = nullptr, uint16_t* outSlot = nullptr, int* outTotal = nullptr) {
    if (!mgr) return -1;
    const int begin = (startCol < 0) ? 0 : startCol;
    for (int c = begin; c < kNumCols; ++c) {
        const uint32_t itemId = row.slots[c].itemId;
        if (itemId == 0) continue;

        uint16_t bagId = 0, slotIdx = 0;
        bool locked = false;
        const int total = gf::CountMochilaItem(mgr, itemId, bagId, slotIdx, locked);
        if (total <= 0 || locked) continue;

        if (outBag)   *outBag   = bagId;
        if (outSlot)  *outSlot  = slotIdx;
        if (outTotal) *outTotal = total;
        return c;
    }
    return -1;
}

void TickItemTimersLocked(uint8_t* player, uint8_t* mgr) {
    if (!player || !mgr) return;

    const DWORD now = GetTickCount();
    if (static_cast<uint32_t>(now - g_lastTickCheck) < 120u) return;
    g_lastTickCheck = now;

    if (gf::IsUiDragging()) return;

    const bool playerBusy = gf::IsLocalPlayerBusy(player);

    for (int r = 0; r < kNumRows; ++r) {
        auto& row = g_rows[r];
        if (!row.enabled || !HasAnyConfiguredItem(row)) {
            row.pendingVerify  = false;
            row.retrying       = false;
            row.sequenceActive = false;
            row.nextCol        = 0;
            continue;
        }

        // Phase 1: Verify pending use attempt.
        if (row.pendingVerify) {
            uint16_t dummyBag = 0, dummySlot = 0;
            bool dummyLocked = false;
            const int curTotal = gf::CountMochilaItem(mgr, row.pendingItemId, dummyBag, dummySlot, dummyLocked);
            const uint32_t curCd = gf::GetCharacterCooldownStart(player, row.pendingItemId);

            const bool consumed  = (curTotal < row.pendingCountBefore);
            const bool startedCd = (curCd != 0 && curCd != row.pendingCdBefore);
            if (consumed || startedCd) {
                row.pendingVerify = false;
                row.retrying      = false;

                const int nextSeqCol = FindNextAvailableCol(row, mgr, row.pendingCol + 1);
                if (nextSeqCol >= 0) {
                    row.sequenceActive = true;
                    row.nextCol        = nextSeqCol;
                    row.nextTryTick    = now + kRetryDelayMs;
                    celog::Write("ItemTimer row=%d col=%d succeeded item=%u (consumed=%d cd=%d), next col=%d in 2s",
                                 r, row.pendingCol, static_cast<unsigned>(row.pendingItemId),
                                 consumed ? 1 : 0, startedCd ? 1 : 0, nextSeqCol);
                } else {
                    row.sequenceActive = false;
                    row.nextCol        = 0;
                    row.nextTryTick    = now + row.intervalSec * 1000u;
                    celog::Write("ItemTimer row=%d col=%d finished sequence item=%u (consumed=%d cd=%d), next round in %us",
                                 r, row.pendingCol, static_cast<unsigned>(row.pendingItemId),
                                 consumed ? 1 : 0, startedCd ? 1 : 0,
                                 static_cast<unsigned>(row.intervalSec));
                }
                continue;
            }

            if (static_cast<int32_t>(now - row.pendingUntilTick) >= 0) {
                row.pendingVerify = false;
                row.retrying      = true;
                row.nextTryTick   = now + kRetryDelayMs;
            }
            continue;
        }

        // Phase 2: Wait for scheduled tick, sequence step, or retry backoff.
        if (static_cast<int32_t>(now - row.nextTryTick) < 0) continue;

        const int startCol = row.sequenceActive ? row.nextCol : 0;
        uint16_t chosenBag  = 0;
        uint16_t chosenSlot = 0;
        int      chosenTotal = 0;
        const int chosenCol = FindNextAvailableCol(row, mgr, startCol, &chosenBag, &chosenSlot, &chosenTotal);
        if (chosenCol < 0) {
            if (row.sequenceActive) {
                row.sequenceActive = false;
                row.nextCol        = 0;
                row.retrying       = false;
                row.nextTryTick    = now + row.intervalSec * 1000u;
            } else {
                row.retrying       = true;
                row.nextTryTick    = now + kRetryDelayMs;
            }
            continue;
        }

        row.nextCol = chosenCol;
        const uint32_t chosenItemId = row.slots[chosenCol].itemId;
        if (playerBusy || !gf::CanUseItem(mgr, chosenItemId)) {
            row.retrying    = true;
            row.nextTryTick = now + kRetryDelayMs;
            continue;
        }

        if (static_cast<uint32_t>(now - g_lastAnyUseTick) < kGlobalUseThrottleMs) continue;

        const uint8_t* itemData = gf::GetItemData(chosenItemId);
        uint32_t castMs = (gf::GetItemDataCastType(itemData) != 0) ? gf::GetItemDataCastMs(itemData) : 0u;
        if (castMs > 15000u) castMs = 15000u;

        row.sequenceActive     = true;
        row.pendingVerify      = true;
        row.pendingCol         = chosenCol;
        row.pendingItemId      = chosenItemId;
        row.pendingCountBefore = chosenTotal;
        row.pendingCdBefore    = gf::GetCharacterCooldownStart(player, chosenItemId);
        row.pendingUntilTick   = now + castMs + kBaseVerifyWaitMs;
        g_lastAnyUseTick       = now;

        gf::UseBagItem(mgr, static_cast<int>(chosenBag), static_cast<int>(chosenSlot), 0);
    }
}

// ---------------------------------------------------------------------------
// Native-Skinned Drawing Helpers
// ---------------------------------------------------------------------------
void DrawNativeButton(IDirect3DDevice9* dev, const gf::RectI32& r, const wchar_t* label,
                      bool hovered, bool pressed) {
    const float x = static_cast<float>(r.left);
    const float y = static_cast<float>(r.top);
    const float w = static_cast<float>(r.width());
    const float h = static_cast<float>(r.height());

    const int srcY = pressed ? 52 : (hovered ? 30 : 8);
    ui::Renderer::DrawTimerUiSubRect(dev, x, y, w, h, 74, srcY, 88, 20);

    int tw = 0, th = 0;
    ui::Renderer::MeasureTextLabel(label, false, tw, th);
    const float tx = x + (w - static_cast<float>(tw)) * 0.5f;
    const float ty = y + (h - static_cast<float>(th)) * 0.5f + (pressed ? 1.0f : 0.0f);
    ui::Renderer::DrawOutlinedTextLabel(dev, label, tx, ty, 0xFFFFFFFFu, 0xE8000000u, false);
}

void DrawNativeCloseButton(IDirect3DDevice9* dev, const gf::RectI32& r, bool hovered, bool pressed) {
    const float x = static_cast<float>(r.left);
    const float y = static_cast<float>(r.top);
    const float w = static_cast<float>(r.width());
    const float h = static_cast<float>(r.height());

    const int srcX = pressed ? 40 : (hovered ? 22 : 4);
    ui::Renderer::DrawTimerUiSubRect(dev, x, y, w, h, srcX, 79, 16, 15);
}

void DrawNativeHelpButton(IDirect3DDevice9* dev, const gf::RectI32& r, bool active, bool hovered, bool pressed) {
    const float x = static_cast<float>(r.left);
    const float y = static_cast<float>(r.top);
    const float w = static_cast<float>(r.width());
    const float h = static_cast<float>(r.height());

    const int srcX = pressed ? 38 : ((hovered || active) ? 21 : 4);
    ui::Renderer::DrawTimerUiSubRect(dev, x, y, w, h, srcX, 60, 16, 16);
}

void DrawNativeCheckbox(IDirect3DDevice9* dev, const NativeUiTex& mainTex, const NativeUiTex& uiObj06,
                        const gf::RectI32& r, bool checked, bool hovered) {
    const float x = static_cast<float>(r.left);
    const float y = static_cast<float>(r.top);
    const float w = static_cast<float>(r.width());
    const float h = static_cast<float>(r.height());

    if (uiObj06.tex) {
        ui::Renderer::DrawTextureSubRect(dev, uiObj06.tex, uiObj06.w, uiObj06.h,
                                         x, y, w, h, 1712, 792, 12, 12,
                                         hovered ? 0xFFFFFFFFu : 0xFFEFECE5u);
    } else {
        ui::Renderer::DrawFilledRect(dev, x, y, w, h, 0xFF4B4236u);
        ui::Renderer::DrawRectOutline(dev, x, y, w, h, 0xFF2A231Cu, 1.0f);
    }

    if (checked) {
        if (mainTex.tex) {
            ui::Renderer::DrawTextureSubRect(dev, mainTex.tex, mainTex.w, mainTex.h,
                                             x, y, w, h, 934, 357, 12, 12);
        } else {
            ui::Renderer::DrawTextLabel(dev, L"\x2713", x, y - 2.0f, 0xFFFFE590u, true, true);
        }
    }
}

void DrawNativeTooltipFrame(IDirect3DDevice9* dev, const NativeUiTex& tipTex,
                          float x, float y, float w, float h) {
    if (tipTex.tex) {
        // Exact 9-slice coordinates from UI/ToolTips_Detail.xml (Detail_ToolTips_BG.dds)
        constexpr float kEdge = 13.0f;
        const float cw = (std::max)(w, kEdge * 2.0f + 2.0f);
        const float ch = (std::max)(h, kEdge * 2.0f + 2.0f);
        const float midW = cw - kEdge * 2.0f;
        const float midH = ch - kEdge * 2.0f;

        ui::Renderer::DrawTextureSubRect(dev, tipTex.tex, tipTex.w, tipTex.h,
                                         x, y, kEdge, kEdge, 0, 0, 13, 13);
        ui::Renderer::DrawTextureSubRect(dev, tipTex.tex, tipTex.w, tipTex.h,
                                         x + kEdge, y, midW, kEdge, 14, 0, 15, 13);
        ui::Renderer::DrawTextureSubRect(dev, tipTex.tex, tipTex.w, tipTex.h,
                                         x + kEdge + midW, y, kEdge, kEdge, 30, 0, 13, 13);

        ui::Renderer::DrawTextureSubRect(dev, tipTex.tex, tipTex.w, tipTex.h,
                                         x, y + kEdge, kEdge, midH, 0, 14, 13, 14);
        ui::Renderer::DrawTextureSubRect(dev, tipTex.tex, tipTex.w, tipTex.h,
                                         x + kEdge, y + kEdge, midW, midH, 14, 14, 15, 14);
        ui::Renderer::DrawTextureSubRect(dev, tipTex.tex, tipTex.w, tipTex.h,
                                         x + kEdge + midW, y + kEdge, kEdge, midH, 30, 14, 13, 14);

        ui::Renderer::DrawTextureSubRect(dev, tipTex.tex, tipTex.w, tipTex.h,
                                         x, y + kEdge + midH, kEdge, kEdge, 0, 29, 13, 13);
        ui::Renderer::DrawTextureSubRect(dev, tipTex.tex, tipTex.w, tipTex.h,
                                         x + kEdge, y + kEdge + midH, midW, kEdge, 14, 29, 15, 13);
        ui::Renderer::DrawTextureSubRect(dev, tipTex.tex, tipTex.w, tipTex.h,
                                         x + kEdge + midW, y + kEdge + midH, kEdge, kEdge, 30, 29, 13, 13);
    } else {
        ui::Renderer::DrawFilledRect(dev, x, y, w, h, 0xEE181B22u);
        ui::Renderer::DrawRectOutline(dev, x, y, w, h, 0xFFBBA373u, 1.0f);
    }
}

void DrawTooltipBox(IDirect3DDevice9* dev, const HoveredTooltipInfo& tip, int vpW, int vpH) {
    if (!tip.active || tip.line1.empty()) return;

    const NativeUiTex& tipTex = GetNativeUiTex(g_texDetailTip, "Detail_ToolTips_BG.dds");

    if (tip.simpleStyle && tip.line2.empty() && tip.line3.empty()) {
        int w1 = 0, h1 = 0;
        ui::Renderer::MeasureTextLabel(tip.line1.c_str(), false, w1, h1);
        const int padX = 11;
        const int padY = 8;
        const int boxW = (std::max)(42, w1 + padX * 2);
        const int boxH = (std::max)(30, h1 + padY * 2);

        int32_t bx = tip.cursorX + 16;
        if (bx + boxW + 4 > vpW) bx = tip.cursorX - boxW - 12;
        if (bx < 4) bx = 4;
        int32_t by = tip.cursorY + 6;
        if (by + boxH + 4 > vpH) by = tip.cursorY - boxH - 8;
        if (by < 4) by = 4;

        DrawNativeTooltipFrame(dev, tipTex,
                               static_cast<float>(bx), static_cast<float>(by),
                               static_cast<float>(boxW), static_cast<float>(boxH));
        const float tx = static_cast<float>(bx + (boxW - w1) / 2);
        const float ty = static_cast<float>(by + (boxH - h1) / 2);
        ui::Renderer::DrawTextLabel(dev, tip.line1.c_str(), tx, ty, 0xFFFFFFFFu, false, false);
        return;
    }

    int w1 = 0, h1 = 0, w2 = 0, h2 = 0, w3 = 0, h3 = 0;
    ui::Renderer::MeasureTextLabel(tip.line1.c_str(), true, w1, h1);
    if (!tip.line2.empty()) ui::Renderer::MeasureTextLabel(tip.line2.c_str(), false, w2, h2);
    if (!tip.line3.empty()) ui::Renderer::MeasureTextLabel(tip.line3.c_str(), false, w3, h3);

    const int padX = 11;
    const int padY = 9;
    const int boxW = (std::max)(42, (std::max)(w1, (std::max)(w2, w3)) + padX * 2);
    int boxH = padY * 2 + h1;
    if (!tip.line2.empty()) boxH += h2 + 2;
    if (!tip.line3.empty()) boxH += h3 + 2;
    boxH = (std::max)(34, boxH);

    int32_t bx = tip.anchor.right + 8;
    if (bx + boxW + 4 > vpW) bx = tip.anchor.left - boxW - 8;
    if (bx < 4) bx = 4;
    int32_t by = tip.anchor.top;
    if (by + boxH + 4 > vpH) by = vpH - boxH - 4;
    if (by < 4) by = 4;

    DrawNativeTooltipFrame(dev, tipTex,
                           static_cast<float>(bx), static_cast<float>(by),
                           static_cast<float>(boxW), static_cast<float>(boxH));

    float cy = static_cast<float>(by + padY);
    ui::Renderer::DrawTextLabel(dev, tip.line1.c_str(), static_cast<float>(bx + padX), cy, 0xFFFFDF8Fu, true, false);
    cy += static_cast<float>(h1 + 2);
    if (!tip.line2.empty()) {
        ui::Renderer::DrawTextLabel(dev, tip.line2.c_str(), static_cast<float>(bx + padX), cy, 0xFFFFFFFFu, false, false);
        cy += static_cast<float>(h2 + 2);
    }
    if (!tip.line3.empty()) {
        ui::Renderer::DrawTextLabel(dev, tip.line3.c_str(), static_cast<float>(bx + padX), cy, 0xFFD2CEC2u, false, false);
    }
}

void DrawSpellSlotOverlay(IDirect3DDevice9* dev, const SpellSlotLayout& sp, bool running,
                          int32_t mx, int32_t my, HoveredTooltipInfo& outTip) {
    if (!sp.visible || sp.visibleClips.empty()) return;

    int vpW = 0, vpH = 0;
    dx9::GetViewportSize(vpW, vpH);
    const bool hovered = sp.cardRect.contains(mx, my) && !IsPointInRects(sp.occluders, mx, my);
    const bool picked  = g_carryingSkillIcon;

    dev->SetRenderState(D3DRS_SCISSORTESTENABLE, TRUE);
    for (const auto& clip : sp.visibleClips) {
        RECT sc{};
        sc.left   = (std::max)(0, static_cast<int>(clip.left));
        sc.top    = (std::max)(0, static_cast<int>(clip.top));
        sc.right  = (std::min)(vpW, static_cast<int>(clip.right));
        sc.bottom = (std::min)(vpH, static_cast<int>(clip.bottom));
        if (sc.right <= sc.left || sc.bottom <= sc.top) continue;

        dev->SetScissorRect(&sc);

        const D3DCOLOR iconTint = picked ? 0xFF5A5248u : 0xFFFFFFFFu;
        ui::Renderer::DrawTimerSkillIcon(dev,
                                         static_cast<float>(sp.iconRect.left),
                                         static_cast<float>(sp.iconRect.top),
                                         static_cast<float>(sp.iconRect.width()),
                                         static_cast<float>(sp.iconRect.height()),
                                         running && !picked, true, iconTint);

        if (picked) {
            ui::Renderer::DrawFilledRect(dev,
                                         static_cast<float>(sp.iconRect.left),
                                         static_cast<float>(sp.iconRect.top),
                                         static_cast<float>(sp.iconRect.width()),
                                         static_cast<float>(sp.iconRect.height()),
                                         0x64120F0Au);
        } else if (hovered || g_wndOpen) {
            const D3DCOLOR glow = g_wndOpen ? 0x30FFD670u : 0x24FFFFFFu;
            ui::Renderer::DrawFilledRect(dev,
                                         static_cast<float>(sp.iconRect.left),
                                         static_cast<float>(sp.iconRect.top),
                                         static_cast<float>(sp.iconRect.width()),
                                         static_cast<float>(sp.iconRect.height()),
                                         glow);
            ui::Renderer::DrawRectOutline(dev,
                                          static_cast<float>(sp.iconRect.left - 1),
                                          static_cast<float>(sp.iconRect.top - 1),
                                          static_cast<float>(sp.iconRect.width() + 2),
                                          static_cast<float>(sp.iconRect.height() + 2),
                                          0xFFFFD86Eu, 1.0f);
        }

        int tw = 0, th = 0;
        const wchar_t* title = L"Ajudante de Itens";
        ui::Renderer::MeasureTextLabel(title, false, tw, th);
        const int32_t labelStart = (sp.labelRect.left > sp.iconRect.right)
                                       ? (sp.labelRect.left - 1)
                                       : (sp.iconRect.right + 1);
        const float tx = static_cast<float>(labelStart);
        const float ty = static_cast<float>(sp.iconRect.top) +
                         (static_cast<float>(sp.iconRect.height() - th)) * 0.5f;
        const D3DCOLOR txtCol = picked ? 0xFF9C9382u : 0xFFFFFFFFu;
        ui::Renderer::DrawTextLabel(dev, title, tx, ty, txtCol, false, false);
    }
    dev->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);

    if (hovered && !g_carryingSkillIcon && !gf::IsUiDragging()) {
        outTip.active      = true;
        outTip.simpleStyle = true;
        outTip.cursorX     = mx;
        outTip.cursorY     = my;
        outTip.anchor      = sp.iconRect;
        outTip.line1       = L"Ajudante de Itens";
        outTip.line2.clear();
        outTip.line3.clear();
    }
}

void DrawShortcutSlotsOverlay(IDirect3DDevice9* dev, bool running,
                              int32_t mx, int32_t my, HoveredTooltipInfo& outTip) {
    int vpW = 0, vpH = 0;
    dx9::GetViewportSize(vpW, vpH);

    for (int i = 0; i < kNumShortcutSlots; ++i) {
        const auto& view = g_shortcutViews[static_cast<size_t>(i)];
        if (!view.visible || view.visibleClips.empty()) continue;

        const bool hovered = view.rect.contains(mx, my) && !IsPointInRects(view.occluders, mx, my);

        dev->SetRenderState(D3DRS_SCISSORTESTENABLE, TRUE);
        for (const auto& clip : view.visibleClips) {
            RECT sc{};
            sc.left   = (std::max)(0, static_cast<int>(clip.left));
            sc.top    = (std::max)(0, static_cast<int>(clip.top));
            sc.right  = (std::min)(vpW, static_cast<int>(clip.right));
            sc.bottom = (std::min)(vpH, static_cast<int>(clip.bottom));
            if (sc.right <= sc.left || sc.bottom <= sc.top) continue;

            dev->SetScissorRect(&sc);
            ui::Renderer::DrawTimerSkillIcon(dev,
                                             static_cast<float>(view.rect.left),
                                             static_cast<float>(view.rect.top),
                                             static_cast<float>(view.rect.width()),
                                             static_cast<float>(view.rect.height()),
                                             running, true, 0xFFFFFFFFu);
            if (hovered) {
                ui::Renderer::DrawFilledRect(dev,
                                             static_cast<float>(view.rect.left),
                                             static_cast<float>(view.rect.top),
                                             static_cast<float>(view.rect.width()),
                                             static_cast<float>(view.rect.height()),
                                             0x24FFFFFFu);
                ui::Renderer::DrawRectOutline(dev,
                                              static_cast<float>(view.rect.left),
                                              static_cast<float>(view.rect.top),
                                              static_cast<float>(view.rect.width()),
                                              static_cast<float>(view.rect.height()),
                                              0xFFFFDF84u, 1.0f);
            }
            ui::Renderer::DrawActionBarKeyLabel(dev, i,
                                                static_cast<float>(view.rect.left),
                                                static_cast<float>(view.rect.top));
        }
        dev->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);

        if (hovered && !g_carryingSkillIcon && !gf::IsUiDragging()) {
            outTip.active      = true;
            outTip.simpleStyle = true;
            outTip.cursorX     = mx;
            outTip.cursorY     = my;
            outTip.anchor      = view.rect;
            outTip.line1       = L"Ajudante de Itens";
            outTip.line2.clear();
            outTip.line3.clear();
        }
    }
}

void DrawTimerWindowContent(IDirect3DDevice9* dev, const WindowLayout& lo, const uint8_t* mgr,
                            int32_t mx, int32_t my, HoveredTooltipInfo& outTip) {
    const NativeUiTex& mainTex  = GetNativeUiTex(g_texMain, "main.dds");
    const NativeUiTex& uiObj06  = GetNativeUiTex(g_texUiObj06, "uiobj06.dds");

    const float wx = static_cast<float>(lo.wndRect.left);
    const float wy = static_cast<float>(lo.wndRect.top);
    const float ww = static_cast<float>(lo.wndRect.width());
    const float wh = static_cast<float>(lo.wndRect.height());

    // 1. Full window frame from sprset_ajudante-itens.png (449x331 at 1,95)
    ui::Renderer::DrawTimerUiSubRect(dev, wx, wy, ww, wh, 1, 95, 449, 331);
    ui::Renderer::DrawOutlinedTextLabel(dev, L"Ajudante de Itens", wx + 16.0f, wy + 4.0f,
                                        0xFFFFFF00u, 0xEC000000u, false);

    const bool canHoverWnd = !IsPointInRects(lo.hitOccluders, mx, my);
    const bool helpHover   = canHoverWnd && lo.helpBtnRect.contains(mx, my);
    const bool closeHover  = canHoverWnd && lo.closeBtnRect.contains(mx, my);
    DrawNativeHelpButton(dev, lo.helpBtnRect, lo.helpVisible, helpHover, g_helpBtnPressed);
    DrawNativeCloseButton(dev, lo.closeBtnRect, closeHover, g_closePressed);

    // 2. Clean header instruction inside top of dark panel right above the 5 slot columns
    const wchar_t* topHint = L"Adicione itens aos slots para serem usados em sequ\x00EAncia";
    int thw = 0, thh = 0;
    ui::Renderer::MeasureTextLabel(topHint, false, thw, thh);
    ui::Renderer::DrawTextLabel(dev, topHint, wx + 422.0f - static_cast<float>(thw), wy + 50.0f,
                                0xFFFFFFFFu, false, true);

    const DWORD now      = GetTickCount();
    const bool  dragging = gf::IsUiDragging();
    const bool  caretOn  = ((now / 500u) & 1u) == 0;

    // 3. 5 Rows x 5 Item Columns
    for (int r = 0; r < kNumRows; ++r) {
        const auto& row = g_rows[r];
        const auto& rl  = lo.rows[r];

        const float rx = static_cast<float>(rl.rowRect.left);
        const float ry = static_cast<float>(rl.rowRect.top);
        const float rw = static_cast<float>(rl.rowRect.width());

        if (r > 0) {
            ui::Renderer::DrawFilledRect(dev, rx + 4.0f, ry - 1.0f, rw - 8.0f, 1.0f, 0x55494035u);
        }

        const bool chkHover = canHoverWnd && rl.checkHitRect.contains(mx, my);
        DrawNativeCheckbox(dev, mainTex, uiObj06, rl.checkDrawRect, row.enabled, chkHover);

        ui::Renderer::DrawTextLabel(dev, L"Repetir itens a cada",
                                    static_cast<float>(rl.checkDrawRect.right + 7), ry + 5.0f,
                                    row.enabled ? 0xFFFFF8E4u : 0xFFE0D7C4u, false, true);

        const bool inputFocus = (g_focusedRow == r);
        const bool inputHover = canHoverWnd && rl.inputRect.contains(mx, my);
        const float inX = static_cast<float>(rl.inputRect.left);
        const float inY = static_cast<float>(rl.inputRect.top);
        const float inW = static_cast<float>(rl.inputRect.width());
        const float inH = static_cast<float>(rl.inputRect.height());
        ui::Renderer::DrawFilledRect(dev, inX, inY, inW, inH, inputFocus ? 0xFF3E362Cu : 0xFF574E42u);
        ui::Renderer::DrawRectOutline(dev, inX, inY, inW, inH,
                                      inputFocus ? 0xFFFFD166u : (inputHover ? 0xFFCDB992u : 0xFF3B3329u), 1.0f);

        const std::wstring& txt = row.editText;
        int txW = 0, txH = 0;
        ui::Renderer::MeasureTextLabel(txt.empty() ? L" " : txt.c_str(), false, txW, txH);
        const float txtX = inX + (inW - static_cast<float>(txW)) * 0.5f;
        const float txtY = inY + (inH - static_cast<float>(txH)) * 0.5f;
        ui::Renderer::DrawTextLabel(dev, txt.empty() ? L" " : txt.c_str(),
                                    txtX, txtY, 0xFFFFF8E8u, false, true);
        if (inputFocus && caretOn) {
            const size_t cp = (std::min)(row.caretPos, txt.size());
            const std::wstring prefix = txt.substr(0, cp);
            int pw = 0, ph = 0;
            ui::Renderer::MeasureTextLabel(prefix.c_str(), false, pw, ph);
            const float cx = txtX + static_cast<float>(pw > 0 ? pw - 1 : 0);
            ui::Renderer::DrawFilledRect(dev, cx, inY + 3.0f, 1.5f, inH - 6.0f, 0xFFFFD770u);
        }

        std::wstring statusText;
        D3DCOLOR statusColor = 0xFFD0C7B0u;
        if (!row.enabled) {
            statusText  = L"Desativado";
            statusColor = 0xFFC7BEAAu;
        } else if (!HasAnyConfiguredItem(row)) {
            statusText  = L"Sem item";
            statusColor = 0xFFC7BEAAu;
        } else if (row.pendingVerify || row.retrying) {
            statusText  = L"Tentando usar...";
            statusColor = 0xFFFFD166u;
        } else if (row.sequenceActive && static_cast<int32_t>(now - row.nextTryTick) < 0) {
            statusText  = L"Sequ\x00EAncia: " + FormatRemainingTime(row.nextTryTick - now);
            statusColor = 0xFFFFD166u;
        } else if (static_cast<int32_t>(now - row.nextTryTick) < 0) {
            statusText  = L"Pr\x00F3x: " + FormatRemainingTime(row.nextTryTick - now);
            statusColor = 0xFFA4F2ADu;
        } else {
            statusText  = L"Pronto";
            statusColor = 0xFFA4F2ADu;
        }
        ui::Renderer::DrawTextLabel(dev, statusText.c_str(),
                                    static_cast<float>(rl.checkDrawRect.right + 7), ry + 21.0f,
                                    statusColor, false, true);

        const int activePriorityCol = FindNextAvailableCol(
            row, const_cast<uint8_t*>(mgr), row.sequenceActive ? row.nextCol : 0);

        // 5 native 34x34 item slots from sprset_ajudante-itens (165, 59)
        for (int c = 0; c < kNumCols; ++c) {
            const auto& sr    = rl.slotRects[c];
            const auto& slot  = row.slots[c];
            const bool  hover = canHoverWnd && sr.contains(mx, my);

            const float sx = static_cast<float>(sr.left);
            const float sy = static_cast<float>(sr.top);
            const float sw = static_cast<float>(sr.width());
            const float sh = static_cast<float>(sr.height());

            ui::Renderer::DrawTimerUiSubRect(dev, sx, sy, sw, sh, 165, 59, 34, 34);

            if (slot.itemId != 0) {
                uint16_t dummyBag = 0, dummySlot = 0;
                bool dummyLocked = false;
                const int bagTotal = mgr
                    ? gf::CountMochilaItem(mgr, slot.itemId, dummyBag, dummySlot, dummyLocked)
                    : 0;

                IDirect3DTexture9* iconTex = GetItemIconTexture(slot.itemId);
                const D3DCOLOR tint = (bagTotal > 0) ? 0xFFFFFFFFu : 0x80AAAAAAu;
                if (iconTex) {
                    ui::Renderer::DrawTextureRect(dev, iconTex, sx + 2.0f, sy + 2.0f, sw - 4.0f, sh - 4.0f, tint);
                } else {
                    ui::Renderer::DrawFilledRect(dev, sx + 2.0f, sy + 2.0f, sw - 4.0f, sh - 4.0f, 0xFF5D5344u);
                }

                if (bagTotal > 0) {
                    const uint16_t shown = (bagTotal > 9999) ? 9999u : static_cast<uint16_t>(bagTotal);
                    ui::Renderer::DrawStackCount(dev, shown, sx + sw - 1.0f, sy + sh - 1.0f, 0xFFFFFFFFu);
                } else {
                    ui::Renderer::DrawTextLabel(dev, L"0", sx + sw - 10.0f, sy + sh - 14.0f, 0xFFFF7A7Au, true, true);
                }

                if (hover && !dragging && !g_carryingSkillIcon) {
                    outTip.active = true;
                    outTip.anchor = sr;
                    outTip.line1  = GetItemDisplayName(slot.itemId);
                    wchar_t cntBuf[64]{};
                    std::swprintf(cntBuf, sizeof(cntBuf) / sizeof(wchar_t), L"Na Mochila: %d", bagTotal);
                    outTip.line2 = cntBuf;
                    outTip.line3 = L"Clique direito remove | Arraste p/ substituir";
                }
            } else if (hover && !g_carryingSkillIcon) {
                outTip.active = true;
                outTip.anchor = sr;
                outTip.line1  = dragging ? L"Solte aqui para adicionar" : L"Slot vazio";
                outTip.line2  = L"Arraste um item da Mochila para c\x00E1";
                outTip.line3  = L"Prioridade na linha: esquerda -> direita";
            }

            if (row.enabled && c == activePriorityCol) {
                // Green highlight border sprite (247, 55, 38x38) around active slot in row.
                ui::Renderer::DrawTimerUiSubRect(dev, sx - 2.0f, sy - 2.0f, 38.0f, 38.0f, 247, 55, 38, 38);
            } else if (hover) {
                ui::Renderer::DrawRectOutline(dev, sx, sy, sw, sh,
                                              dragging ? 0xFFFFE570u : 0xFFE8C872u, 1.0f);
            }
        }
    }

    // 4. Animated 6-chevron priority bar (202, 35, 39x13) gliding left -> right beneath slots
    {
        constexpr float kChevW = 39.0f;
        constexpr float kChevH = 13.0f;
        const float trackL = static_cast<float>(lo.chevronTrackRect.left);
        const float trackR = static_cast<float>(lo.chevronTrackRect.right);
        const float travel = (std::max)(0.0f, (trackR - trackL) - kChevW);
        const float u = static_cast<float>(now % 2200u) / 2200.0f;
        float alphaScale = 1.0f;
        if (u < 0.15f) alphaScale = u / 0.15f;
        else if (u > 0.85f) alphaScale = (1.0f - u) / 0.15f;
        const uint32_t a = static_cast<uint32_t>((std::max)(0, (std::min)(255, static_cast<int>(alphaScale * 255.0f))));
        const D3DCOLOR chevTint = (a << 24) | 0x00FFFFFFu;
        const float chevX = trackL + travel * u;
        const float chevY = static_cast<float>(lo.chevronTrackRect.top);
        ui::Renderer::DrawTimerUiSubRect(dev, chevX, chevY, kChevW, kChevH, 202, 35, 39, 13, chevTint);
    }

    // 5. Footer buttons (88x20 pill sprites)
    DrawNativeButton(dev, lo.resetBtnRect, L"Resetar",
                     canHoverWnd && lo.resetBtnRect.contains(mx, my), g_resetPressed);
    DrawNativeButton(dev, lo.footerCloseBtnRect, L"Fechar",
                     canHoverWnd && lo.footerCloseBtnRect.contains(mx, my), g_fClosePressed);
}

void DrawHelpPopupContent(IDirect3DDevice9* dev, const WindowLayout& lo, int32_t mx, int32_t my) {
    const float hx = static_cast<float>(lo.helpRect.left);
    const float hy = static_cast<float>(lo.helpRect.top);
    const float hw = static_cast<float>(lo.helpRect.width());
    const float hh = static_cast<float>(lo.helpRect.height());

    // Exact 9-slice tooltip frame from sprset_ajudante-itens.png (202, 52, 43x42)
    constexpr float kEdge = 13.0f;
    const float midW = (std::max)(2.0f, hw - kEdge * 2.0f);
    const float midH = (std::max)(2.0f, hh - kEdge * 2.0f);
    ui::Renderer::DrawTimerUiSubRect(dev, hx,               hy,               kEdge, kEdge, 202, 52, 13, 13);
    ui::Renderer::DrawTimerUiSubRect(dev, hx + kEdge,       hy,               midW,  kEdge, 216, 52, 15, 13);
    ui::Renderer::DrawTimerUiSubRect(dev, hx + kEdge + midW,hy,               kEdge, kEdge, 232, 52, 13, 13);
    ui::Renderer::DrawTimerUiSubRect(dev, hx,               hy + kEdge,       kEdge, midH,  202, 66, 13, 14);
    ui::Renderer::DrawTimerUiSubRect(dev, hx + kEdge,       hy + kEdge,       midW,  midH,  216, 66, 15, 14);
    ui::Renderer::DrawTimerUiSubRect(dev, hx + kEdge + midW,hy + kEdge,       kEdge, midH,  232, 66, 13, 14);
    ui::Renderer::DrawTimerUiSubRect(dev, hx,               hy + kEdge + midH,kEdge, kEdge, 202, 81, 13, 13);
    ui::Renderer::DrawTimerUiSubRect(dev, hx + kEdge,       hy + kEdge + midH,midW,  kEdge, 216, 81, 15, 13);
    ui::Renderer::DrawTimerUiSubRect(dev, hx + kEdge + midW,hy + kEdge + midH,kEdge, kEdge, 232, 81, 13, 13);

    ui::Renderer::DrawTextLabel(dev, L"Ajudante de Itens", hx + 12.0f, hy + 10.0f, 0xFFFFDF7Au, true, true);
    const bool canHover = !IsPointInRects(lo.hitOccluders, mx, my);
    DrawNativeCloseButton(dev, lo.helpCloseBtnRect, canHover && lo.helpCloseBtnRect.contains(mx, my), g_helpClosePressed);

    const float lx = hx + 12.0f;
    ui::Renderer::DrawTextLabel(dev, L"Uso da janela: Marque cada linha desejada e defina", lx, hy + 34.0f, 0xFFF4F0E6u, false, true);
    ui::Renderer::DrawTextLabel(dev, L"o intervalo em HH:MM (horas:minutos).", lx, hy + 50.0f, 0xFFF4F0E6u, false, true);

    ui::Renderer::DrawTextLabel(dev, L"Configurar slots: Arraste itens da Mochila para os slots.", lx, hy + 74.0f, 0xFFF4F0E6u, false, true);
    ui::Renderer::DrawTextLabel(dev, L"Clique com o bot\x00E3o direito em um slot para limp\x00E1-lo.", lx, hy + 90.0f, 0xFFF4F0E6u, false, true);

    ui::Renderer::DrawTextLabel(dev, L"Sequ\x00EAncia (Esq -> Dir): Usa cada slot com item a cada", lx, hy + 114.0f, 0xFFF4F0E6u, false, true);
    ui::Renderer::DrawTextLabel(dev, L"2s (borda verde) e reinicia o timer ap\x00F3s o \x00FAltimo.", lx, hy + 130.0f, 0xFFF4F0E6u, false, true);

    ui::Renderer::DrawTextLabel(dev, L"Definir atalho: Clique esquerdo na skill (aba Falar)", lx, hy + 154.0f, 0xFFF4F0E6u, false, true);
    ui::Renderer::DrawTextLabel(dev, L"para fixar na barra. Clique direito ou tecla abre aqui.", lx, hy + 170.0f, 0xFFF4F0E6u, false, true);
}

void DrawTimerWindow(IDirect3DDevice9* dev, const WindowLayout& lo, const uint8_t* mgr,
                     int32_t mx, int32_t my, HoveredTooltipInfo& outTip) {
    if (!lo.visible) return;

    int vpW = 0, vpH = 0;
    dx9::GetViewportSize(vpW, vpH);

    if (!lo.renderVisibleClips.empty()) {
        dev->SetRenderState(D3DRS_SCISSORTESTENABLE, TRUE);
        for (const auto& clip : lo.renderVisibleClips) {
            RECT sc{};
            sc.left   = (std::max)(0, static_cast<int>(clip.left));
            sc.top    = (std::max)(0, static_cast<int>(clip.top));
            sc.right  = (std::min)(vpW, static_cast<int>(clip.right));
            sc.bottom = (std::min)(vpH, static_cast<int>(clip.bottom));
            if (sc.right <= sc.left || sc.bottom <= sc.top) continue;

            dev->SetScissorRect(&sc);
            DrawTimerWindowContent(dev, lo, mgr, mx, my, outTip);
        }
        dev->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);
    }

    if (lo.helpVisible && !lo.helpVisibleClips.empty()) {
        dev->SetRenderState(D3DRS_SCISSORTESTENABLE, TRUE);
        for (const auto& clip : lo.helpVisibleClips) {
            RECT sc{};
            sc.left   = (std::max)(0, static_cast<int>(clip.left));
            sc.top    = (std::max)(0, static_cast<int>(clip.top));
            sc.right  = (std::min)(vpW, static_cast<int>(clip.right));
            sc.bottom = (std::min)(vpH, static_cast<int>(clip.bottom));
            if (sc.right <= sc.left || sc.bottom <= sc.top) continue;

            dev->SetScissorRect(&sc);
            DrawHelpPopupContent(dev, lo, mx, my);
        }
        dev->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);
    }
}

void HandleDropAtPointLocked(int32_t x, int32_t y) {
    if (!g_wndLayout.visible || IsPointInRects(g_wndLayout.hitOccluders, x, y)) return;
    for (int r = 0; r < kNumRows; ++r) {
        for (int c = 0; c < kNumCols; ++c) {
            if (g_wndLayout.rows[r].slotRects[c].contains(x, y)) {
                uint32_t itemId = 0;
                uint16_t slotId = 0;
                if (gf::GetDragMochilaItemInfo(itemId, slotId) && itemId != 0) {
                    auto& row = g_rows[r];
                    const bool hadAny = HasAnyConfiguredItem(row);
                    row.slots[c].itemId = itemId;
                    if (!hadAny) {
                        row.enabled = true;
                    }
                    ResetRowRuntime(row, GetTickCount());
                    SaveToFileLocked();
                    celog::Write("ItemTimer dropped item=%u at row=%d col=%d", static_cast<unsigned>(itemId), r, c);
                }
                gf::ClearUiDrag();
                return;
            }
        }
    }
}

int FindHotbarSlotInRange(int wndId, int baseCtrlId, int startIdx, int count, int32_t x, int32_t y) {
    uint8_t* barWnd = gf::GetGameWnd(wndId);
    if (!barWnd) return -1;
    uint8_t* root = gf::GetBaseWndRoot(barWnd);
    if (!root || !gf::IsBaseWndVisible(root)) return -1;

    for (int j = 0; j < count; ++j) {
        uint8_t* btn = gf::GetChildWnd(root, baseCtrlId + j);
        if (!btn || !gf::IsBaseWndVisible(btn)) continue;
        gf::RectI32 r{};
        if (gf::GetBaseWndRect(btn, r) && r.contains(x, y)) {
            return startIdx + j;
        }
    }
    return -1;
}

int FindShortcutSlotUnderPointLocked(int32_t x, int32_t y) {
    if (IsTimerWndHitAtPoint(g_wndLayout, x, y)) return -1;

    // Ignore click if blocked by a native floating dialog (e.g. Mochila/Skills on top of the bar).
    const std::vector<const uint8_t*> roots = GetVisibleMainWindowRoots();
    uint8_t* menuWnd = gf::GetGameWnd(gf::timer_addr::kMenuWndId);
    uint8_t* scWnd   = gf::GetGameWnd(gf::timer_addr::kShortcutWndId);
    const uint8_t* menuRoot = menuWnd ? gf::GetBaseWndRoot(menuWnd) : nullptr;
    const uint8_t* scRoot   = scWnd   ? gf::GetBaseWndRoot(scWnd)   : nullptr;
    for (auto it = roots.rbegin(); it != roots.rend(); ++it) {
        const uint8_t* r = *it;
        if (r == menuRoot || r == scRoot) break;
        if (IsUiDialogWindowRectCovering(r, x, y)) return -1;
    }

    int idx = FindHotbarSlotInRange(gf::timer_addr::kMenuWndId, kMenuBtnBaseId, 0, kMenuBarSlots, x, y);
    if (idx >= 0) return idx;
    return FindHotbarSlotInRange(gf::timer_addr::kShortcutWndId, kExtraBtnBaseId, kMenuBarSlots, kExtraBarSlots, x, y);
}

void ToggleTimerWindowLocked() {
    g_wndOpen = !g_wndOpen;
    if (g_wndOpen) {
        BringTimerWndToFrontLocked();
    } else {
        g_helpOpen   = false;
        g_focusedRow = -1;
    }
}

bool TryHandleHotbarExecute(int unifiedIdx) {
    if (unifiedIdx < 0 || unifiedIdx >= kNumShortcutSlots) return false;
    std::lock_guard<std::mutex> lock(g_mutex);
    if (g_shortcutSlots[static_cast<size_t>(unifiedIdx)] && !g_carryingSkillIcon && !gf::IsUiDragging()) {
        const uint32_t now = GetTickCount();
        // If triggered by a right-click that WM_RBUTTONDOWN already handled, consume without toggling twice.
        if ((now - g_lastRmbHotbarTick) < 350u || (GetAsyncKeyState(VK_RBUTTON) & 0x8000) != 0) {
            return true;
        }
        ToggleTimerWindowLocked();
        return true;
    }
    return false;
}

void __fastcall HookedMenuExecute(void* self, void* /*edx*/, int btnId) {
    const int sub = btnId - kMenuBtnBaseId;
    if (sub >= 0 && sub < kMenuBarSlots && TryHandleHotbarExecute(sub)) {
        return;
    }
    if (g_origMenuExecute) {
        g_origMenuExecute(self, btnId);
    }
}

void __fastcall HookedShortcutExecute(void* self, void* /*edx*/, int btnId) {
    const int sub = btnId - kExtraBtnBaseId;
    if (sub >= 0 && sub < kExtraBarSlots && TryHandleHotbarExecute(kMenuBarSlots + sub)) {
        return;
    }
    if (g_origShortcutExecute) {
        g_origShortcutExecute(self, btnId);
    }
}

} // namespace

bool ItemTimerFeature::InstallHooks() {
    const bool okMenu = hook::Install(
        g_hkMenuExecute,
        reinterpret_cast<void*>(gf::timer_addr::fnMenuExecute),
        reinterpret_cast<void*>(HookedMenuExecute),
        reinterpret_cast<void**>(&g_origMenuExecute));
    const bool okSc = hook::Install(
        g_hkShortcutExecute,
        reinterpret_cast<void*>(gf::timer_addr::fnShortcutExecute),
        reinterpret_cast<void*>(HookedShortcutExecute),
        reinterpret_cast<void**>(&g_origShortcutExecute));
    return okMenu && okSc;
}

void ItemTimerFeature::RemoveHooks() {
    hook::Remove(g_hkShortcutExecute);
    g_origShortcutExecute = nullptr;
    hook::Remove(g_hkMenuExecute);
    g_origMenuExecute = nullptr;
}

void ItemTimerFeature::OnRender(IDirect3DDevice9* dev, int32_t mouseX, int32_t mouseY) {
    uint8_t* player = gf::GetLocalPlayer();
    uint8_t* mgr    = gf::GetItemContainerMgr();

    int vpW = 0, vpH = 0;
    dx9::GetViewportSize(vpW, vpH);

    WindowLayout localWnd{};
    SpellSlotLayout localSpell{};
    bool running  = false;
    bool carrying = false;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        if (!player || !mgr || gf::IsLoadingScreenActive() || !EnsureLoadedForCurrentCharLocked()) {
            g_wndLayout           = {};
            g_spellLayout         = {};
            g_carryingSkillIcon   = false;
            g_carryOriginShortcut = -1;
            for (auto& v : g_shortcutViews) v = {};
            return;
        }

        if (gf::IsUiDragging()) {
            g_carryingSkillIcon   = false;
            g_carryOriginShortcut = -1;
        }

        TickItemTimersLocked(player, mgr);
        UpdateWindowZOrderLocked();

        g_wndLayout   = ComputeWindowLayoutLocked(vpW, vpH);
        g_spellLayout = ComputeSpellSlotLayout(g_wndLayout);
        ComputeShortcutSlotViewsLocked(g_wndLayout);

        localWnd   = g_wndLayout;
        localSpell = g_spellLayout;
        running    = IsAnyTimerRunningLocked();
        carrying   = g_carryingSkillIcon;
    }

    HoveredTooltipInfo tip{};
    if (localSpell.visible) {
        DrawSpellSlotOverlay(dev, localSpell, running, mouseX, mouseY, tip);
    }
    DrawShortcutSlotsOverlay(dev, running, mouseX, mouseY, tip);

    if (localWnd.visible) {
        std::lock_guard<std::mutex> lock(g_mutex);
        DrawTimerWindow(dev, localWnd, mgr, mouseX, mouseY, tip);
    }
    if (tip.active) {
        DrawTooltipBox(dev, tip, vpW, vpH);
    }
    if (carrying) {
        // Carried skill icon follows the mouse cursor on top of all UI windows.
        ui::Renderer::DrawTimerSkillIcon(dev,
                                         static_cast<float>(mouseX - 16),
                                         static_cast<float>(mouseY - 16),
                                         32.0f, 32.0f, false, false, 0xE6FFFFFFu);
    }
}

void ItemTimerFeature::OnLostDevice() {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_iconTexCache.clear();
    g_texMain      = {};
    g_texUiObj06   = {};
    g_texDetailTip = {};
}

void ItemTimerFeature::Shutdown() {
    std::lock_guard<std::mutex> lock(g_mutex);
    SaveToFileLocked();
    g_iconTexCache.clear();
    g_itemNameCache.clear();
    g_texMain      = {};
    g_texUiObj06   = {};
    g_texDetailTip = {};
    g_currentChar.clear();
    g_storagePath.clear();
    g_wndOpen             = false;
    g_helpOpen            = false;
    g_carryingSkillIcon   = false;
    g_carryOriginShortcut = -1;
    g_wndLayout           = {};
    g_spellLayout         = {};
    for (auto& v : g_shortcutViews) v = {};
}

void ItemTimerFeature::CollectOverlayOccluderRect(void* outRectI32Vec) {
    if (!outRectI32Vec) return;
    std::lock_guard<std::mutex> lock(g_mutex);
    if (g_wndLayout.visible) {
        auto* vec = reinterpret_cast<std::vector<gf::RectI32>*>(outRectI32Vec);
        if (!g_wndLayout.renderVisibleClips.empty()) {
            vec->insert(vec->end(),
                        g_wndLayout.renderVisibleClips.begin(),
                        g_wndLayout.renderVisibleClips.end());
        }
        if (g_wndLayout.helpVisible && !g_wndLayout.helpVisibleClips.empty()) {
            vec->insert(vec->end(),
                        g_wndLayout.helpVisibleClips.begin(),
                        g_wndLayout.helpVisibleClips.end());
        }
    }
}

void ItemTimerFeature::GetInputSuppression(int32_t mouseX, int32_t mouseY, bool dragging,
                                           bool& outSuppressLmb, bool& outSuppressRmb,
                                           bool& outSuppressKeyboard, bool& outHandledDragDrop) {
    outSuppressLmb      = false;
    outSuppressRmb      = false;
    outSuppressKeyboard = false;
    outHandledDragDrop  = false;

    std::lock_guard<std::mutex> lock(g_mutex);
    const bool overTimerWnd = IsTimerWndHitAtPoint(g_wndLayout, mouseX, mouseY);
    const bool overSpell    = g_spellLayout.visible &&
                              g_spellLayout.cardRect.contains(mouseX, mouseY) &&
                              !IsPointInRects(g_spellLayout.occluders, mouseX, mouseY);

    bool overEquippedShortcut = false;
    for (const auto& sv : g_shortcutViews) {
        if (sv.visible && sv.rect.contains(mouseX, mouseY) && !IsPointInRects(sv.occluders, mouseX, mouseY)) {
            overEquippedShortcut = true;
            break;
        }
    }

    outSuppressKeyboard = (g_focusedRow >= 0 && g_wndLayout.visible);

    uint8_t* diMouse = *reinterpret_cast<uint8_t* const*>(gf::addr::g_pDiMouseObj);
    const bool lmbJustReleased = gf::IsValidPtr(diMouse) && (diMouse[0x81] == 0) && (diMouse[0x83] != 0);

    // Handle drop of a Mochila item onto our timer window.
    if (dragging && overTimerWnd && lmbJustReleased) {
        HandleDropAtPointLocked(mouseX, mouseY);
        g_swallowLUp       = true;
        outHandledDragDrop = true;
        outSuppressLmb     = true;
        return;
    }

    // If a Mochila item or native skill is dropped onto our occupied shortcut slot, vacate it so the game takes over.
    if (dragging && overEquippedShortcut && lmbJustReleased) {
        const int hitIdx = FindShortcutSlotUnderPointLocked(mouseX, mouseY);
        if (hitIdx >= 0 && g_shortcutSlots[static_cast<size_t>(hitIdx)]) {
            g_shortcutSlots[static_cast<size_t>(hitIdx)] = false;
            g_shortcutViews[static_cast<size_t>(hitIdx)] = {};
            SaveToFileLocked();
        }
        return;
    }

    const uint32_t now = GetTickCount();
    const bool lmbCooldownActive = static_cast<int32_t>(g_suppressLmbUntilTick - now) > 0;
    const bool rmbCooldownActive = static_cast<int32_t>(g_suppressRmbUntilTick - now) > 0;

    if (g_carryingSkillIcon || g_swallowLUp || lmbCooldownActive) {
        outSuppressLmb = true;
        outSuppressRmb = true;
        return;
    }

    if (overTimerWnd) {
        if (!dragging || g_draggingWnd) {
            outSuppressLmb = true;
        }
        outSuppressRmb = true;
    } else if (overSpell && !dragging) {
        outSuppressLmb = true;
        outSuppressRmb = true;
    } else if ((overEquippedShortcut || g_swallowRUp || rmbCooldownActive) && !dragging) {
        if (overEquippedShortcut) {
            outSuppressLmb = true;
        }
        outSuppressRmb = true;
    }
}

bool ItemTimerFeature::OnWndProc(HWND /*hWnd*/, UINT msg, WPARAM wParam, LPARAM lParam, LRESULT& outResult) {
    std::lock_guard<std::mutex> lock(g_mutex);

    if (msg == WM_KILLFOCUS || msg == WM_CAPTURECHANGED) {
        g_draggingWnd         = false;
        g_carryingSkillIcon   = false;
        g_carryOriginShortcut = -1;
        g_focusedRow          = -1;
        g_helpBtnPressed      = false;
        g_helpClosePressed    = false;
        g_closePressed        = false;
        g_resetPressed        = false;
        g_fClosePressed       = false;
        g_swallowLUp          = false;
        g_swallowRUp          = false;
        return false;
    }

    int32_t mx = 0, my = 0;
    {
        int vpW = 0, vpH = 0;
        dx9::GetViewportSize(vpW, vpH);
        const int rawX = static_cast<int>(static_cast<short>(LOWORD(lParam)));
        const int rawY = static_cast<int>(static_cast<short>(HIWORD(lParam)));
        RECT rc{};
        HWND hGame = dx9::GetGameHwnd();
        if (hGame && GetClientRect(hGame, &rc) && (rc.right - rc.left) > 0 && (rc.bottom - rc.top) > 0 &&
            vpW > 0 && vpH > 0) {
            mx = static_cast<int32_t>((static_cast<long long>(rawX) * vpW) / (rc.right - rc.left));
            my = static_cast<int32_t>((static_cast<long long>(rawY) * vpH) / (rc.bottom - rc.top));
        } else {
            mx = rawX;
            my = rawY;
        }
    }

    if (msg == WM_LBUTTONUP) {
        g_draggingWnd = false;

        // Dropping Mochila item onto our timer window.
        if (gf::IsUiDragging() && IsTimerWndHitAtPoint(g_wndLayout, mx, my)) {
            HandleDropAtPointLocked(mx, my);
            g_closePressed  = false;
            g_resetPressed  = false;
            g_fClosePressed = false;
            g_swallowLUp    = false;
            outResult       = 0;
            return true;
        }

        // Finishing carry/drag of our skill icon onto a Menu/ShortcutBar slot.
        if (g_carryingSkillIcon) {
            const int scIdx = FindShortcutSlotUnderPointLocked(mx, my);
            const int32_t dx = std::abs(mx - g_carryStartX);
            const int32_t dy = std::abs(my - g_carryStartY);
            const bool shortClick = (dx <= 6 && dy <= 6);
            const bool stillOnCard = (g_carryOriginShortcut < 0) && g_spellLayout.visible &&
                                     g_spellLayout.cardRect.contains(mx, my);
            const bool clickedOriginHotbar = (g_carryOriginShortcut >= 0) && (scIdx == g_carryOriginShortcut) && shortClick;

            if (stillOnCard || clickedOriginHotbar || (scIdx < 0 && shortClick)) {
                // Initial click-pick (from card 5008 or hotbar slot): keep icon attached to cursor for next click.
                g_swallowLUp           = false;
                g_suppressLmbUntilTick = GetTickCount() + 140u;
                outResult              = 0;
                return true;
            }
            if (scIdx >= 0) {
                g_shortcutSlots[static_cast<size_t>(scIdx)] = true;
                g_carryingSkillIcon    = false;
                g_carryOriginShortcut  = -1;
                g_swallowLUp           = false;
                g_suppressLmbUntilTick = GetTickCount() + 160u;
                SaveToFileLocked();
                celog::Write("ItemTimer docked at hotbar idx=%d", scIdx);
                outResult = 0;
                return true;
            }
            g_carryingSkillIcon    = false;
            g_carryOriginShortcut  = -1;
            g_swallowLUp           = false;
            g_suppressLmbUntilTick = GetTickCount() + 160u;
            outResult              = 0;
            return true;
        }

        const bool wasHelpBtn   = g_helpBtnPressed;
        const bool wasHelpClose = g_helpClosePressed;
        const bool wasClose     = g_closePressed;
        const bool wasReset     = g_resetPressed;
        const bool wasFClose    = g_fClosePressed;
        g_helpBtnPressed   = false;
        g_helpClosePressed = false;
        g_closePressed     = false;
        g_resetPressed     = false;
        g_fClosePressed    = false;

        if (IsTimerWndHitAtPoint(g_wndLayout, mx, my)) {
            if (wasHelpBtn && g_wndLayout.helpBtnRect.contains(mx, my)) {
                g_helpOpen = !g_helpOpen;
            } else if (wasHelpClose && IsHelpWndHitAtPoint(g_wndLayout, mx, my) &&
                       g_wndLayout.helpCloseBtnRect.contains(mx, my)) {
                g_helpOpen = false;
            } else if ((wasClose && g_wndLayout.closeBtnRect.contains(mx, my)) ||
                       (wasFClose && g_wndLayout.footerCloseBtnRect.contains(mx, my))) {
                g_wndOpen    = false;
                g_helpOpen   = false;
                g_focusedRow = -1;
            } else if (wasReset && g_wndLayout.resetBtnRect.contains(mx, my)) {
                ResetAllRowRuntimesLocked(GetTickCount());
            }
        }

        if (wasHelpBtn || wasHelpClose || wasClose || wasReset || wasFClose || g_swallowLUp) {
            g_swallowLUp           = false;
            g_suppressLmbUntilTick = GetTickCount() + 120u;
            outResult              = 0;
            return true;
        }
        return false;
    }

    if (msg == WM_RBUTTONUP) {
        if (g_swallowRUp) {
            g_swallowRUp           = false;
            g_suppressRmbUntilTick = GetTickCount() + 120u;
            outResult              = 0;
            return true;
        }
        return false;
    }

    // Numeric interval input when focused
    if (g_focusedRow >= 0 && g_focusedRow < kNumRows && g_wndLayout.visible) {
        if (msg == WM_KEYDOWN || msg == WM_SYSKEYDOWN || msg == WM_KEYUP || msg == WM_SYSKEYUP ||
            msg == WM_CHAR || msg == WM_SYSCHAR) {
            if (msg == WM_SYSKEYDOWN && wParam == VK_F4 && (GetAsyncKeyState(VK_MENU) & 0x8000) != 0) {
                return false;
            }
            auto& row = g_rows[g_focusedRow];
            if (row.caretPos > row.editText.size()) row.caretPos = row.editText.size();

            if (msg == WM_KEYDOWN) {
                if (wParam == VK_ESCAPE || wParam == VK_RETURN) {
                    row.intervalSec    = ParseIntervalText(row.editText);
                    row.editText       = FormatSecondsText(row.intervalSec);
                    row.caretPos       = row.editText.size();
                    row.nextCol        = 0;
                    row.sequenceActive = false;
                    row.pendingVerify  = false;
                    row.retrying       = false;
                    row.nextTryTick    = GetTickCount() + row.intervalSec * 1000u;
                    g_focusedRow    = -1;
                    SaveToFileLocked();
                } else if (wParam == VK_BACK) {
                    if (row.caretPos > 0) {
                        row.editText.erase(row.caretPos - 1, 1);
                        --row.caretPos;
                    }
                } else if (wParam == VK_DELETE) {
                    if (row.caretPos < row.editText.size()) {
                        row.editText.erase(row.caretPos, 1);
                    }
                } else if (wParam == VK_LEFT) {
                    if (row.caretPos > 0) --row.caretPos;
                } else if (wParam == VK_RIGHT) {
                    if (row.caretPos < row.editText.size()) ++row.caretPos;
                } else if (wParam == VK_HOME) {
                    row.caretPos = 0;
                } else if (wParam == VK_END) {
                    row.caretPos = row.editText.size();
                }
            } else if (msg == WM_CHAR) {
                const bool isDigitOrColon = (wParam >= L'0' && wParam <= L'9') || (wParam == L':');
                if (isDigitOrColon && row.editText.size() < kMaxIntervalChars) {
                    row.editText.insert(row.caretPos, 1, static_cast<wchar_t>(wParam));
                    ++row.caretPos;
                    row.intervalSec = ParseIntervalText(row.editText);
                    SaveToFileLocked();
                }
            }
            outResult = 0;
            return true;
        }
    }

    if (msg == WM_KEYDOWN && wParam == VK_ESCAPE) {
        if (g_carryingSkillIcon) {
            g_carryingSkillIcon    = false;
            g_carryOriginShortcut  = -1;
            g_suppressLmbUntilTick = GetTickCount() + 140u;
            outResult = 0;
            return true;
        }
        if (g_helpOpen && g_wndLayout.visible) {
            g_helpOpen = false;
            outResult  = 0;
            return true;
        }
        if (g_wndOpen && g_wndLayout.visible) {
            g_wndOpen    = false;
            g_helpOpen   = false;
            g_focusedRow = -1;
            outResult    = 0;
            return true;
        }
    }

    if (msg == WM_MOUSEMOVE) {
        if (g_draggingWnd && g_wndLayout.visible) {
            if ((wParam & MK_LBUTTON) == 0) {
                g_draggingWnd = false;
                SaveToFileLocked();
                return false;
            }
            int vpW = 0, vpH = 0;
            dx9::GetViewportSize(vpW, vpH);
            g_wndX = (std::max)(4, (std::min)(vpW - kWndWidth - 4, mx - g_dragOffsetX));
            g_wndY = (std::max)(4, (std::min)(vpH - kWndHeight - 4, my - g_dragOffsetY));
            SaveToFileLocked();
            outResult = 0;
            return true;
        }
        return false;
    }

    if (msg == WM_LBUTTONDOWN || msg == WM_LBUTTONDBLCLK) {
        // Commit previous interval edit if clicking away.
        if (g_focusedRow >= 0 && g_focusedRow < kNumRows) {
            auto& prev = g_rows[g_focusedRow];
            prev.intervalSec = ParseIntervalText(prev.editText);
            prev.editText    = FormatSecondsText(prev.intervalSec);
            prev.caretPos    = prev.editText.size();
            SaveToFileLocked();
        }
        g_focusedRow = -1;

        // Place carried skill icon onto a ShortcutBar slot or cancel without moving player.
        if (g_carryingSkillIcon) {
            const int scIdx = FindShortcutSlotUnderPointLocked(mx, my);
            if (scIdx >= 0) {
                g_shortcutSlots[static_cast<size_t>(scIdx)] = true;
                SaveToFileLocked();
                celog::Write("ItemTimer docked via click at hotbar idx=%d", scIdx);
            }
            g_carryingSkillIcon    = false;
            g_carryOriginShortcut  = -1;
            g_swallowLUp           = true;
            g_suppressLmbUntilTick = GetTickCount() + 260u;
            outResult              = 0;
            return true;
        }

        // 1. Inside visible part of our timer window or help popup (brings it to front).
        if (IsTimerWndHitAtPoint(g_wndLayout, mx, my)) {
            if (msg == WM_LBUTTONDOWN) {
                BringTimerWndToFrontLocked();
                if (IsHelpWndHitAtPoint(g_wndLayout, mx, my)) {
                    if (g_wndLayout.helpCloseBtnRect.contains(mx, my)) {
                        g_helpClosePressed = true;
                    }
                } else if (g_wndLayout.helpBtnRect.contains(mx, my)) {
                    g_helpBtnPressed = true;
                } else if (g_wndLayout.closeBtnRect.contains(mx, my)) {
                    g_closePressed = true;
                } else if (g_wndLayout.footerCloseBtnRect.contains(mx, my)) {
                    g_fClosePressed = true;
                } else if (g_wndLayout.resetBtnRect.contains(mx, my)) {
                    g_resetPressed = true;
                } else if (g_wndLayout.titleBarRect.contains(mx, my)) {
                    g_draggingWnd = true;
                    g_dragOffsetX = mx - g_wndLayout.wndRect.left;
                    g_dragOffsetY = my - g_wndLayout.wndRect.top;
                } else {
                    for (int r = 0; r < kNumRows; ++r) {
                        const auto& rl = g_wndLayout.rows[r];
                        if (rl.checkHitRect.contains(mx, my)) {
                            g_rows[r].enabled = !g_rows[r].enabled;
                            if (g_rows[r].enabled) {
                                ResetRowRuntime(g_rows[r], GetTickCount());
                            }
                            SaveToFileLocked();
                            break;
                        }
                        if (rl.inputRect.contains(mx, my)) {
                            g_focusedRow       = r;
                            g_rows[r].caretPos = g_rows[r].editText.size();
                            break;
                        }
                    }
                }
            }
            g_swallowLUp           = true;
            g_suppressLmbUntilTick = GetTickCount() + 200u;
            outResult              = 0;
            return true;
        }

        // 2. Left click on custom skill card 5008 picks up the skill icon onto the mouse cursor (like Potion Aid).
        if (!gf::IsUiDragging() && g_spellLayout.visible &&
            g_spellLayout.cardRect.contains(mx, my) &&
            !IsPointInRects(g_spellLayout.occluders, mx, my)) {
            PromoteClickedNativeWindowAboveTimerLocked(mx, my);
            if (msg == WM_LBUTTONDOWN) {
                g_carryingSkillIcon    = true;
                g_carryOriginShortcut  = -1;
                g_carryStartX          = mx;
                g_carryStartY          = my;
                g_suppressLmbUntilTick = GetTickCount() + 240u;
            }
            g_swallowLUp = true;
            outResult    = 0;
            return true;
        }

        // 3. Left click on an equipped Menu/ShortcutBar slot picks the skill back up onto the mouse cursor.
        if (!gf::IsUiDragging()) {
            for (int i = 0; i < kNumShortcutSlots; ++i) {
                const auto& sv = g_shortcutViews[static_cast<size_t>(i)];
                if (sv.visible && sv.rect.contains(mx, my) && !IsPointInRects(sv.occluders, mx, my)) {
                    if (msg == WM_LBUTTONDOWN) {
                        g_shortcutSlots[static_cast<size_t>(i)] = false;
                        g_shortcutViews[static_cast<size_t>(i)] = {};
                        SaveToFileLocked();

                        g_carryingSkillIcon    = true;
                        g_carryOriginShortcut  = i;
                        g_carryStartX          = mx;
                        g_carryStartY          = my;
                        g_suppressLmbUntilTick = GetTickCount() + 240u;
                    }
                    g_swallowLUp = true;
                    outResult    = 0;
                    return true;
                }
            }
        }

        // 4. Click outside our window: promote any native window clicked under (mx, my) above us in Z-order.
        if (g_wndLayout.visible) {
            PromoteClickedNativeWindowAboveTimerLocked(mx, my);
        }
        return false;
    }

    if (msg == WM_RBUTTONDOWN || msg == WM_RBUTTONDBLCLK) {
        g_focusedRow = -1;

        if (g_carryingSkillIcon) {
            g_carryingSkillIcon   = false;
            g_carryOriginShortcut = -1;
            g_swallowRUp          = true;
            outResult             = 0;
            return true;
        }

        if (IsTimerWndHitAtPoint(g_wndLayout, mx, my)) {
            if (msg == WM_RBUTTONDOWN) {
                BringTimerWndToFrontLocked();
                for (int r = 0; r < kNumRows; ++r) {
                    for (int c = 0; c < kNumCols; ++c) {
                        if (g_wndLayout.rows[r].slotRects[c].contains(mx, my)) {
                            if (g_rows[r].slots[c].itemId != 0) {
                                g_rows[r].slots[c].itemId = 0;
                                ResetRowRuntime(g_rows[r], GetTickCount());
                                SaveToFileLocked();
                            }
                            g_swallowRUp = true;
                            outResult    = 0;
                            return true;
                        }
                    }
                }
            }
            g_swallowRUp = true;
            outResult    = 0;
            return true;
        }

        // Right click on custom skill card 5008 opens/closes the configuration window (like Potion Aid).
        if (g_spellLayout.visible && g_spellLayout.cardRect.contains(mx, my) &&
            !IsPointInRects(g_spellLayout.occluders, mx, my)) {
            if (msg == WM_RBUTTONDOWN) {
                ToggleTimerWindowLocked();
            }
            g_swallowRUp = true;
            outResult    = 0;
            return true;
        }

        // Right click on equipped Menu/ShortcutBar slot opens/closes configuration window once (same as hotkey).
        for (int i = 0; i < kNumShortcutSlots; ++i) {
            const auto& sv = g_shortcutViews[static_cast<size_t>(i)];
            if (sv.visible && sv.rect.contains(mx, my) && !IsPointInRects(sv.occluders, mx, my)) {
                if (msg == WM_RBUTTONDOWN) {
                    const uint32_t now = GetTickCount();
                    ToggleTimerWindowLocked();
                    g_lastRmbHotbarTick    = now;
                    g_suppressRmbUntilTick = now + 250u;
                }
                g_swallowRUp = true;
                outResult    = 0;
                return true;
            }
        }

        if (g_wndLayout.visible) {
            PromoteClickedNativeWindowAboveTimerLocked(mx, my);
        }
        return false;
    }

    return false;
}

} // namespace feat
