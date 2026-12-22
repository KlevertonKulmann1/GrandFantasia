#include "CoopArenaHudFeature.hpp"
#include "D3D9Hook.hpp"
#include "GameStructs.hpp"
#include "HookEngine.hpp"
#include "Logger.hpp"
#include "UIRenderer.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace feat {
namespace {

// Verified GrandFantasia.exe (v750, fixed ImageBase 0x400000) addresses.
constexpr uintptr_t kFnAddScreenMessage = 0x810c80; // void __thiscall CScreenMessageWnd::AddMessage(uint32_t msgType, const char* text, uint32_t flag)
constexpr uintptr_t kVtblRadarWnd       = 0x00D08C2Cu;
constexpr uint32_t  kHudMsgType         = 99u;
constexpr DWORD     kPacketTimeoutMs    = 9000u;

// Texture atlas source coordinates in CoopArenaHudSprites.hpp (1024x1024).
constexpr int kBookSrcW      = 670;
constexpr int kBookSrcH      = 491;
constexpr int kReducedSrcX   = 0;
constexpr int kReducedSrcY   = 504;
constexpr int kReducedSrcW   = 250;
constexpr int kReducedSrcH   = 295;
constexpr int kLightBarSrcX  = 256;
constexpr int kLightBarSrcY  = 504;
constexpr int kLightBarSrcW  = 232;
constexpr int kLightBarSrcH  = 33;
constexpr int kDarkSSrcX     = 256;
constexpr int kDarkSSrcY     = 542;
constexpr int kDarkSSrcW     = 37;
constexpr int kDarkSSrcH     = 18;
constexpr int kDarkM2SrcX    = 340;
constexpr int kDarkM2SrcY    = 542;
constexpr int kDarkM2SrcW    = 61;
constexpr int kDarkM2SrcH    = 18;
constexpr int kDarkLSrcX     = 406;
constexpr int kDarkLSrcY     = 542;
constexpr int kDarkLSrcW     = 79;
constexpr int kDarkLSrcH     = 18;
constexpr int kPlusBtnSrcX   = 256;
constexpr int kPlusBtnSrcY   = 565;
constexpr int kMinusBtnSrcX  = 256;
constexpr int kMinusBtnSrcY  = 585;
constexpr int kBtnSize       = 18;
constexpr int kSlotSrcX      = 256;
constexpr int kSlotSrcY      = 610;
constexpr int kSlotSrcW      = 220;
constexpr int kSlotSrcH      = 38;
constexpr int kCityAtlasX    = 674;
constexpr int kCityAtlasStepY = 306;
constexpr int kCitySrcW      = 228;
constexpr int kCitySrcH      = 304;

constexpr int kVisibleEnemySlots = 5;
constexpr int kMobIconPoolId     = 0x10; // .\ui\uiicon\

struct CoopEnemyEntry {
    std::string  iconStem;
    std::wstring name;
    int          alive = 0;
    int          total = 0;
    int          kind  = 0;  // 0=Comum, 1=Elite, 2=Chefe
    int          hpPct = -1; // -1 for non-boss, 0..100 for boss
};

struct CoopPlayerDmgEntry {
    std::wstring name;
    uint64_t     dmg = 0;
};

struct CoopHudData {
    bool                          active = false;
    DWORD                         lastPktTick = 0;
    int                           nodeId = 0;
    int                           cityIdx = 0;   // 0=Kaslow, 1=Ilya, 2=Jale
    bool                          inferno = false;
    std::wstring                  tierName;
    int                           phase = 0;     // 0=wait,1=wave,2=prep,3=boss_warn,4=boss,5=win,6=fail,7=end
    int                           waveCur = 0;
    int                           waveMax = 5;
    int                           remSec = 0;
    int                           heroes = 0;
    int                           waveReward = 0;
    uint64_t                      acquiredHearts = 0;
    int                           suppressedPct = 0;
    int                           killRatePct = 0;
    std::wstring                  mvpName;
    uint64_t                      mvpDmg = 0;
    uint64_t                      mvpKills = 0;
    std::wstring                  topDmgName;
    uint64_t                      topDmgVal = 0;
    std::vector<CoopPlayerDmgEntry> playerDmgs;
    std::vector<CoopEnemyEntry>   enemies;
};

struct MobTexEntry {
    bool               attempted = false;
    IDirect3DTexture9* tex       = nullptr;
};

struct NativeUiTex {
    bool               attempted = false;
    IDirect3DTexture9* tex       = nullptr;
    float              w         = 0.0f;
    float              h         = 0.0f;
};

struct HudTooltipInfo {
    bool                     active = false;
    int32_t                  cursorX = 0;
    int32_t                  cursorY = 0;
    std::wstring             title;
    std::vector<std::wstring> lines;
};

struct HudLayout {
    bool                     visible = false;
    bool                     reduced = false;
    float                    scale = 1.0f;
    gf::RectI32              wndRect{};
    gf::RectI32              titleBarRect{};
    gf::RectI32              toggleBtnRect{};
    gf::RectI32              enemyBoxRect{};
    gf::RectI32              scrollTrackRect{};
    gf::RectI32              scrollThumbRect{};
    std::array<gf::RectI32, kVisibleEnemySlots> enemyRowRects{};
    std::array<int, kVisibleEnemySlots>         enemyDataIndices{{-1, -1, -1, -1, -1}};
    gf::RectI32              maiorDanoRect{};
    gf::RectI32              mvpRect{};
    gf::RectI32              supprRect{};
    std::vector<gf::RectI32> hitOccluders;
    std::vector<gf::RectI32> renderVisibleClips;
};

using AddScreenMessageFn = void (__thiscall*)(void* thisPtr, uint32_t msgType, const char* text, uint32_t flag);

hook::InlineHook           g_hkAddScreenMessage{};
AddScreenMessageFn         g_origAddScreenMessage = nullptr;

std::mutex                 g_mutex;
CoopHudData                g_data{};
HudLayout                  g_layout{};
std::string                g_loadedCharKey;
bool                       g_modeInitialized = false;
bool                       g_reduced = false;
int32_t                    g_bookX = -1;
int32_t                    g_bookY = -1;
int32_t                    g_reducedX = -1;
int32_t                    g_reducedY = -1;
int                        g_scrollOffset = 0;
bool                       g_draggingWnd = false;
int32_t                    g_dragOffsetX = 0;
int32_t                    g_dragOffsetY = 0;
bool                       g_togglePressed = false;
bool                       g_draggingScroll = false;
int                        g_scrollGrabDy = 0;
DWORD                      g_suppressUntilTick = 0;

std::vector<const uint8_t*> g_aboveRoots;
std::vector<const uint8_t*> g_lastVecSnapshot;

std::unordered_map<std::string, MobTexEntry> g_mobTexCache;
NativeUiTex                g_texDetailTip{};

// ---------------------------------------------------------------------------
// String / Formatting Helpers
// ---------------------------------------------------------------------------
std::wstring Cp1252ToWide(const std::string& s) {
    if (s.empty()) return L"";
    const int needed = MultiByteToWideChar(1252, 0, s.c_str(), static_cast<int>(s.size()), nullptr, 0);
    if (needed <= 0) return L"";
    std::wstring out(static_cast<size_t>(needed), L'\0');
    MultiByteToWideChar(1252, 0, s.c_str(), static_cast<int>(s.size()), &out[0], needed);
    return out;
}

std::string SanitizeCharName(const std::string& raw) {
    std::string out;
    out.reserve(raw.size());
    for (unsigned char c : raw) {
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
            (c >= '0' && c <= '9') || c == '_' || c == '-') {
            out.push_back(static_cast<char>(c));
        } else {
            out.push_back('_');
        }
    }
    return out.empty() ? std::string("Default") : out;
}

std::string GetIniPathForChar(const std::string& charKey) {
    char exePath[MAX_PATH]{};
    GetModuleFileNameA(nullptr, exePath, MAX_PATH);
    std::string dir(exePath);
    const size_t pos = dir.find_last_of("\\/");
    if (pos != std::string::npos) {
        dir.resize(pos + 1);
    } else {
        dir.clear();
    }
    return dir + "UserSetting\\CoopArenaHud_" + SanitizeCharName(charKey) + ".ini";
}

void LoadSettingsForCharLocked() {
    const char* rawName = gf::GetLocalPlayerName();
    if (!rawName || rawName[0] == '\0') return;
    const std::string charName(rawName);
    if (g_loadedCharKey == charName) return;

    g_loadedCharKey = charName;
    g_bookX = -1;
    g_bookY = -1;
    g_reducedX = -1;
    g_reducedY = -1;
    g_modeInitialized = false;
    g_reduced = false;

    const std::string iniPath = GetIniPathForChar(charName);
    const int red = GetPrivateProfileIntA("HUD", "Reduced", -1, iniPath.c_str());
    if (red == 0 || red == 1) {
        g_reduced = (red != 0);
        g_modeInitialized = true;
    }
    g_bookX    = static_cast<int32_t>(GetPrivateProfileIntA("HUD", "BookX", -1, iniPath.c_str()));
    g_bookY    = static_cast<int32_t>(GetPrivateProfileIntA("HUD", "BookY", -1, iniPath.c_str()));
    g_reducedX = static_cast<int32_t>(GetPrivateProfileIntA("HUD", "ReducedX", -1, iniPath.c_str()));
    g_reducedY = static_cast<int32_t>(GetPrivateProfileIntA("HUD", "ReducedY", -1, iniPath.c_str()));
}

void SaveSettingsLocked() {
    if (g_loadedCharKey.empty()) return;
    const std::string iniPath = GetIniPathForChar(g_loadedCharKey);
    const size_t slash = iniPath.find_last_of("\\/");
    if (slash != std::string::npos) {
        CreateDirectoryA(iniPath.substr(0, slash).c_str(), nullptr);
    }
    char buf[32]{};
    std::snprintf(buf, sizeof(buf), "%d", g_reduced ? 1 : 0);
    WritePrivateProfileStringA("HUD", "Reduced", buf, iniPath.c_str());
    std::snprintf(buf, sizeof(buf), "%d", static_cast<int>(g_bookX));
    WritePrivateProfileStringA("HUD", "BookX", buf, iniPath.c_str());
    std::snprintf(buf, sizeof(buf), "%d", static_cast<int>(g_bookY));
    WritePrivateProfileStringA("HUD", "BookY", buf, iniPath.c_str());
    std::snprintf(buf, sizeof(buf), "%d", static_cast<int>(g_reducedX));
    WritePrivateProfileStringA("HUD", "ReducedX", buf, iniPath.c_str());
    std::snprintf(buf, sizeof(buf), "%d", static_cast<int>(g_reducedY));
    WritePrivateProfileStringA("HUD", "ReducedY", buf, iniPath.c_str());
}

std::wstring FormatCompactValue(uint64_t val) {
    wchar_t buf[32]{};
    if (val >= 1000000000ull) {
        const double d = static_cast<double>(val) / 1000000000.0;
        if (d < 10.0) std::swprintf(buf, 32, L"%.1fB", d);
        else std::swprintf(buf, 32, L"%.0fB", d);
    } else if (val >= 1000000ull) {
        const double d = static_cast<double>(val) / 1000000.0;
        if (d < 10.0) std::swprintf(buf, 32, L"%.1fM", d);
        else std::swprintf(buf, 32, L"%.0fM", d);
    } else if (val >= 10000ull) {
        std::swprintf(buf, 32, L"%lluK", static_cast<unsigned long long>(val / 1000ull));
    } else if (val >= 1000ull) {
        const double d = static_cast<double>(val) / 1000.0;
        std::swprintf(buf, 32, L"%.1fK", d);
    } else {
        std::swprintf(buf, 32, L"%llu", static_cast<unsigned long long>(val));
    }
    return buf;
}

std::wstring FormatGroupedValue(uint64_t val) {
    std::wstring s = std::to_wstring(val);
    std::wstring out;
    int cnt = 0;
    for (int i = static_cast<int>(s.size()) - 1; i >= 0; --i) {
        if (cnt > 0 && (cnt % 3) == 0) out.push_back(L'.');
        out.push_back(s[static_cast<size_t>(i)]);
        ++cnt;
    }
    std::reverse(out.begin(), out.end());
    return out;
}

std::wstring TruncateTextToWidth(const std::wstring& txt, int maxW, bool bold) {
    if (txt.empty() || maxW <= 8) return L"";
    int w = 0, h = 0;
    ui::Renderer::MeasureTextLabel(txt.c_str(), bold, w, h);
    if (w <= maxW) return txt;
    std::wstring trimmed = txt;
    while (trimmed.size() > 1) {
        trimmed.pop_back();
        std::wstring cand = trimmed + L"...";
        ui::Renderer::MeasureTextLabel(cand.c_str(), bold, w, h);
        if (w <= maxW) return cand;
    }
    return L"...";
}

// ---------------------------------------------------------------------------
// Packet Parsing ("COOP1|...")
// ---------------------------------------------------------------------------
std::vector<std::string> SplitString(const std::string& s, char delim) {
    std::vector<std::string> out;
    size_t start = 0;
    for (;;) {
        const size_t pos = s.find(delim, start);
        if (pos == std::string::npos) {
            out.push_back(s.substr(start));
            break;
        }
        out.push_back(s.substr(start, pos - start));
        start = pos + 1;
    }
    return out;
}

bool ParseCoopPacketLocked(const char* rawText) {
    if (!rawText) return false;
    const std::string raw(rawText);
    const std::vector<std::string> f = SplitString(raw, '|');
    if (f.size() < 17 || f[0] != "COOP1") return false;

    const int phase = std::atoi(f[5].c_str());
    g_data.lastPktTick = GetTickCount();
    if (phase == 7) {
        g_data.active = false;
        g_data.phase = 7;
        return true;
    }

    g_data.active = true;
    g_data.nodeId = std::atoi(f[1].c_str());
    g_data.cityIdx = (std::max)(0, (std::min)(2, std::atoi(f[2].c_str())));
    g_data.inferno = (std::atoi(f[3].c_str()) != 0);
    g_data.tierName = Cp1252ToWide(f[4]);
    g_data.phase = phase;

    const auto wparts = SplitString(f[6], '/');
    g_data.waveCur = !wparts.empty() ? std::atoi(wparts[0].c_str()) : 0;
    g_data.waveMax = (wparts.size() >= 2) ? (std::max)(1, std::atoi(wparts[1].c_str())) : 5;

    g_data.remSec         = (std::max)(0, std::atoi(f[7].c_str()));
    g_data.heroes         = (std::max)(0, std::atoi(f[8].c_str()));
    g_data.waveReward     = (std::max)(0, std::atoi(f[9].c_str()));
    g_data.acquiredHearts = std::strtoull(f[10].c_str(), nullptr, 10);
    g_data.suppressedPct  = (std::max)(0, (std::min)(100, std::atoi(f[11].c_str())));
    g_data.killRatePct    = (std::max)(0, (std::min)(100, std::atoi(f[12].c_str())));
    g_data.mvpName        = (f[13] == "-" || f[13].empty()) ? L"-" : Cp1252ToWide(f[13]);
    {
        const size_t colonPos = f[14].find(':');
        if (colonPos != std::string::npos) {
            g_data.mvpDmg   = std::strtoull(f[14].substr(0, colonPos).c_str(), nullptr, 10);
            g_data.mvpKills = std::strtoull(f[14].substr(colonPos + 1).c_str(), nullptr, 10);
        } else {
            g_data.mvpDmg   = std::strtoull(f[14].c_str(), nullptr, 10);
            g_data.mvpKills = 0;
        }
    }

    g_data.playerDmgs.clear();
    g_data.topDmgName = L"-";
    g_data.topDmgVal = g_data.mvpDmg;
    if (!f[15].empty() && f[15] != "-") {
        for (const std::string& item : SplitString(f[15], ',')) {
            const size_t eq = item.find('=');
            if (eq == std::string::npos || eq == 0) continue;
            CoopPlayerDmgEntry e{};
            e.name = Cp1252ToWide(item.substr(0, eq));
            e.dmg  = std::strtoull(item.substr(eq + 1).c_str(), nullptr, 10);
            if (e.dmg >= g_data.topDmgVal) {
                g_data.topDmgVal  = e.dmg;
                g_data.topDmgName = e.name;
            }
            g_data.playerDmgs.push_back(std::move(e));
        }
        std::sort(g_data.playerDmgs.begin(), g_data.playerDmgs.end(),
                  [](const CoopPlayerDmgEntry& a, const CoopPlayerDmgEntry& b) {
                      return a.dmg > b.dmg;
                  });
        if (!g_data.playerDmgs.empty()) {
            g_data.topDmgName = g_data.playerDmgs[0].name;
            g_data.topDmgVal  = g_data.playerDmgs[0].dmg;
        }
    }

    g_data.enemies.clear();
    if (!f[16].empty() && f[16] != "-") {
        for (const std::string& rawEnemy : SplitString(f[16], ';')) {
            const auto ep = SplitString(rawEnemy, ',');
            if (ep.size() < 6) continue;
            CoopEnemyEntry e{};
            e.iconStem = ep[0];
            e.alive    = (std::max)(0, std::atoi(ep[1].c_str()));
            e.total    = (std::max)(0, std::atoi(ep[2].c_str()));
            e.kind     = (std::max)(0, (std::min)(2, std::atoi(ep[3].c_str())));
            e.hpPct    = std::atoi(ep[4].c_str());
            e.name     = Cp1252ToWide(ep[5]);
            g_data.enemies.push_back(std::move(e));
        }
    }
    const int maxScroll = (std::max)(0, static_cast<int>(g_data.enemies.size()) - kVisibleEnemySlots);
    if (g_scrollOffset > maxScroll) g_scrollOffset = maxScroll;
    if (g_scrollOffset < 0) g_scrollOffset = 0;
    return true;
}

void __fastcall HookedAddScreenMessage(void* thisPtr, void* edx, uint32_t msgType, const char* text, uint32_t flag) {
    if (msgType == kHudMsgType && text && std::strncmp(text, "COOP1|", 6) == 0) {
        std::lock_guard<std::mutex> lock(g_mutex);
        ParseCoopPacketLocked(text);
        return;
    }
    if (g_origAddScreenMessage) {
        (void)edx;
        g_origAddScreenMessage(thisPtr, msgType, text, flag);
    }
}

// ---------------------------------------------------------------------------
// Texture Resolvers (Monster Icons pool 0x10 + Native Tooltip BG pool 0x0D)
// ---------------------------------------------------------------------------
IDirect3DTexture9* GetMobIconTex(const std::string& stem) {
    if (stem.empty()) return nullptr;
    auto it = g_mobTexCache.find(stem);
    if (it != g_mobTexCache.end()) {
        return it->second.tex;
    }
    MobTexEntry entry{};
    entry.attempted = true;
    const std::string file = stem + ".dds";
    entry.tex = reinterpret_cast<IDirect3DTexture9*>(gf::ResolvePoolD3D9Texture(kMobIconPoolId, file.c_str()));
    g_mobTexCache.emplace(stem, entry);
    return entry.tex;
}

const NativeUiTex& GetDetailTooltipTex() {
    if (!g_texDetailTip.attempted) {
        g_texDetailTip.attempted = true;
        auto* tex = reinterpret_cast<IDirect3DTexture9*>(gf::ResolveUITexture("Detail_ToolTips_BG.dds"));
        if (tex) {
            D3DSURFACE_DESC desc{};
            if (SUCCEEDED(tex->GetLevelDesc(0, &desc))) {
                g_texDetailTip.tex = tex;
                g_texDetailTip.w   = static_cast<float>(desc.Width);
                g_texDetailTip.h   = static_cast<float>(desc.Height);
            }
        }
    }
    return g_texDetailTip;
}

// ---------------------------------------------------------------------------
// Z-Order / Window Occlusion / Minimap Anchor Helpers
// ---------------------------------------------------------------------------
bool ContainsPtr(const std::vector<const uint8_t*>& v, const uint8_t* p) {
    for (const uint8_t* q : v) {
        if (q == p) return true;
    }
    return false;
}

void PushUniquePtr(std::vector<const uint8_t*>& v, const uint8_t* p) {
    if (p && !ContainsPtr(v, p)) v.push_back(p);
}

bool IsRectIntersecting(const gf::RectI32& a, const gf::RectI32& b) {
    return a.left < b.right && a.right > b.left && a.top < b.bottom && a.bottom > b.top;
}

bool IsPointInRects(const std::vector<gf::RectI32>& rects, int32_t x, int32_t y) {
    for (const auto& r : rects) {
        if (r.contains(x, y)) return true;
    }
    return false;
}

void SubtractRectFromList(std::vector<gf::RectI32>& rects, const gf::RectI32& cut) {
    std::vector<gf::RectI32> next;
    next.reserve(rects.size() + 4);
    for (const auto& r : rects) {
        if (!IsRectIntersecting(r, cut)) {
            next.push_back(r);
            continue;
        }
        if (cut.top > r.top) {
            next.push_back({ r.left, r.top, r.right, cut.top });
        }
        if (cut.bottom < r.bottom) {
            next.push_back({ r.left, cut.bottom, r.right, r.bottom });
        }
        const int32_t midTop = (std::max)(r.top, cut.top);
        const int32_t midBot = (std::min)(r.bottom, cut.bottom);
        if (midBot > midTop) {
            if (cut.left > r.left) {
                next.push_back({ r.left, midTop, cut.left, midBot });
            }
            if (cut.right < r.right) {
                next.push_back({ cut.right, midTop, r.right, midBot });
            }
        }
    }
    rects.swap(next);
}

bool IsFullscreenWindow(const uint8_t* root) {
    gf::RectI32 r{};
    if (!gf::GetBaseWndRect(root, r)) return false;
    int vpW = 0, vpH = 0;
    dx9::GetViewportSize(vpW, vpH);
    return (vpW > 0 && vpH > 0 && r.left <= 4 && r.top <= 4 &&
            r.width() >= vpW - 12 && r.height() >= vpH - 12);
}

void CollectVisibleRectsRecursive(const uint8_t* node, std::vector<gf::RectI32>& out, int depth = 0) {
    if (!gf::IsValidPtr(node) || depth > 8 || !gf::IsBaseWndVisible(node)) return;
    gf::RectI32 r{};
    if (gf::GetBaseWndRect(node, r) && r.width() > 2 && r.height() > 2 && !IsFullscreenWindow(node)) {
        out.push_back(r);
    }
    uint8_t* const* chBeg = nullptr;
    uint8_t* const* chEnd = nullptr;
    if (gf::GetBaseWndChildren(node, chBeg, chEnd)) {
        for (uint8_t* const* it = chBeg; it < chEnd; ++it) {
            CollectVisibleRectsRecursive(*it, out, depth + 1);
        }
    }
}

void AddOccludingWindowRoot(const uint8_t* root, const uint8_t* desktopRoot, std::vector<gf::RectI32>& out) {
    if (!gf::IsValidPtr(root) || root == desktopRoot) return;
    if (!gf::IsBaseWndVisible(root) || IsFullscreenWindow(root)) return;
    gf::RectI32 r{};
    if (gf::GetBaseWndRect(root, r) && r.width() > 2 && r.height() > 2) {
        out.push_back(r);
    }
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

void UpdateWindowZOrderLocked(bool visibleNow) {
    const std::vector<const uint8_t*> cur = GetVisibleMainWindowRoots();
    if (!visibleNow) {
        g_aboveRoots.clear();
        g_lastVecSnapshot = cur;
        return;
    }
    for (auto it = g_aboveRoots.begin(); it != g_aboveRoots.end();) {
        if (!ContainsPtr(cur, *it)) it = g_aboveRoots.erase(it);
        else ++it;
    }
    const uint8_t* prevTop = g_lastVecSnapshot.empty() ? nullptr : g_lastVecSnapshot.back();
    for (const uint8_t* r : cur) {
        if (!ContainsPtr(g_lastVecSnapshot, r)) PushUniquePtr(g_aboveRoots, r);
    }
    if (!cur.empty() && prevTop != nullptr && cur.back() != prevTop && ContainsPtr(cur, prevTop)) {
        bool seenPrev = false;
        for (const uint8_t* r : cur) {
            if (seenPrev) PushUniquePtr(g_aboveRoots, r);
            else if (r == prevTop) seenPrev = true;
        }
        PushUniquePtr(g_aboveRoots, cur.back());
    }
    g_lastVecSnapshot = cur;
}

void PromoteClickedNativeWindowAboveHudLocked(int32_t mx, int32_t my) {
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

void CollectSystemOverlayOccluders(bool includeDragIcon, std::vector<gf::RectI32>& out) {
    const uint8_t* desktopRoot = *reinterpret_cast<const uint8_t* const*>(gf::addr::g_pRootWnd);

    auto* const* ovBegin = *reinterpret_cast<uint8_t* const* const*>(gf::addr::g_uiOverlayVecBegin);
    auto* const* ovEnd   = *reinterpret_cast<uint8_t* const* const*>(gf::addr::g_uiOverlayVecEnd);
    if (gf::IsValidPtr(ovBegin) && gf::IsValidPtr(ovEnd) && ovEnd >= ovBegin) {
        const std::ptrdiff_t count = ovEnd - ovBegin;
        if (count > 0 && count <= 256) {
            for (std::ptrdiff_t i = 0; i < count; ++i) {
                uint8_t* win = ovBegin[i];
                if (!gf::IsValidPtr(win) || gf::IsPermanentHudDialog(win)) continue;
                AddOccludingWindowRoot(gf::GetBaseWndRoot(win), desktopRoot, out);
            }
        }
    }

    const uint8_t* topWnd = *reinterpret_cast<const uint8_t* const*>(gf::addr::g_pTopWnd);
    if (gf::IsValidPtr(topWnd)) AddOccludingWindowRoot(topWnd, desktopRoot, out);

    uint8_t* richTip = *reinterpret_cast<uint8_t* const*>(gf::addr::g_pItemTooltipWnd);
    if (gf::IsValidPtr(richTip)) {
        AddOccludingWindowRoot(gf::GetBaseWndRoot(richTip), desktopRoot, out);
        AddOccludingWindowRoot(*reinterpret_cast<uint8_t* const*>(richTip + 0xA8), desktopRoot, out);
    }
    uint8_t* simpleTip = *reinterpret_cast<uint8_t* const*>(gf::addr::g_pSimpleTooltipWnd);
    if (gf::IsValidPtr(simpleTip)) {
        AddOccludingWindowRoot(gf::GetBaseWndRoot(simpleTip), desktopRoot, out);
    }
    if (includeDragIcon) {
        uint8_t* dragMgr = *reinterpret_cast<uint8_t* const*>(gf::addr::g_pDragMgr);
        if (gf::IsValidPtr(dragMgr) && *reinterpret_cast<const uint8_t*>(dragMgr + 0x04) != 0) {
            AddOccludingWindowRoot(*reinterpret_cast<uint8_t* const*>(dragMgr + 0x0C), desktopRoot, out);
        }
    }
}

bool TryGetRadarWndRect(gf::RectI32& outRect) {
    auto scanVec = [&](uintptr_t beginAddr, uintptr_t endAddr) -> bool {
        auto* const* beg = *reinterpret_cast<uint8_t* const* const*>(beginAddr);
        auto* const* end = *reinterpret_cast<uint8_t* const* const*>(endAddr);
        if (!gf::IsValidPtr(beg) || !gf::IsValidPtr(end) || end < beg) return false;
        const std::ptrdiff_t count = end - beg;
        if (count <= 0 || count > 512) return false;
        for (std::ptrdiff_t i = 0; i < count; ++i) {
            uint8_t* win = beg[i];
            if (!gf::IsValidPtr(win)) continue;
            const uintptr_t vtbl = *reinterpret_cast<const uintptr_t*>(win);
            if (vtbl == kVtblRadarWnd) {
                uint8_t* root = gf::GetBaseWndRoot(win);
                if (gf::IsValidPtr(root) && gf::IsBaseWndVisible(root) && gf::GetBaseWndRect(root, outRect)) {
                    if (outRect.width() > 60 && outRect.height() > 60) return true;
                }
            }
        }
        return false;
    };
    return scanVec(gf::addr::g_uiWindowVecBegin, gf::addr::g_uiWindowVecEnd) ||
           scanVec(gf::addr::g_uiOverlayVecBegin, gf::addr::g_uiOverlayVecEnd);
}

// ---------------------------------------------------------------------------
// Layout Computation
// ---------------------------------------------------------------------------
gf::RectI32 ScaleRect(int32_t bx, int32_t by, float sc, float rx, float ry, float rw, float rh) {
    return {
        bx + static_cast<int32_t>(std::lround(rx * sc)),
        by + static_cast<int32_t>(std::lround(ry * sc)),
        bx + static_cast<int32_t>(std::lround((rx + rw) * sc)),
        by + static_cast<int32_t>(std::lround((ry + rh) * sc))
    };
}

HudLayout ComputeHudLayoutLocked(int vpW, int vpH) {
    HudLayout lo{};
    if (!g_data.active || vpW <= 0 || vpH <= 0) return lo;

    const DWORD now = GetTickCount();
    if (static_cast<uint32_t>(now - g_data.lastPktTick) > kPacketTimeoutMs) {
        g_data.active = false;
        return lo;
    }

    if (!g_modeInitialized) {
        g_reduced = (vpW < 1600 || vpH < 900);
        g_modeInitialized = true;
    }

    lo.visible = true;
    lo.reduced = g_reduced;

    float sc = 1.0f;
    if (!g_reduced) {
        const float maxW = static_cast<float>((std::max)(320, vpW - 16)) / static_cast<float>(kBookSrcW);
        const float maxH = static_cast<float>((std::max)(240, vpH - 24)) / static_cast<float>(kBookSrcH);
        sc = (std::min)(1.0f, (std::min)(maxW, maxH));
    }
    lo.scale = sc;

    const int32_t wndW = static_cast<int32_t>(std::lround((g_reduced ? kReducedSrcW : kBookSrcW) * sc));
    const int32_t wndH = static_cast<int32_t>(std::lround((g_reduced ? kReducedSrcH : kBookSrcH) * sc));

    int32_t& posX = g_reduced ? g_reducedX : g_bookX;
    int32_t& posY = g_reduced ? g_reducedY : g_bookY;

    if (posX < 0 || posY < 0) {
        if (g_reduced) {
            gf::RectI32 radar{};
            if (TryGetRadarWndRect(radar)) {
                posX = radar.right - wndW;
                posY = radar.bottom + 6;
            } else {
                posX = vpW - wndW - 12;
                posY = 195;
            }
        } else {
            posX = (vpW - wndW) / 2;
            posY = (std::max)(40, (vpH - wndH) / 2 - 20);
        }
    }
    posX = (std::max)(4, (std::min)(vpW - wndW - 4, posX));
    posY = (std::max)(4, (std::min)(vpH - wndH - 4, posY));

    lo.wndRect = { posX, posY, posX + wndW, posY + wndH };
    lo.titleBarRect = ScaleRect(posX, posY, sc, 0.0f, 0.0f,
                                g_reduced ? static_cast<float>(kReducedSrcW) : static_cast<float>(kBookSrcW),
                                23.0f);
    if (g_reduced) {
        lo.toggleBtnRect = ScaleRect(posX, posY, sc, 228.0f, 2.0f, 18.0f, 18.0f);
        lo.mvpRect       = ScaleRect(posX, posY, sc, 9.0f, 177.0f, 232.0f, 33.0f);
        lo.supprRect     = ScaleRect(posX, posY, sc, 9.0f, 214.0f, 232.0f, 33.0f);
        lo.maiorDanoRect = ScaleRect(posX, posY, sc, 9.0f, 251.0f, 232.0f, 33.0f);
    } else {
        lo.toggleBtnRect = ScaleRect(posX, posY, sc, 647.0f, 2.0f, 18.0f, 18.0f);
        lo.maiorDanoRect = ScaleRect(posX, posY, sc, 370.0f, 187.0f, 255.0f, 33.0f);
        lo.supprRect     = ScaleRect(posX, posY, sc, 370.0f, 222.0f, 255.0f, 23.0f);
        lo.mvpRect       = ScaleRect(posX, posY, sc, 55.0f, 411.0f, 257.0f, 33.0f);
        lo.enemyBoxRect  = ScaleRect(posX, posY, sc, 365.0f, 252.0f, 260.0f, 203.0f);
        lo.scrollTrackRect = ScaleRect(posX, posY, sc, 611.0f, 265.0f, 12.0f, 176.0f);

        const int totalEnemies = static_cast<int>(g_data.enemies.size());
        if (totalEnemies > kVisibleEnemySlots) {
            const int trackH = lo.scrollTrackRect.height();
            const int thumbH = (std::max)(22, (trackH * kVisibleEnemySlots) / totalEnemies);
            const int maxScroll = totalEnemies - kVisibleEnemySlots;
            const int travel = (std::max)(0, trackH - thumbH);
            const int thumbTop = lo.scrollTrackRect.top + (maxScroll > 0 ? (travel * g_scrollOffset) / maxScroll : 0);
            lo.scrollThumbRect = { lo.scrollTrackRect.left + 1, thumbTop, lo.scrollTrackRect.right - 1, thumbTop + thumbH };
        }

        for (int r = 0; r < kVisibleEnemySlots; ++r) {
            const int dataIdx = g_scrollOffset + r;
            if (dataIdx >= 0 && dataIdx < totalEnemies) {
                lo.enemyDataIndices[static_cast<size_t>(r)] = dataIdx;
                lo.enemyRowRects[static_cast<size_t>(r)] = ScaleRect(
                    posX, posY, sc, 378.0f, 258.0f + static_cast<float>(r * 38),
                    static_cast<float>(kSlotSrcW), static_cast<float>(kSlotSrcH));
            }
        }
    }

    const uint8_t* desktopRoot = *reinterpret_cast<const uint8_t* const*>(gf::addr::g_pRootWnd);
    for (const uint8_t* root : g_aboveRoots) {
        AddOccludingWindowRoot(root, desktopRoot, lo.hitOccluders);
    }
    CollectSystemOverlayOccluders(false, lo.hitOccluders);

    std::vector<gf::RectI32> renderOcc = lo.hitOccluders;
    CollectSystemOverlayOccluders(true, renderOcc);

    lo.renderVisibleClips.push_back(lo.wndRect);
    for (const auto& occ : renderOcc) {
        SubtractRectFromList(lo.renderVisibleClips, occ);
        if (lo.renderVisibleClips.empty()) break;
    }

    return lo;
}

bool IsHudHitAtPoint(const HudLayout& lo, int32_t x, int32_t y) {
    return lo.visible && lo.wndRect.contains(x, y) && !IsPointInRects(lo.hitOccluders, x, y);
}

// ---------------------------------------------------------------------------
// Rendering
// ---------------------------------------------------------------------------
std::wstring BuildWindowTitle(const CoopHudData& d) {
    static constexpr const wchar_t* kCities[3] = { L"Kaslow", L"Ilya", L"Jale" };
    const wchar_t* city = kCities[(d.cityIdx >= 0 && d.cityIdx < 3) ? d.cityIdx : 0];
    std::wstring title = std::wstring(city) + L" sob ataque!";
    if (d.inferno) {
        title += L" (INFERNO)";
    } else if (!d.tierName.empty()) {
        title += L" (" + d.tierName + L")";
    }
    return title;
}

std::wstring BuildWaveLabel(const CoopHudData& d) {
    wchar_t buf[48]{};
    switch (d.phase) {
        case 0: std::swprintf(buf, 48, L"PREPARANDO"); break;
        case 2: std::swprintf(buf, 48, L"INTERVALO %d/%d", d.waveCur, d.waveMax); break;
        case 3: std::swprintf(buf, 48, L"CHEFE A CAMINHO"); break;
        case 4: std::swprintf(buf, 48, L"CHEFE %d/%d", d.waveCur, d.waveMax); break;
        case 5: std::swprintf(buf, 48, L"VIT\x00D3RIA!"); break;
        case 6: std::swprintf(buf, 48, L"DERROTA"); break;
        default: std::swprintf(buf, 48, L"ONDA %d/%d", d.waveCur, d.waveMax); break;
    }
    return buf;
}

void DrawLightBarScaled(IDirect3DDevice9* dev, int32_t bx, int32_t by, float sc,
                        float rx, float ry, float rw, float rh) {
    const float x = static_cast<float>(bx) + rx * sc;
    const float y = static_cast<float>(by) + ry * sc;
    const float w = rw * sc;
    const float h = rh * sc;
    const float cap = 16.0f * sc;
    if (w <= cap * 2.0f + 2.0f) {
        ui::Renderer::DrawCoopHudSubRect(dev, x, y, w, h, kLightBarSrcX, kLightBarSrcY, kLightBarSrcW, kLightBarSrcH);
        return;
    }
    ui::Renderer::DrawCoopHudSubRect(dev, x, y, cap, h, kLightBarSrcX, kLightBarSrcY, 16, kLightBarSrcH);
    ui::Renderer::DrawCoopHudSubRect(dev, x + cap, y, w - cap * 2.0f, h, kLightBarSrcX + 16, kLightBarSrcY, kLightBarSrcW - 32, kLightBarSrcH);
    ui::Renderer::DrawCoopHudSubRect(dev, x + w - cap, y, cap, h, kLightBarSrcX + kLightBarSrcW - 16, kLightBarSrcY, 16, kLightBarSrcH);
}

void DrawDarkBadgeAndText(IDirect3DDevice9* dev, float x, float y, float w, float h,
                          int srcX, int srcY, int srcW, int srcH,
                          const wchar_t* text, D3DCOLOR textCol = 0xFFFFFAEEu) {
    ui::Renderer::DrawCoopHudSubRect(dev, x, y, w, h, srcX, srcY, srcW, srcH);
    if (!text || !text[0]) return;
    int tw = 0, th = 0;
    ui::Renderer::MeasureTextLabel(text, false, tw, th);
    const float tx = x + (w - static_cast<float>(tw)) * 0.5f;
    const float ty = y + (h - static_cast<float>(th)) * 0.5f;
    ui::Renderer::DrawTextLabel(dev, text, tx, ty, textCol, false, true);
}

void DrawRowLabelLeft(IDirect3DDevice9* dev, const wchar_t* text, float x, float rowY, float rowH) {
    int tw = 0, th = 0;
    ui::Renderer::MeasureTextLabel(text, false, tw, th);
    const float ty = rowY + (rowH - static_cast<float>(th)) * 0.5f;
    ui::Renderer::DrawTextLabel(dev, text, x, ty, 0xFF3E2D1Eu, false, false);
}

void DrawNativeTooltipBox(IDirect3DDevice9* dev, const HudTooltipInfo& tip, int vpW, int vpH) {
    if (!tip.active || (tip.title.empty() && tip.lines.empty())) return;

    const NativeUiTex& tex = GetDetailTooltipTex();
    int maxW = 0;
    int totalH = 0;
    int titleW = 0, titleH = 0;
    if (!tip.title.empty()) {
        ui::Renderer::MeasureTextLabel(tip.title.c_str(), true, titleW, titleH);
        maxW = titleW;
        totalH += titleH + (tip.lines.empty() ? 0 : 4);
    }
    std::vector<int> lineHs;
    lineHs.reserve(tip.lines.size());
    for (size_t i = 0; i < tip.lines.size(); ++i) {
        int lw = 0, lh = 0;
        ui::Renderer::MeasureTextLabel(tip.lines[i].c_str(), false, lw, lh);
        if (lw > maxW) maxW = lw;
        lineHs.push_back(lh);
        totalH += lh + ((i + 1 < tip.lines.size()) ? 2 : 0);
    }

    const int padX = 11;
    const int padY = 9;
    const int boxW = (std::max)(60, maxW + padX * 2);
    const int boxH = (std::max)(34, totalH + padY * 2);

    int32_t bx = tip.cursorX + 16;
    if (bx + boxW + 4 > vpW) bx = tip.cursorX - boxW - 12;
    if (bx < 4) bx = 4;
    int32_t by = tip.cursorY + 12;
    if (by + boxH + 4 > vpH) by = vpH - boxH - 4;
    if (by < 4) by = 4;

    const float fx = static_cast<float>(bx);
    const float fy = static_cast<float>(by);
    const float fw = static_cast<float>(boxW);
    const float fh = static_cast<float>(boxH);

    if (tex.tex && tex.w >= 43.0f && tex.h >= 42.0f) {
        constexpr float kEdge = 13.0f;
        const float midW = (std::max)(1.0f, fw - kEdge * 2.0f);
        const float midH = (std::max)(1.0f, fh - kEdge * 2.0f);
        ui::Renderer::DrawTextureSubRect(dev, tex.tex, tex.w, tex.h, fx, fy, kEdge, kEdge, 0, 0, 13, 13);
        ui::Renderer::DrawTextureSubRect(dev, tex.tex, tex.w, tex.h, fx + kEdge, fy, midW, kEdge, 14, 0, 15, 13);
        ui::Renderer::DrawTextureSubRect(dev, tex.tex, tex.w, tex.h, fx + kEdge + midW, fy, kEdge, kEdge, 30, 0, 13, 13);
        ui::Renderer::DrawTextureSubRect(dev, tex.tex, tex.w, tex.h, fx, fy + kEdge, kEdge, midH, 0, 14, 13, 14);
        ui::Renderer::DrawTextureSubRect(dev, tex.tex, tex.w, tex.h, fx + kEdge, fy + kEdge, midW, midH, 14, 14, 15, 14);
        ui::Renderer::DrawTextureSubRect(dev, tex.tex, tex.w, tex.h, fx + kEdge + midW, fy + kEdge, kEdge, midH, 30, 14, 13, 14);
        ui::Renderer::DrawTextureSubRect(dev, tex.tex, tex.w, tex.h, fx, fy + kEdge + midH, kEdge, kEdge, 0, 29, 13, 13);
        ui::Renderer::DrawTextureSubRect(dev, tex.tex, tex.w, tex.h, fx + kEdge, fy + kEdge + midH, midW, kEdge, 14, 29, 15, 13);
        ui::Renderer::DrawTextureSubRect(dev, tex.tex, tex.w, tex.h, fx + kEdge + midW, fy + kEdge + midH, kEdge, kEdge, 30, 29, 13, 13);
    } else {
        ui::Renderer::DrawFilledRect(dev, fx, fy, fw, fh, 0xEE181B22u);
        ui::Renderer::DrawRectOutline(dev, fx, fy, fw, fh, 0xFFBBA373u, 1.0f);
    }

    float cy = fy + static_cast<float>(padY);
    if (!tip.title.empty()) {
        ui::Renderer::DrawTextLabel(dev, tip.title.c_str(), fx + static_cast<float>(padX), cy, 0xFFFFDF8Fu, true, false);
        cy += static_cast<float>(titleH + 4);
    }
    for (size_t i = 0; i < tip.lines.size(); ++i) {
        ui::Renderer::DrawTextLabel(dev, tip.lines[i].c_str(), fx + static_cast<float>(padX), cy, 0xFFFFFFFFu, false, false);
        cy += static_cast<float>(lineHs[i] + 2);
    }
}

void FillMvpTooltip(const CoopHudData& d, int32_t mx, int32_t my, HudTooltipInfo& outTip) {
    outTip.active = true;
    outTip.cursorX = mx;
    outTip.cursorY = my;
    outTip.title = L"MVP da Arena";
    if (d.mvpName.empty() || d.mvpName == L"-") {
        outTip.lines.push_back(L"Aguardando abates...");
    } else {
        outTip.lines.push_back(L"Jogador: " + d.mvpName);
        outTip.lines.push_back(L"Abates: " + std::to_wstring(d.mvpKills));
        outTip.lines.push_back(L"Dano causado: " + FormatGroupedValue(d.mvpDmg));
    }
}

void DrawExpandedBook(IDirect3DDevice9* dev, const HudLayout& lo, const CoopHudData& d,
                      int32_t mx, int32_t my, bool pointerValid, HudTooltipInfo& outTip) {
    const int32_t bx = lo.wndRect.left;
    const int32_t by = lo.wndRect.top;
    const float sc = lo.scale;

    // 1. City artwork behind left-page rune window cutout.
    ui::Renderer::DrawCoopHudSubRect(dev,
                                     static_cast<float>(bx) + 72.0f * sc,
                                     static_cast<float>(by) + 70.0f * sc,
                                     static_cast<float>(kCitySrcW) * sc,
                                     static_cast<float>(kCitySrcH) * sc,
                                     kCityAtlasX,
                                     d.cityIdx * kCityAtlasStepY,
                                     kCitySrcW, kCitySrcH);

    // 2. Book frame & parchment.
    ui::Renderer::DrawCoopHudSubRect(dev,
                                     static_cast<float>(bx), static_cast<float>(by),
                                     static_cast<float>(kBookSrcW) * sc,
                                     static_cast<float>(kBookSrcH) * sc,
                                     0, 0, kBookSrcW, kBookSrcH);

    // 3. Titlebar text + [-] toggle button (3-state sprite).
    {
        const std::wstring rawTitle = BuildWindowTitle(d);
        const std::wstring title = TruncateTextToWidth(rawTitle, static_cast<int>(580.0f * sc), true);
        ui::Renderer::DrawOutlinedTextLabel(dev, title.c_str(),
                                            static_cast<float>(bx) + 28.0f * sc,
                                            static_cast<float>(by) + 4.0f * sc,
                                            0xFFFFFF00u, 0xEC000000u, true);

        const bool overBtn = pointerValid && lo.toggleBtnRect.contains(mx, my);
        const int st = (overBtn && g_togglePressed) ? 2 : (overBtn ? 1 : 0);
        ui::Renderer::DrawCoopHudSubRect(dev,
                                         static_cast<float>(lo.toggleBtnRect.left),
                                         static_cast<float>(lo.toggleBtnRect.top),
                                         static_cast<float>(lo.toggleBtnRect.width()),
                                         static_cast<float>(lo.toggleBtnRect.height()),
                                         kMinusBtnSrcX + st * kBtnSize, kMinusBtnSrcY, kBtnSize, kBtnSize);
        if (overBtn) {
            outTip.active = true;
            outTip.cursorX = mx;
            outTip.cursorY = my;
            outTip.title = L"Modo Reduzido";
            outTip.lines.push_back(L"Recolhe o livro para o painel compacto.");
        }
    }

    // 4. Right Page: Wave header bar (y=54..77).
    {
        const std::wstring waveTxt = BuildWaveLabel(d);
        wchar_t timeBuf[16]{};
        std::swprintf(timeBuf, 16, L"%02d:%02d", d.remSec / 60, d.remSec % 60);
        int tw = 0, th = 0;
        ui::Renderer::MeasureTextLabel(waveTxt.c_str(), true, tw, th);
        const float rowY = static_cast<float>(by) + 54.0f * sc;
        const float rowH = 23.0f * sc;
        ui::Renderer::DrawTextLabel(dev, waveTxt.c_str(),
                                    static_cast<float>(bx) + 388.0f * sc,
                                    rowY + (rowH - static_cast<float>(th)) * 0.5f,
                                    0xFFFFFAEEu, true, true);
        int timeW = 0, timeH = 0;
        ui::Renderer::MeasureTextLabel(timeBuf, true, timeW, timeH);
        ui::Renderer::DrawTextLabel(dev, timeBuf,
                                    static_cast<float>(bx) + 607.0f * sc - static_cast<float>(timeW),
                                    rowY + (rowH - static_cast<float>(timeH)) * 0.5f,
                                    (d.remSec <= 30 && d.phase != 5 && d.phase != 6) ? 0xFFFF9A80u : 0xFFFFFAEEu,
                                    true, true);
    }

    // 5. Right Page: 4 LightBar stat rows (y=82, 117, 152, 187).
    wchar_t heroesBuf[16]{};
    std::swprintf(heroesBuf, 16, L"%02d", d.heroes);
    wchar_t rewardBuf[16]{};
    std::swprintf(rewardBuf, 16, L"%d", d.waveReward);
    wchar_t pointsBuf[24]{};
    std::swprintf(pointsBuf, 24, L"%llu", static_cast<unsigned long long>(d.acquiredHearts));
    const std::wstring dmgTxt = (d.topDmgVal > 0) ? FormatCompactValue(d.topDmgVal) : L"0";

    struct StatRowDef {
        const wchar_t* label;
        const wchar_t* value;
        int            badgeSrcX;
        int            badgeSrcY;
        int            badgeSrcW;
        int            badgeSrcH;
    };
    const StatRowDef statRows[4] = {
        { L"Her\x00F3is em combate",  heroesBuf,     kDarkSSrcX,  kDarkSSrcY,  kDarkSSrcW,  kDarkSSrcH },
        { L"Recompensa da onda",       rewardBuf,     kDarkM2SrcX, kDarkM2SrcY, kDarkM2SrcW, kDarkM2SrcH },
        { L"Pontos Adquiridos",        pointsBuf,     kDarkLSrcX,  kDarkLSrcY,  kDarkLSrcW,  kDarkLSrcH },
        { L"Maior dano causado",       dmgTxt.c_str(), kDarkM2SrcX, kDarkM2SrcY, kDarkM2SrcW, kDarkM2SrcH },
    };

    for (int i = 0; i < 4; ++i) {
        const float rx = 370.0f;
        const float ry = 82.0f + static_cast<float>(i * 35);
        const float rw = 255.0f;
        const float rh = 33.0f;
        DrawLightBarScaled(dev, bx, by, sc, rx, ry, rw, rh);

        const float absX = static_cast<float>(bx) + rx * sc;
        const float absY = static_cast<float>(by) + ry * sc;
        const float absW = rw * sc;
        const float absH = rh * sc;
        DrawRowLabelLeft(dev, statRows[i].label, absX + 16.0f * sc, absY, absH);

        const float badgeW = static_cast<float>(statRows[i].badgeSrcW) * sc;
        const float badgeH = static_cast<float>(statRows[i].badgeSrcH) * sc;
        const float badgeX = absX + absW - 8.0f * sc - badgeW;
        const float badgeY = absY + (absH - badgeH) * 0.5f;
        DrawDarkBadgeAndText(dev, badgeX, badgeY, badgeW, badgeH,
                             statRows[i].badgeSrcX, statRows[i].badgeSrcY,
                             statRows[i].badgeSrcW, statRows[i].badgeSrcH,
                             statRows[i].value);
    }

    // 6. Right Page: Suppression header bar (y=222..245).
    {
        wchar_t pctBuf[16]{};
        std::swprintf(pctBuf, 16, L"%d%%", d.suppressedPct);
        int lw = 0, lh = 0, pw = 0, ph = 0;
        const wchar_t* supLabel = L"Invas\x00E3o suprimida";
        ui::Renderer::MeasureTextLabel(supLabel, false, lw, lh);
        ui::Renderer::MeasureTextLabel(pctBuf, true, pw, ph);
        const float rowY = static_cast<float>(by) + 222.0f * sc;
        const float rowH = 23.0f * sc;
        ui::Renderer::DrawTextLabel(dev, supLabel,
                                    static_cast<float>(bx) + 388.0f * sc,
                                    rowY + (rowH - static_cast<float>(lh)) * 0.5f,
                                    0xFFFFFAEEu, false, true);
        ui::Renderer::DrawTextLabel(dev, pctBuf,
                                    static_cast<float>(bx) + 607.0f * sc - static_cast<float>(pw),
                                    rowY + (rowH - static_cast<float>(ph)) * 0.5f,
                                    0xFFFFE59Eu, true, true);
    }

    // 7. Right Page: 5 Modular Enemy Slots + Monster Icons + Scrollbar.
    for (int r = 0; r < kVisibleEnemySlots; ++r) {
        const gf::RectI32 slotRect = ScaleRect(bx, by, sc, 378.0f, 258.0f + static_cast<float>(r * 38),
                                               static_cast<float>(kSlotSrcW), static_cast<float>(kSlotSrcH));
        const int dataIdx = lo.enemyDataIndices[static_cast<size_t>(r)];
        const bool hasMob = (dataIdx >= 0 && dataIdx < static_cast<int>(d.enemies.size()));
        const D3DCOLOR frameTint = hasMob ? 0xFFFFFFFFu : 0x88FFFFFFu;
        ui::Renderer::DrawCoopHudSubRect(dev,
                                         static_cast<float>(slotRect.left),
                                         static_cast<float>(slotRect.top),
                                         static_cast<float>(slotRect.width()),
                                         static_cast<float>(slotRect.height()),
                                         kSlotSrcX, kSlotSrcY, kSlotSrcW, kSlotSrcH, frameTint);
        if (!hasMob) continue;

        const auto& mob = d.enemies[static_cast<size_t>(dataIdx)];
        const float sx = static_cast<float>(slotRect.left);
        const float sy = static_cast<float>(slotRect.top);
        const float iconX = sx + 5.0f * sc;
        const float iconY = sy + 4.0f * sc;
        const float iconS = 30.0f * sc;

        IDirect3DTexture9* mobTex = GetMobIconTex(mob.iconStem);
        const D3DCOLOR iconTint = (mob.alive > 0) ? 0xFFFFFFFFu : 0x90808080u;
        if (mobTex) {
            ui::Renderer::DrawTextureRect(dev, mobTex, iconX, iconY, iconS, iconS, iconTint);
        } else {
            ui::Renderer::DrawFilledRect(dev, iconX, iconY, iconS, iconS, 0xCC241C16u);
        }
        if (mob.kind == 2) {
            ui::Renderer::DrawRectOutline(dev, iconX - 1.0f, iconY - 1.0f, iconS + 2.0f, iconS + 2.0f, 0xFFFFC840u, 1.0f);
        } else if (mob.kind == 1) {
            ui::Renderer::DrawRectOutline(dev, iconX - 1.0f, iconY - 1.0f, iconS + 2.0f, iconS + 2.0f, 0xFF70D8FFu, 1.0f);
        }

        const int maxNameW = static_cast<int>(136.0f * sc);
        const std::wstring dispName = TruncateTextToWidth(mob.name, maxNameW, false);
        const D3DCOLOR nameCol = (mob.kind == 2) ? 0xFFFFD878u : (mob.alive > 0 ? 0xFFFFFAEEu : 0xFFB0A89Cu);
        ui::Renderer::DrawTextLabel(dev, dispName.c_str(), sx + 41.0f * sc, sy + 4.0f * sc, nameCol, false, true);

        if (mob.kind == 2 && mob.hpPct >= 0 && mob.alive > 0) {
            const float barX = sx + 41.0f * sc;
            const float barY = sy + 23.0f * sc;
            const float barW = 92.0f * sc;
            const float barH = 7.0f * sc;
            ui::Renderer::DrawFilledRect(dev, barX, barY, barW, barH, 0xCC1E1410u);
            const float fillW = (barW - 2.0f) * (static_cast<float>(mob.hpPct) / 100.0f);
            if (fillW > 0.5f) {
                ui::Renderer::DrawFilledRect(dev, barX + 1.0f, barY + 1.0f, fillW, (std::max)(1.0f, barH - 2.0f), 0xFFE84838u);
            }
            ui::Renderer::DrawRectOutline(dev, barX, barY, barW, barH, 0xAA8E6E4Bu, 1.0f);

            wchar_t hpBuf[16]{};
            std::swprintf(hpBuf, 16, L"%d%%", mob.hpPct);
            ui::Renderer::DrawTextLabel(dev, hpBuf, barX + barW + 4.0f * sc, sy + 19.0f * sc, 0xFFFF9880u, false, true);
        } else {
            const wchar_t* sub = (mob.kind == 2) ? L"Chefe" : ((mob.kind == 1) ? L"Elite" : L"Invasor");
            const D3DCOLOR subCol = (mob.kind == 2) ? 0xFFFFB070u : ((mob.kind == 1) ? 0xFF9EE6FFu : 0xFFC8BEB0u);
            ui::Renderer::DrawTextLabel(dev, sub, sx + 41.0f * sc, sy + 20.0f * sc, subCol, false, true);
        }

        wchar_t cntBuf[16]{};
        std::swprintf(cntBuf, 16, L"%d", mob.alive);
        int cw = 0, ch = 0;
        ui::Renderer::MeasureTextLabel(cntBuf, true, cw, ch);
        ui::Renderer::DrawTextLabel(dev, cntBuf,
                                    sx + 208.0f * sc - static_cast<float>(cw),
                                    sy + (static_cast<float>(slotRect.height() - ch)) * 0.5f,
                                    mob.alive > 0 ? 0xFFFFFAEEu : 0xFF989088u, true, true);

        if (pointerValid && !outTip.active && slotRect.contains(mx, my)) {
            outTip.active = true;
            outTip.cursorX = mx;
            outTip.cursorY = my;
            outTip.title = mob.name;
            wchar_t l1[64]{};
            std::swprintf(l1, 64, L"Restantes: %d / %d", mob.alive, mob.total);
            outTip.lines.push_back(l1);
            if (mob.kind == 2 && mob.hpPct >= 0) {
                wchar_t l2[32]{};
                std::swprintf(l2, 32, L"HP do Chefe: %d%%", mob.hpPct);
                outTip.lines.push_back(l2);
            }
        }
    }

    // Scrollbar thumb when > 5 enemy types.
    if (d.enemies.size() > static_cast<size_t>(kVisibleEnemySlots) && lo.scrollThumbRect.height() > 0) {
        const bool hoverThumb = pointerValid && lo.scrollThumbRect.contains(mx, my);
        ui::Renderer::DrawFilledRect(dev,
                                     static_cast<float>(lo.scrollThumbRect.left),
                                     static_cast<float>(lo.scrollThumbRect.top),
                                     static_cast<float>(lo.scrollThumbRect.width()),
                                     static_cast<float>(lo.scrollThumbRect.height()),
                                     (hoverThumb || g_draggingScroll) ? 0xFFEAD4A8u : 0xFFC5AA7Cu);
        ui::Renderer::DrawRectOutline(dev,
                                      static_cast<float>(lo.scrollThumbRect.left),
                                      static_cast<float>(lo.scrollThumbRect.top),
                                      static_cast<float>(lo.scrollThumbRect.width()),
                                      static_cast<float>(lo.scrollThumbRect.height()),
                                      0xFF56422Cu, 1.0f);
    }

    // 8. Left Page Bottom: MVP dark bar (box interior x=60..305, y=418..437).
    {
        const float boxLeft  = static_cast<float>(bx) + 66.0f * sc;
        const float boxRight = static_cast<float>(bx) + 299.0f * sc;
        const float mvpY     = static_cast<float>(by) + 417.0f * sc;
        const float mvpH     = 22.0f * sc;
        const std::wstring killTxt = std::to_wstring(d.mvpKills) +
                                     ((d.mvpKills == 1) ? L" abate" : L" abates");
        int lw = 0, lh = 0, kw = 0, kh = 0;
        ui::Renderer::MeasureTextLabel(L"MVP", true, lw, lh);
        ui::Renderer::MeasureTextLabel(killTxt.c_str(), true, kw, kh);

        const float padX     = 8.0f * sc;
        const float nameMinX = boxLeft + static_cast<float>(lw) + padX;
        const float nameMaxX = boxRight - static_cast<float>(kw) - padX;
        const int   availW   = static_cast<int>(nameMaxX - nameMinX);
        const int   maxNameW = (availW > 24) ? availW : 24;
        const std::wstring mvpDisp = TruncateTextToWidth(d.mvpName, maxNameW, false);

        int nw = 0, nh = 0;
        ui::Renderer::MeasureTextLabel(mvpDisp.c_str(), false, nw, nh);
        float nameX = (boxLeft + boxRight - static_cast<float>(nw)) * 0.5f;
        if (nameX < nameMinX) nameX = nameMinX;
        if (nameX + static_cast<float>(nw) > nameMaxX) {
            const float clamped = nameMaxX - static_cast<float>(nw);
            nameX = (clamped > nameMinX) ? clamped : nameMinX;
        }

        ui::Renderer::DrawTextLabel(dev, L"MVP",
                                    boxLeft,
                                    mvpY + (mvpH - static_cast<float>(lh)) * 0.5f,
                                    0xFFFFDF8Eu, true, true);
        ui::Renderer::DrawTextLabel(dev, mvpDisp.c_str(),
                                    nameX,
                                    mvpY + (mvpH - static_cast<float>(nh)) * 0.5f,
                                    0xFFFFFAEEu, false, true);
        ui::Renderer::DrawTextLabel(dev, killTxt.c_str(),
                                    boxRight - static_cast<float>(kw),
                                    mvpY + (mvpH - static_cast<float>(kh)) * 0.5f,
                                    0xFFFFFAEEu, true, true);
    }

    // Hover tooltips for Maior dano causado / MVP / Invasao suprimida.
    if (pointerValid && !outTip.active && lo.mvpRect.contains(mx, my)) {
        FillMvpTooltip(d, mx, my, outTip);
    } else if (pointerValid && !outTip.active && !d.playerDmgs.empty() && lo.maiorDanoRect.contains(mx, my)) {
        outTip.active = true;
        outTip.cursorX = mx;
        outTip.cursorY = my;
        outTip.title = L"Ranking de Dano";
        const char* rawLocalName = gf::GetLocalPlayerName();
        const std::wstring localName = rawLocalName ? Cp1252ToWide(rawLocalName) : std::wstring{};
        const size_t showN = (std::min)(static_cast<size_t>(6), d.playerDmgs.size());
        for (size_t i = 0; i < showN; ++i) {
            const auto& pe = d.playerDmgs[i];
            const std::wstring row = std::to_wstring(i + 1) + L". " + pe.name + L": " + FormatGroupedValue(pe.dmg);
            outTip.lines.push_back(row);
        }
        if (!localName.empty()) {
            for (size_t i = 0; i < d.playerDmgs.size(); ++i) {
                if (d.playerDmgs[i].name == localName && i >= showN) {
                    outTip.lines.push_back(L"...");
                    outTip.lines.push_back(std::to_wstring(i + 1) + L". " + d.playerDmgs[i].name + L": " + FormatGroupedValue(d.playerDmgs[i].dmg));
                    break;
                }
            }
        }
    } else if (pointerValid && !outTip.active && lo.supprRect.contains(mx, my)) {
        outTip.active = true;
        outTip.cursorX = mx;
        outTip.cursorY = my;
        outTip.title = L"Invas\x00E3o suprimida";
        wchar_t l1[64]{};
        std::swprintf(l1, 64, L"Abate da onda: %d%% | Total: %d%%", d.killRatePct, d.suppressedPct);
        outTip.lines.push_back(l1);
    }
}

void DrawReducedCard(IDirect3DDevice9* dev, const HudLayout& lo, const CoopHudData& d,
                     int32_t mx, int32_t my, bool pointerValid, HudTooltipInfo& outTip) {
    const int32_t bx = lo.wndRect.left;
    const int32_t by = lo.wndRect.top;

    // 1. Reduced base card (250x295).
    ui::Renderer::DrawCoopHudSubRect(dev,
                                     static_cast<float>(bx), static_cast<float>(by),
                                     static_cast<float>(kReducedSrcW), static_cast<float>(kReducedSrcH),
                                     kReducedSrcX, kReducedSrcY, kReducedSrcW, kReducedSrcH);

    // 2. Titlebar + [+] toggle button.
    {
        const std::wstring title = TruncateTextToWidth(BuildWindowTitle(d), 205, true);
        ui::Renderer::DrawOutlinedTextLabel(dev, title.c_str(),
                                            static_cast<float>(bx + 18), static_cast<float>(by + 4),
                                            0xFFFFFF00u, 0xEC000000u, true);

        const bool overBtn = pointerValid && lo.toggleBtnRect.contains(mx, my);
        const int st = (overBtn && g_togglePressed) ? 2 : (overBtn ? 1 : 0);
        ui::Renderer::DrawCoopHudSubRect(dev,
                                         static_cast<float>(lo.toggleBtnRect.left),
                                         static_cast<float>(lo.toggleBtnRect.top),
                                         static_cast<float>(kBtnSize),
                                         static_cast<float>(kBtnSize),
                                         kPlusBtnSrcX + st * kBtnSize, kPlusBtnSrcY, kBtnSize, kBtnSize);
        if (overBtn) {
            outTip.active = true;
            outTip.cursorX = mx;
            outTip.cursorY = my;
            outTip.title = L"Expandir Painel";
            outTip.lines.push_back(L"Abre o livro completo com lista de inimigos.");
        }
    }

    // 3. 7 rows using modular LightBar (232x33) inside x=9, y=29 + i*37.
    const float rx = static_cast<float>(bx + 9);
    const float rw = static_cast<float>(kLightBarSrcW);
    const float rh = static_cast<float>(kLightBarSrcH);

    // Row 0: ONDA + [MM] [SS]
    {
        const float ry = static_cast<float>(by + 29);
        ui::Renderer::DrawCoopHudSubRect(dev, rx, ry, rw, rh, kLightBarSrcX, kLightBarSrcY, kLightBarSrcW, kLightBarSrcH);
        const std::wstring wlbl = TruncateTextToWidth(BuildWaveLabel(d), 118, false);
        DrawRowLabelLeft(dev, wlbl.c_str(), rx + 15.0f, ry, rh);

        wchar_t mm[8]{}, ss[8]{};
        std::swprintf(mm, 8, L"%02d", d.remSec / 60);
        std::swprintf(ss, 8, L"%02d", d.remSec % 60);
        const D3DCOLOR tCol = (d.remSec <= 30 && d.phase != 5 && d.phase != 6) ? 0xFFFF9A80u : 0xFFFFFAEEu;
        DrawDarkBadgeAndText(dev, rx + rw - 82.0f, ry + 7.5f, 37.0f, 18.0f, kDarkSSrcX, kDarkSSrcY, kDarkSSrcW, kDarkSSrcH, mm, tCol);
        DrawDarkBadgeAndText(dev, rx + rw - 42.0f, ry + 7.5f, 37.0f, 18.0f, kDarkSSrcX, kDarkSSrcY, kDarkSSrcW, kDarkSSrcH, ss, tCol);
    }

    wchar_t heroesBuf[16]{};
    std::swprintf(heroesBuf, 16, L"%02d", d.heroes);
    wchar_t rewardBuf[16]{};
    std::swprintf(rewardBuf, 16, L"%d", d.waveReward);
    wchar_t pointsBuf[24]{};
    std::swprintf(pointsBuf, 24, L"%llu", static_cast<unsigned long long>(d.acquiredHearts));
    wchar_t supBuf[16]{};
    std::swprintf(supBuf, 16, L"%d%%", d.suppressedPct);
    const std::wstring mvpNameShort = TruncateTextToWidth(d.mvpName, 74, false);
    const std::wstring dmgTxt = (d.topDmgVal > 0) ? FormatCompactValue(d.topDmgVal) : L"0";

    struct RedRowDef {
        const wchar_t* label;
        const wchar_t* value;
        int            srcX;
        int            srcY;
        int            srcW;
        int            srcH;
    };
    const RedRowDef rdefs[6] = {
        { L"Her\x00F3is em combate",  heroesBuf,            kDarkSSrcX,  kDarkSSrcY,  kDarkSSrcW,  kDarkSSrcH },
        { L"Recompensa da onda",       rewardBuf,            kDarkM2SrcX, kDarkM2SrcY, kDarkM2SrcW, kDarkM2SrcH },
        { L"Pontos Adquiridos",        pointsBuf,            kDarkLSrcX,  kDarkLSrcY,  kDarkLSrcW,  kDarkLSrcH },
        { L"MVP",                      mvpNameShort.c_str(), kDarkLSrcX,  kDarkLSrcY,  kDarkLSrcW,  kDarkLSrcH },
        { L"Invas\x00E3o suprimida",   supBuf,               kDarkSSrcX,  kDarkSSrcY,  kDarkSSrcW,  kDarkSSrcH },
        { L"Maior dano causado",       dmgTxt.c_str(),       kDarkM2SrcX, kDarkM2SrcY, kDarkM2SrcW, kDarkM2SrcH },
    };

    for (int i = 0; i < 6; ++i) {
        const float ry = static_cast<float>(by + 29 + (i + 1) * 37);
        ui::Renderer::DrawCoopHudSubRect(dev, rx, ry, rw, rh, kLightBarSrcX, kLightBarSrcY, kLightBarSrcW, kLightBarSrcH);
        DrawRowLabelLeft(dev, rdefs[i].label, rx + 15.0f, ry, rh);
        const float badgeX = rx + rw - 6.0f - static_cast<float>(rdefs[i].srcW);
        const float badgeY = ry + (rh - static_cast<float>(rdefs[i].srcH)) * 0.5f;
        DrawDarkBadgeAndText(dev, badgeX, badgeY,
                             static_cast<float>(rdefs[i].srcW), static_cast<float>(rdefs[i].srcH),
                             rdefs[i].srcX, rdefs[i].srcY, rdefs[i].srcW, rdefs[i].srcH,
                             rdefs[i].value);
    }

    if (pointerValid && !outTip.active && lo.mvpRect.contains(mx, my)) {
        FillMvpTooltip(d, mx, my, outTip);
    } else if (pointerValid && !outTip.active && !d.playerDmgs.empty() && lo.maiorDanoRect.contains(mx, my)) {
        outTip.active = true;
        outTip.cursorX = mx;
        outTip.cursorY = my;
        outTip.title = L"Ranking de Dano";
        const size_t showN = (std::min)(static_cast<size_t>(5), d.playerDmgs.size());
        for (size_t i = 0; i < showN; ++i) {
            outTip.lines.push_back(std::to_wstring(i + 1) + L". " + d.playerDmgs[i].name + L": " + FormatGroupedValue(d.playerDmgs[i].dmg));
        }
    }
}

} // namespace

bool CoopArenaHudFeature::InstallHooks() {
    return hook::Install(
        g_hkAddScreenMessage,
        reinterpret_cast<void*>(kFnAddScreenMessage),
        reinterpret_cast<void*>(HookedAddScreenMessage),
        reinterpret_cast<void**>(&g_origAddScreenMessage));
}

void CoopArenaHudFeature::RemoveHooks() {
    hook::Remove(g_hkAddScreenMessage);
    g_origAddScreenMessage = nullptr;
}

void CoopArenaHudFeature::OnRender(IDirect3DDevice9* dev, int32_t mouseX, int32_t mouseY) {
    uint8_t* player = gf::GetLocalPlayer();
    uint8_t* mgr    = gf::GetItemContainerMgr();
    int vpW = 0, vpH = 0;
    dx9::GetViewportSize(vpW, vpH);

    HudLayout lo{};
    CoopHudData snapshot{};
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        if (!player || !mgr || gf::IsLoadingScreenActive()) {
            g_data.active = false;
            g_layout = {};
            g_draggingWnd = false;
            g_draggingScroll = false;
            g_togglePressed = false;
            return;
        }
        LoadSettingsForCharLocked();
        UpdateWindowZOrderLocked(g_data.active);
        lo = ComputeHudLayoutLocked(vpW, vpH);
        g_layout = lo;
        if (!lo.visible || lo.renderVisibleClips.empty()) return;
        snapshot = g_data;
    }

    const bool pointerValid = !gf::IsUiDragging() && IsHudHitAtPoint(lo, mouseX, mouseY);
    HudTooltipInfo tip{};

    dev->SetRenderState(D3DRS_SCISSORTESTENABLE, TRUE);
    for (const auto& clip : lo.renderVisibleClips) {
        RECT sc{};
        sc.left   = (std::max)(0, static_cast<int>(clip.left));
        sc.top    = (std::max)(0, static_cast<int>(clip.top));
        sc.right  = (std::min)(vpW, static_cast<int>(clip.right));
        sc.bottom = (std::min)(vpH, static_cast<int>(clip.bottom));
        if (sc.right <= sc.left || sc.bottom <= sc.top) continue;
        dev->SetScissorRect(&sc);

        HudTooltipInfo localTip{};
        if (lo.reduced) {
            DrawReducedCard(dev, lo, snapshot, mouseX, mouseY, pointerValid, localTip);
        } else {
            DrawExpandedBook(dev, lo, snapshot, mouseX, mouseY, pointerValid, localTip);
        }
        if (localTip.active && !tip.active) {
            tip = std::move(localTip);
        }
    }
    dev->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);

    if (tip.active) {
        DrawNativeTooltipBox(dev, tip, vpW, vpH);
    }
}

void CoopArenaHudFeature::OnLostDevice() {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_mobTexCache.clear();
    g_texDetailTip = {};
}

void CoopArenaHudFeature::Shutdown() {
    std::lock_guard<std::mutex> lock(g_mutex);
    SaveSettingsLocked();
    g_mobTexCache.clear();
    g_texDetailTip = {};
}

void CoopArenaHudFeature::CollectOverlayOccluderRect(void* outRectI32Vec) {
    if (!outRectI32Vec) return;
    std::lock_guard<std::mutex> lock(g_mutex);
    if (g_layout.visible && !g_layout.renderVisibleClips.empty()) {
        auto* vec = reinterpret_cast<std::vector<gf::RectI32>*>(outRectI32Vec);
        vec->insert(vec->end(), g_layout.renderVisibleClips.begin(), g_layout.renderVisibleClips.end());
    }
}

void CoopArenaHudFeature::GetInputSuppression(int32_t mouseX, int32_t mouseY, bool dragging,
                                              bool& outSuppressLmb, bool& outSuppressRmb) {
    outSuppressLmb = false;
    outSuppressRmb = false;

    std::lock_guard<std::mutex> lock(g_mutex);
    const uint32_t now = GetTickCount();
    const bool cooldownActive = (g_suppressUntilTick != 0) &&
                                (static_cast<int32_t>(g_suppressUntilTick - now) > 0);
    if (!cooldownActive) {
        g_suppressUntilTick = 0;
    }
    if (g_draggingWnd || g_draggingScroll || cooldownActive) {
        outSuppressLmb = true;
        outSuppressRmb = true;
        return;
    }
    if (!dragging && IsHudHitAtPoint(g_layout, mouseX, mouseY)) {
        outSuppressLmb = true;
        outSuppressRmb = true;
    }
}

bool CoopArenaHudFeature::OnWndProc(HWND /*hWnd*/, UINT msg, WPARAM wParam, LPARAM lParam, LRESULT& outResult) {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (!g_layout.visible) return false;

    if (msg == WM_KILLFOCUS || msg == WM_CAPTURECHANGED) {
        if (g_draggingWnd) {
            g_draggingWnd = false;
            SaveSettingsLocked();
        }
        g_draggingScroll = false;
        g_togglePressed = false;
        return false;
    }

    int vpW = 0, vpH = 0;
    dx9::GetViewportSize(vpW, vpH);
    int32_t mx = 0, my = 0;
    {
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

    if (msg == WM_MOUSEWHEEL && !g_layout.reduced && g_data.enemies.size() > static_cast<size_t>(kVisibleEnemySlots)) {
        const int32_t curX = *reinterpret_cast<const int32_t*>(gf::addr::g_mouseCursorX);
        const int32_t curY = *reinterpret_cast<const int32_t*>(gf::addr::g_mouseCursorY);
        if (IsHudHitAtPoint(g_layout, curX, curY) && g_layout.enemyBoxRect.contains(curX, curY)) {
            const int delta = static_cast<int>(static_cast<short>(HIWORD(wParam)));
            const int maxScroll = static_cast<int>(g_data.enemies.size()) - kVisibleEnemySlots;
            if (delta > 0) g_scrollOffset = (std::max)(0, g_scrollOffset - 1);
            else if (delta < 0) g_scrollOffset = (std::min)(maxScroll, g_scrollOffset + 1);
            outResult = 0;
            return true;
        }
    }

    if (msg == WM_MOUSEMOVE) {
        if (g_draggingWnd) {
            int32_t& posX = g_layout.reduced ? g_reducedX : g_bookX;
            int32_t& posY = g_layout.reduced ? g_reducedY : g_bookY;
            const int32_t wndW = g_layout.wndRect.width();
            const int32_t wndH = g_layout.wndRect.height();
            posX = (std::max)(4, (std::min)(vpW - wndW - 4, mx - g_dragOffsetX));
            posY = (std::max)(4, (std::min)(vpH - wndH - 4, my - g_dragOffsetY));
            outResult = 0;
            return true;
        }
        if (g_draggingScroll && !g_layout.reduced && g_data.enemies.size() > static_cast<size_t>(kVisibleEnemySlots)) {
            const int maxScroll = static_cast<int>(g_data.enemies.size()) - kVisibleEnemySlots;
            const int travel = (std::max)(1, g_layout.scrollTrackRect.height() - g_layout.scrollThumbRect.height());
            const int relY = my - g_layout.scrollTrackRect.top - g_scrollGrabDy;
            const int clamped = (std::max)(0, (std::min)(travel, relY));
            g_scrollOffset = (clamped * maxScroll + travel / 2) / travel;
            outResult = 0;
            return true;
        }
        return false;
    }

    if (msg == WM_LBUTTONUP) {
        if (g_draggingWnd) {
            g_draggingWnd = false;
            SaveSettingsLocked();
            g_suppressUntilTick = GetTickCount() + 120u;
            outResult = 0;
            return true;
        }
        if (g_draggingScroll) {
            g_draggingScroll = false;
            g_suppressUntilTick = GetTickCount() + 120u;
            outResult = 0;
            return true;
        }
        if (g_togglePressed) {
            const bool inside = IsHudHitAtPoint(g_layout, mx, my) && g_layout.toggleBtnRect.contains(mx, my);
            g_togglePressed = false;
            if (inside) {
                g_reduced = !g_reduced;
                SaveSettingsLocked();
            }
            g_suppressUntilTick = GetTickCount() + 120u;
            outResult = 0;
            return true;
        }
        return false;
    }

    if (msg == WM_LBUTTONDOWN || msg == WM_LBUTTONDBLCLK) {
        if (!IsHudHitAtPoint(g_layout, mx, my)) {
            PromoteClickedNativeWindowAboveHudLocked(mx, my);
            return false;
        }
        g_aboveRoots.clear();
        g_lastVecSnapshot = GetVisibleMainWindowRoots();

        if (g_layout.toggleBtnRect.contains(mx, my)) {
            g_togglePressed = true;
            g_suppressUntilTick = GetTickCount() + 200u;
            outResult = 0;
            return true;
        }
        if (g_layout.titleBarRect.contains(mx, my)) {
            g_draggingWnd = true;
            g_dragOffsetX = mx - g_layout.wndRect.left;
            g_dragOffsetY = my - g_layout.wndRect.top;
            g_suppressUntilTick = GetTickCount() + 200u;
            outResult = 0;
            return true;
        }
        if (!g_layout.reduced && g_data.enemies.size() > static_cast<size_t>(kVisibleEnemySlots)) {
            if (g_layout.scrollThumbRect.contains(mx, my)) {
                g_draggingScroll = true;
                g_scrollGrabDy = my - g_layout.scrollThumbRect.top;
                outResult = 0;
                return true;
            }
            if (g_layout.scrollTrackRect.contains(mx, my)) {
                const int maxScroll = static_cast<int>(g_data.enemies.size()) - kVisibleEnemySlots;
                if (my < g_layout.scrollThumbRect.top) g_scrollOffset = (std::max)(0, g_scrollOffset - 2);
                else g_scrollOffset = (std::min)(maxScroll, g_scrollOffset + 2);
                outResult = 0;
                return true;
            }
        }
        // Absorb clicks on HUD body so character does not walk behind the panel.
        g_suppressUntilTick = GetTickCount() + 120u;
        outResult = 0;
        return true;
    }

    if ((msg == WM_RBUTTONDOWN || msg == WM_RBUTTONUP || msg == WM_RBUTTONDBLCLK) &&
        IsHudHitAtPoint(g_layout, mx, my)) {
        g_suppressUntilTick = GetTickCount() + 120u;
        outResult = 0;
        return true;
    }

    return false;
}

} // namespace feat
