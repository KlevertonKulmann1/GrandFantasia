#include "HookEngine.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <cstring>

namespace hook {
namespace {

enum OpFlag : uint8_t {
    F_NONE   = 0x00,
    F_MODRM  = 0x01,
    F_IMM8   = 0x02,
    F_IMM16  = 0x04,
    F_IMM32  = 0x08, // affected by 0x66 operand-size prefix -> 2 bytes
    F_REL8   = 0x10,
    F_REL32  = 0x20, // affected by 0x66 -> 2 bytes
    F_MOFFS  = 0x40, // affected by 0x67 address-size prefix -> 2 bytes
};

// Compact 1-byte opcode attribute table for x86-32.
static const uint8_t kOp1[256] = {
    // 0x00 - 0x0F
    F_MODRM, F_MODRM, F_MODRM, F_MODRM, F_IMM8, F_IMM32, F_NONE, F_NONE,
    F_MODRM, F_MODRM, F_MODRM, F_MODRM, F_IMM8, F_IMM32, F_NONE, F_NONE, // 0x0F handled separately
    // 0x10 - 0x1F
    F_MODRM, F_MODRM, F_MODRM, F_MODRM, F_IMM8, F_IMM32, F_NONE, F_NONE,
    F_MODRM, F_MODRM, F_MODRM, F_MODRM, F_IMM8, F_IMM32, F_NONE, F_NONE,
    // 0x20 - 0x2F
    F_MODRM, F_MODRM, F_MODRM, F_MODRM, F_IMM8, F_IMM32, F_NONE, F_NONE,
    F_MODRM, F_MODRM, F_MODRM, F_MODRM, F_IMM8, F_IMM32, F_NONE, F_NONE,
    // 0x30 - 0x3F
    F_MODRM, F_MODRM, F_MODRM, F_MODRM, F_IMM8, F_IMM32, F_NONE, F_NONE,
    F_MODRM, F_MODRM, F_MODRM, F_MODRM, F_IMM8, F_IMM32, F_NONE, F_NONE,
    // 0x40 - 0x4F
    F_NONE, F_NONE, F_NONE, F_NONE, F_NONE, F_NONE, F_NONE, F_NONE,
    F_NONE, F_NONE, F_NONE, F_NONE, F_NONE, F_NONE, F_NONE, F_NONE,
    // 0x50 - 0x5F
    F_NONE, F_NONE, F_NONE, F_NONE, F_NONE, F_NONE, F_NONE, F_NONE,
    F_NONE, F_NONE, F_NONE, F_NONE, F_NONE, F_NONE, F_NONE, F_NONE,
    // 0x60 - 0x6F
    F_NONE, F_NONE, F_MODRM, F_MODRM, F_NONE, F_NONE, F_NONE, F_NONE,
    F_IMM32, F_MODRM | F_IMM32, F_IMM8, F_MODRM | F_IMM8, F_NONE, F_NONE, F_NONE, F_NONE,
    // 0x70 - 0x7F
    F_REL8, F_REL8, F_REL8, F_REL8, F_REL8, F_REL8, F_REL8, F_REL8,
    F_REL8, F_REL8, F_REL8, F_REL8, F_REL8, F_REL8, F_REL8, F_REL8,
    // 0x80 - 0x8F
    F_MODRM | F_IMM8, F_MODRM | F_IMM32, F_MODRM | F_IMM8, F_MODRM | F_IMM8,
    F_MODRM, F_MODRM, F_MODRM, F_MODRM,
    F_MODRM, F_MODRM, F_MODRM, F_MODRM, F_MODRM, F_MODRM, F_MODRM, F_MODRM,
    // 0x90 - 0x9F
    F_NONE, F_NONE, F_NONE, F_NONE, F_NONE, F_NONE, F_NONE, F_NONE,
    F_NONE, F_NONE, F_IMM32 | F_IMM16, F_NONE, F_NONE, F_NONE, F_NONE, F_NONE,
    // 0xA0 - 0xAF
    F_MOFFS, F_MOFFS, F_MOFFS, F_MOFFS, F_NONE, F_NONE, F_NONE, F_NONE,
    F_IMM8, F_IMM32, F_NONE, F_NONE, F_NONE, F_NONE, F_NONE, F_NONE,
    // 0xB0 - 0xBF
    F_IMM8, F_IMM8, F_IMM8, F_IMM8, F_IMM8, F_IMM8, F_IMM8, F_IMM8,
    F_IMM32, F_IMM32, F_IMM32, F_IMM32, F_IMM32, F_IMM32, F_IMM32, F_IMM32,
    // 0xC0 - 0xCF
    F_MODRM | F_IMM8, F_MODRM | F_IMM8, F_IMM16, F_NONE,
    F_MODRM, F_MODRM, F_MODRM | F_IMM8, F_MODRM | F_IMM32,
    F_IMM16 | F_IMM8, F_NONE, F_IMM16, F_NONE, F_NONE, F_IMM8, F_NONE, F_NONE,
    // 0xD0 - 0xDF
    F_MODRM, F_MODRM, F_MODRM, F_MODRM, F_IMM8, F_IMM8, F_NONE, F_NONE,
    F_MODRM, F_MODRM, F_MODRM, F_MODRM, F_MODRM, F_MODRM, F_MODRM, F_MODRM,
    // 0xE0 - 0xEF
    F_REL8, F_REL8, F_REL8, F_REL8, F_IMM8, F_IMM8, F_IMM8, F_IMM8,
    F_REL32, F_REL32, F_IMM32 | F_IMM16, F_REL8, F_NONE, F_NONE, F_NONE, F_NONE,
    // 0xF0 - 0xFF
    F_NONE, F_NONE, F_NONE, F_NONE, F_NONE, F_NONE, F_MODRM, F_MODRM, // F6/F7 /0,/1 have imm
    F_NONE, F_NONE, F_NONE, F_NONE, F_NONE, F_NONE, F_MODRM, F_MODRM
};

static uint8_t GetTwoByteFlags(uint8_t op2) {
    if (op2 >= 0x80 && op2 <= 0x8F) return F_REL32;
    if (op2 == 0xBA || op2 == 0xA4 || op2 == 0xAC || op2 == 0xC2 || op2 == 0xC4 || op2 == 0xC5 || op2 == 0xC6)
        return F_MODRM | F_IMM8;
    if (op2 == 0x70 || op2 == 0x71 || op2 == 0x72 || op2 == 0x73)
        return F_MODRM | F_IMM8;
    if (op2 == 0x05 || op2 == 0x06 || op2 == 0x07 || op2 == 0x08 || op2 == 0x09 ||
        op2 == 0x0B || op2 == 0x30 || op2 == 0x31 || op2 == 0x32 || op2 == 0x33 ||
        op2 == 0x77 || op2 == 0xA0 || op2 == 0xA1 || op2 == 0xA2 || op2 == 0xA8 ||
        op2 == 0xA9 || (op2 >= 0xC8 && op2 <= 0xCF))
        return F_NONE;
    if (op2 == 0x38 || op2 == 0x3A) return F_MODRM; // simplified 3-byte fallback
    return F_MODRM;
}

static bool IsPrefix(uint8_t b) {
    switch (b) {
        case 0xF0: case 0xF2: case 0xF3:
        case 0x2E: case 0x36: case 0x3E: case 0x26:
        case 0x64: case 0x65:
        case 0x66: case 0x67:
            return true;
        default:
            return false;
    }
}

static size_t CalcInstLen(const uint8_t* p, bool& outIsRel32, size_t& outDispOff, bool& outIsRel8) {
    outIsRel32 = false;
    outIsRel8  = false;
    outDispOff = 0;

    size_t idx = 0;
    bool opSize16   = false;
    bool addrSize16 = false;
    while (idx < 15 && IsPrefix(p[idx])) {
        if (p[idx] == 0x66) opSize16 = true;
        if (p[idx] == 0x67) addrSize16 = true;
        ++idx;
    }

    const uint8_t op = p[idx++];
    uint8_t flags = 0;
    bool twoByte = (op == 0x0F);
    uint8_t op2 = 0;
    if (twoByte) {
        op2 = p[idx++];
        if (op2 == 0x3A) {
            ++idx; // 3rd opcode byte
            flags = F_MODRM | F_IMM8;
        } else if (op2 == 0x38) {
            ++idx;
            flags = F_MODRM;
        } else {
            flags = GetTwoByteFlags(op2);
        }
    } else {
        flags = kOp1[op];
    }

    if (flags & F_MODRM) {
        const uint8_t modrm = p[idx++];
        const uint8_t mod   = (modrm >> 6) & 3;
        const uint8_t reg   = (modrm >> 3) & 7;
        const uint8_t rm    = modrm & 7;

        if (!twoByte && (op == 0xF6 || op == 0xF7) && (reg == 0 || reg == 1)) {
            flags |= (op == 0xF6) ? F_IMM8 : F_IMM32;
        }

        if (addrSize16) {
            if (mod == 0 && rm == 6) idx += 2;
            else if (mod == 1) idx += 1;
            else if (mod == 2) idx += 2;
        } else {
            if (mod != 3 && rm == 4) {
                const uint8_t sib = p[idx++];
                if (mod == 0 && (sib & 7) == 5) idx += 4;
            }
            if (mod == 0 && rm == 5) idx += 4;
            else if (mod == 1) idx += 1;
            else if (mod == 2) idx += 4;
        }
    }

    if (flags & F_MOFFS) idx += addrSize16 ? 2 : 4;
    if (flags & F_IMM8)  idx += 1;
    if (flags & F_IMM16) idx += 2;
    if (flags & F_IMM32) idx += opSize16 ? 2 : 4;

    if (flags & F_REL8) {
        outIsRel8  = true;
        outDispOff = idx;
        idx += 1;
    }
    if (flags & F_REL32) {
        if (!opSize16) {
            outIsRel32 = true;
            outDispOff = idx;
        }
        idx += opSize16 ? 2 : 4;
    }

    return idx;
}

} // namespace

bool Install(InlineHook& hk, void* target, void* detour, void** outOriginal) {
    if (hk.installed || !target || !detour) return false;

    const auto* src = reinterpret_cast<const uint8_t*>(target);

    // Follow 2-byte Microsoft hotpatch prologue (`EB F9` -> 5-byte NOP/padding at target - 5).
    if (src[0] == 0xEB && src[1] == 0xF9) {
        uint8_t* hotSite = reinterpret_cast<uint8_t*>(target) - 5;
        DWORD oldProt = 0;
        if (VirtualProtect(hotSite, 7, PAGE_EXECUTE_READWRITE, &oldProt)) {
            hotSite[0] = 0xE9;
            const int32_t disp = static_cast<int32_t>(
                reinterpret_cast<uintptr_t>(detour) - reinterpret_cast<uintptr_t>(hotSite + 5));
            std::memcpy(hotSite + 1, &disp, 4);
            DWORD dummy = 0;
            VirtualProtect(hotSite, 7, oldProt, &dummy);
            FlushInstructionCache(GetCurrentProcess(), hotSite, 7);

            hk.target     = target;
            hk.detour     = detour;
            hk.trampoline = reinterpret_cast<void*>(reinterpret_cast<uintptr_t>(target) + 2);
            hk.patchSize  = 2;
            hk.installed  = true;
            std::memcpy(hk.original, src, 2);
            if (outOriginal) *outOriginal = hk.trampoline;
            return true;
        }
    }

    size_t total = 0;
    while (total < 5) {
        bool isRel32 = false, isRel8 = false;
        size_t dispOff = 0;
        const size_t len = CalcInstLen(src + total, isRel32, dispOff, isRel8);
        if (len == 0 || total + len > sizeof(hk.original)) return false;
        if (isRel8) return false; // cannot safely relocate short relative branch in prologue
        total += len;
    }

    uint8_t* tramp = reinterpret_cast<uint8_t*>(
        VirtualAlloc(nullptr, total + 16, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
    if (!tramp) return false;

    std::memcpy(hk.original, src, total);
    std::memcpy(tramp, src, total);

    // Relocate any E8/E9/0F8x rel32 inside copied prologue bytes.
    size_t cur = 0;
    while (cur < total) {
        bool isRel32 = false, isRel8 = false;
        size_t dispOff = 0;
        const size_t len = CalcInstLen(src + cur, isRel32, dispOff, isRel8);
        if (isRel32) {
            int32_t oldDisp = 0;
            std::memcpy(&oldDisp, src + cur + dispOff, 4);
            const uintptr_t absTarget = reinterpret_cast<uintptr_t>(src + cur + len) + oldDisp;
            const int32_t newDisp = static_cast<int32_t>(
                absTarget - reinterpret_cast<uintptr_t>(tramp + cur + len));
            std::memcpy(tramp + cur + dispOff, &newDisp, 4);
        }
        cur += len;
    }

    // Append JMP back to target + total.
    tramp[total] = 0xE9;
    const int32_t backDisp = static_cast<int32_t>(
        reinterpret_cast<uintptr_t>(src + total) - reinterpret_cast<uintptr_t>(tramp + total + 5));
    std::memcpy(tramp + total + 1, &backDisp, 4);

    DWORD oldProt = 0;
    if (!VirtualProtect(target, total, PAGE_EXECUTE_READWRITE, &oldProt)) {
        VirtualFree(tramp, 0, MEM_RELEASE);
        return false;
    }

    auto* dst = reinterpret_cast<uint8_t*>(target);
    dst[0] = 0xE9;
    const int32_t detourDisp = static_cast<int32_t>(
        reinterpret_cast<uintptr_t>(detour) - reinterpret_cast<uintptr_t>(dst + 5));
    std::memcpy(dst + 1, &detourDisp, 4);
    for (size_t i = 5; i < total; ++i) {
        dst[i] = 0x90; // NOP
    }

    DWORD dummy = 0;
    VirtualProtect(target, total, oldProt, &dummy);
    FlushInstructionCache(GetCurrentProcess(), target, total);
    FlushInstructionCache(GetCurrentProcess(), tramp, total + 5);

    hk.target     = target;
    hk.detour     = detour;
    hk.trampoline = tramp;
    hk.patchSize  = total;
    hk.installed  = true;

    if (outOriginal) *outOriginal = tramp;
    return true;
}

void Remove(InlineHook& hk) {
    if (!hk.installed || !hk.target) return;

    DWORD oldProt = 0;
    if (VirtualProtect(hk.target, hk.patchSize, PAGE_EXECUTE_READWRITE, &oldProt)) {
        std::memcpy(hk.target, hk.original, hk.patchSize);
        DWORD dummy = 0;
        VirtualProtect(hk.target, hk.patchSize, oldProt, &dummy);
        FlushInstructionCache(GetCurrentProcess(), hk.target, hk.patchSize);
    }

    if (hk.trampoline && hk.patchSize >= 5) {
        VirtualFree(hk.trampoline, 0, MEM_RELEASE);
    }
    hk.trampoline = nullptr;
    hk.installed = false;
}

bool InstallVtable(VtableHook& vh, void** vtable, size_t index, void* detour, void** outOriginal) {
    if (!vtable || !detour) return false;
    void** slot = &vtable[index];
    if (*slot == detour) {
        if (outOriginal && vh.original) *outOriginal = vh.original;
        return true;
    }

    DWORD oldProt = 0;
    if (!VirtualProtect(slot, sizeof(void*), PAGE_READWRITE, &oldProt)) return false;

    vh.slot     = slot;
    vh.original = *slot;
    *slot       = detour;
    vh.patched  = true;

    DWORD dummy = 0;
    VirtualProtect(slot, sizeof(void*), oldProt, &dummy);

    if (outOriginal) *outOriginal = vh.original;
    return true;
}

void RemoveVtable(VtableHook& vh) {
    if (!vh.patched || !vh.slot) return;
    DWORD oldProt = 0;
    if (VirtualProtect(vh.slot, sizeof(void*), PAGE_READWRITE, &oldProt)) {
        *vh.slot = vh.original;
        DWORD dummy = 0;
        VirtualProtect(vh.slot, sizeof(void*), oldProt, &dummy);
    }
    vh.patched = false;
}

} // namespace hook
