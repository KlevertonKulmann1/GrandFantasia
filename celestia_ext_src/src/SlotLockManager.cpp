#include "SlotLockManager.hpp"
#include "GameStructs.hpp"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <algorithm>
#include <cstdio>
#include <mutex>
#include <unordered_set>
#include <vector>

namespace feat {
namespace {

std::mutex                   g_mutex;
std::string                  g_currentChar;
std::string                  g_currentPath;
std::unordered_set<uint64_t> g_lockedKeys;
uint16_t                     g_borderHue = 0;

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

} // namespace

std::string SlotLockManager::BuildStoragePath(const char* charName) {
    const std::string dir = GetExeDir() + "\\UserSetting";
    CreateDirectoryA(dir.c_str(), nullptr);
    return dir + "\\SlotLocks_" + SanitizeCharName(charName) + ".ini";
}

void SlotLockManager::LoadFromFile(const std::string& path) {
    g_lockedKeys.clear();
    g_borderHue = 0;
    FILE* f = std::fopen(path.c_str(), "r");
    if (!f) return;

    char line[128]{};
    while (std::fgets(line, sizeof(line), f)) {
        if (line[0] == '#' || line[0] == ';' || line[0] == '\r' || line[0] == '\n') continue;
        unsigned int hueVal = 0;
        if (std::sscanf(line, "hue=%u", &hueVal) == 1) {
            g_borderHue = static_cast<uint16_t>(hueVal % 360u);
            continue;
        }
        unsigned int ctype = 0;
        unsigned int bag   = 0;
        unsigned int slot  = 0;
        if (std::sscanf(line, "%u,%u,%u", &ctype, &bag, &slot) == 3) {
            if (ctype <= 0xFFFFu && bag <= 0xFFFFu && slot <= 0xFFFFu) {
                g_lockedKeys.insert(MakeKey(static_cast<int>(ctype),
                                            static_cast<uint16_t>(bag),
                                            static_cast<uint16_t>(slot)));
            }
        } else if (std::sscanf(line, "%u,%u", &bag, &slot) == 2) {
            // Backwards compatibility with v1 format (containerType = 0).
            if (bag <= 0xFFFFu && slot <= 0xFFFFu) {
                g_lockedKeys.insert(MakeKey(0,
                                            static_cast<uint16_t>(bag),
                                            static_cast<uint16_t>(slot)));
            }
        }
    }
    std::fclose(f);
}

void SlotLockManager::SaveToFile(const std::string& path) {
    if (path.empty()) return;

    std::vector<uint64_t> sorted(g_lockedKeys.begin(), g_lockedKeys.end());
    std::sort(sorted.begin(), sorted.end());

    const std::string tmpPath = path + ".tmp";
    FILE* f = std::fopen(tmpPath.c_str(), "w");
    if (!f) return;

    std::fputs("# CelestiaExt Slot Locks (container_type,bag_id,slot_in_bag)\n", f);
    if (g_borderHue != 0) {
        std::fprintf(f, "hue=%u\n", static_cast<unsigned int>(g_borderHue));
    }
    for (uint64_t k : sorted) {
        const unsigned int ctype = static_cast<unsigned int>((k >> 32) & 0xFFFFFFFFu);
        const unsigned int bag   = static_cast<unsigned int>((k >> 16) & 0xFFFFu);
        const unsigned int slot  = static_cast<unsigned int>(k & 0xFFFFu);
        std::fprintf(f, "%u,%u,%u\n", ctype, bag, slot);
    }
    std::fclose(f);

    MoveFileExA(tmpPath.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING);
}

bool SlotLockManager::EnsureLoadedForCurrentChar() {
    const char* charName = gf::GetLocalPlayerName();
    std::lock_guard<std::mutex> lock(g_mutex);

    if (!charName) {
        if (!g_currentChar.empty()) {
            g_currentChar.clear();
            g_currentPath.clear();
            g_lockedKeys.clear();
            g_borderHue = 0;
        }
        return false;
    }

    if (g_currentChar != charName) {
        g_currentChar = charName;
        g_currentPath = BuildStoragePath(charName);
        LoadFromFile(g_currentPath);
    }
    return true;
}

bool SlotLockManager::IsLocked(int containerType, uint16_t bagId, uint16_t slotInBag) {
    EnsureLoadedForCurrentChar();
    std::lock_guard<std::mutex> lock(g_mutex);
    return g_lockedKeys.find(MakeKey(containerType, bagId, slotInBag)) != g_lockedKeys.end();
}

void SlotLockManager::SetLocked(int containerType, uint16_t bagId, uint16_t slotInBag, bool locked, bool persist) {
    if (!EnsureLoadedForCurrentChar()) return;
    std::lock_guard<std::mutex> lock(g_mutex);
    const uint64_t key = MakeKey(containerType, bagId, slotInBag);
    bool changed = false;
    if (locked) {
        changed = g_lockedKeys.insert(key).second;
    } else {
        changed = g_lockedKeys.erase(key) > 0;
    }
    if (changed && persist) {
        SaveToFile(g_currentPath);
    }
}

bool SlotLockManager::ToggleLocked(int containerType, uint16_t bagId, uint16_t slotInBag) {
    if (!EnsureLoadedForCurrentChar()) return false;
    std::lock_guard<std::mutex> lock(g_mutex);
    const uint64_t key = MakeKey(containerType, bagId, slotInBag);
    bool nowLocked = false;
    if (g_lockedKeys.find(key) != g_lockedKeys.end()) {
        g_lockedKeys.erase(key);
        nowLocked = false;
    } else {
        g_lockedKeys.insert(key);
        nowLocked = true;
    }
    SaveToFile(g_currentPath);
    return nowLocked;
}

bool SlotLockManager::HasAnyLocks(int containerType) {
    EnsureLoadedForCurrentChar();
    std::lock_guard<std::mutex> lock(g_mutex);
    const uint32_t targetType = static_cast<uint32_t>(containerType);
    for (uint64_t k : g_lockedKeys) {
        if (static_cast<uint32_t>(k >> 32) == targetType) {
            return true;
        }
    }
    return false;
}

size_t SlotLockManager::GetLockCount() {
    std::lock_guard<std::mutex> lock(g_mutex);
    return g_lockedKeys.size();
}

uint16_t SlotLockManager::GetBorderHue() {
    EnsureLoadedForCurrentChar();
    std::lock_guard<std::mutex> lock(g_mutex);
    return g_borderHue;
}

void SlotLockManager::SetBorderHue(uint16_t hueDegrees, bool persist) {
    if (!EnsureLoadedForCurrentChar()) return;
    const uint16_t norm = static_cast<uint16_t>(hueDegrees % 360u);
    std::lock_guard<std::mutex> lock(g_mutex);
    const bool changed = (g_borderHue != norm);
    g_borderHue = norm;
    if (changed && persist) {
        SaveToFile(g_currentPath);
    }
}

void SlotLockManager::Save() {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (!g_currentPath.empty()) {
        SaveToFile(g_currentPath);
    }
}

void SlotLockManager::ClearCache() {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_currentChar.clear();
    g_currentPath.clear();
    g_lockedKeys.clear();
    g_borderHue = 0;
}

} // namespace feat
