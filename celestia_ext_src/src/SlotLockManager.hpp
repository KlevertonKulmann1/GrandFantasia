#pragma once

#include <cstdint>
#include <string>

namespace feat {

class SlotLockManager {
public:
    static uint64_t MakeKey(int containerType, uint16_t bagId, uint16_t slotInBag) {
        return (static_cast<uint64_t>(static_cast<uint32_t>(containerType)) << 32) |
               (static_cast<uint64_t>(bagId) << 16) |
               static_cast<uint64_t>(slotInBag);
    }

    static bool EnsureLoadedForCurrentChar();
    static bool IsLocked(int containerType, uint16_t bagId, uint16_t slotInBag);
    static void SetLocked(int containerType, uint16_t bagId, uint16_t slotInBag, bool locked, bool persist = true);
    static bool ToggleLocked(int containerType, uint16_t bagId, uint16_t slotInBag);
    static bool HasAnyLocks(int containerType);
    static size_t GetLockCount();
    static uint16_t GetBorderHue();
    static void SetBorderHue(uint16_t hueDegrees, bool persist = true);
    static void Save();
    static void ClearCache();

private:
    static std::string BuildStoragePath(const char* charName);
    static void LoadFromFile(const std::string& path);
    static void SaveToFile(const std::string& path);
};

} // namespace feat
