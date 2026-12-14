#pragma once

#include <cstdint>

namespace hook {

struct InlineHook {
    void*   target     = nullptr;
    void*   detour     = nullptr;
    void*   trampoline = nullptr;
    uint8_t original[16]{};
    size_t  patchSize  = 0;
    bool    installed  = false;
};

// Installs a 5-byte relative JMP trampoline hook at `target` -> `detour`.
// Returns true on success and stores the callable original pointer in `*outOriginal`.
bool Install(InlineHook& hk, void* target, void* detour, void** outOriginal);

// Restores the original prologue bytes and frees the trampoline buffer.
void Remove(InlineHook& hk);

struct VtableHook {
    void** slot     = nullptr;
    void*  original = nullptr;
    bool   patched  = false;
};

// Replaces a single COM/C++ vtable entry with `detour` (skips if already equal).
bool InstallVtable(VtableHook& vh, void** vtable, size_t index, void* detour, void** outOriginal);
void RemoveVtable(VtableHook& vh);

} // namespace hook
