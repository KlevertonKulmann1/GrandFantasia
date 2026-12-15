#pragma once

#include <cstdint>

namespace gf {

// Verified memory addresses and offsets for GrandFantasia.exe (v750, fixed ImageBase 0x400000).
namespace addr {
    constexpr uintptr_t g_pInventoryUI       = 0xde5890; // CInventoryUI* (container_type 0)
    constexpr uintptr_t g_pElfInventoryUI    = 0xde5a90; // CElfInventoryUI* (container_type 8)
    constexpr uintptr_t g_pStorageUI         = 0xde5ab8; // CStorageUI* (container_type 4)
    constexpr uintptr_t g_pItemDataMgr       = 0xdea3bc; // CItemDataMgr*
    constexpr uintptr_t g_pDragMgr           = 0xde5858; // CDragMgr* (+0x04 isDragging byte)
    constexpr uintptr_t g_pDiMouseObj        = 0xddff2c; // DirectInput mouse state (+0x81/+0x83 LMB, +0xA1/+0xA3 RMB)
    constexpr uintptr_t g_pDiKeyObj          = 0xddff30; // NiInputKeyboard* (+0x21..+0x60 256-bit current/prev key states)
    constexpr uintptr_t g_mouseCursorX       = 0xde6884; // int32_t client X
    constexpr uintptr_t g_mouseCursorY       = 0xde6888; // int32_t client Y
    constexpr uintptr_t g_mouseButtonBits    = 0xde688c; // uint8_t (LMB 0x01|0x08|0x40, RMB 0x04|0x10|0x80)
    constexpr uintptr_t g_pRootWnd           = 0xde66dc; // BaseWnd*
    constexpr uintptr_t g_pHoveredWnd        = 0xde66e4; // BaseWnd*
    constexpr uintptr_t g_uiWindowVecBegin   = 0xde670c; // std::vector<BaseUIWindow*>::begin (Z-order back->front)
    constexpr uintptr_t g_uiWindowVecEnd     = 0xde6710; // std::vector<BaseUIWindow*>::end
    constexpr uintptr_t g_uiOverlayVecBegin  = 0xde673c; // std::vector<BaseUIWindow*>::begin (always-on-top / modals)
    constexpr uintptr_t g_uiOverlayVecEnd    = 0xde6740; // std::vector<BaseUIWindow*>::end
    constexpr uintptr_t g_pItemTooltipWnd    = 0xde6680; // CRichTooltipWnd* (+0x04/+0xA8 BaseWnd*)
    constexpr uintptr_t g_pSimpleTooltipWnd  = 0xde67e0; // CSimpleTooltipWnd* (+0x04 BaseWnd*)
    constexpr uintptr_t g_gameWidth          = 0xddff1c; // int32_t
    constexpr uintptr_t g_gameHeight         = 0xddff20; // int32_t

    constexpr uintptr_t fnGetLocalPlayer     = 0x60ab30; // CCharacter* __cdecl()
    constexpr uintptr_t fnGetChildWnd        = 0xa13300; // BaseWnd* __thiscall(BaseWnd* root, int windowId)
    constexpr uintptr_t fnSlotToBagAndIndex  = 0x6a99a0; // bool __thiscall(CItemContainerMgr*, int type, int flatSlot, uint16_t* outBag, uint16_t* outSlot)
    constexpr uintptr_t fnIsStorageBagActive = 0x6ab020; // int __thiscall(CItemContainerMgr*, uint16_t bagId)
    constexpr uintptr_t fnGetItemSpecialLvl  = 0x6da6b0; // uint16_t __thiscall(const CItem*)
    constexpr uintptr_t fnAutoSort           = 0x6b9b00; // void __thiscall(CItemContainerMgr*, int containerType)
    constexpr uintptr_t fnSendAutoSortPacket = 0x646a90; // void __cdecl(int containerType, vec*, vec*, vec*, vec*)
    constexpr uintptr_t fnUpdateMouseButtons = 0xa3fe80; // void __cdecl()
} // namespace addr

struct RectI32 {
    int32_t left;
    int32_t top;
    int32_t right;
    int32_t bottom;

    int32_t width() const { return right - left; }
    int32_t height() const { return bottom - top; }
    bool contains(int32_t x, int32_t y) const {
        return x >= left && x < right && y >= top && y < bottom;
    }
};

// MSVC 2005 (VC80) std::vector<uint16_t> layout (16 bytes) expected by 0x646a90 / 0x601a80.
struct MsvcVectorU16 {
    void*     proxy_or_alloc = nullptr; // +0x00
    uint16_t* first          = nullptr; // +0x04
    uint16_t* last           = nullptr; // +0x08
    uint16_t* end            = nullptr; // +0x0C
};
static_assert(sizeof(MsvcVectorU16) == 16, "MsvcVectorU16 must be 16 bytes");

struct CItemContainer {
    uint8_t   pad0[0x08];
    uint8_t** begin; // +0x08: CItem**
    uint8_t** end;   // +0x0C: CItem**

    int slotCount() const {
        if (!begin || !end || end < begin) return 0;
        return static_cast<int>(end - begin);
    }
};

// MSVC 2005 std::map<uint16_t, CItemContainer*> RB-tree node layout.
struct BagMapNode {
    BagMapNode*     left;      // +0x00
    BagMapNode*     parent;    // +0x04
    BagMapNode*     right;     // +0x08
    uint16_t        bagId;     // +0x0C
    uint16_t        pad0E;     // +0x0E
    CItemContainer* container; // +0x10
    uint8_t         color;     // +0x14
    uint8_t         isNil;     // +0x15
};

inline bool IsValidPtr(const void* p) {
    const auto v = reinterpret_cast<uintptr_t>(p);
    return v >= 0x10000u && v < 0x7FFF0000u;
}

inline uint8_t* GetLocalPlayer() {
    using Fn = uint8_t* (__cdecl*)();
    return reinterpret_cast<Fn>(addr::fnGetLocalPlayer)();
}

inline const char* GetLocalPlayerName() {
    uint8_t* player = GetLocalPlayer();
    if (!IsValidPtr(player)) return nullptr;
    const char* name = *reinterpret_cast<const char* const*>(player + 0x110);
    if (!IsValidPtr(name) || name[0] == '\0') return nullptr;
    return name;
}

inline uint8_t* GetItemContainerMgr() {
    uint8_t* player = GetLocalPlayer();
    if (!IsValidPtr(player)) return nullptr;
    uint8_t* mgr = *reinterpret_cast<uint8_t* const*>(player + 0x210);
    return IsValidPtr(mgr) ? mgr : nullptr;
}

inline uint8_t* GetUISingleton(uintptr_t globalPtrAddr) {
    uint8_t* ui = *reinterpret_cast<uint8_t* const*>(globalPtrAddr);
    return IsValidPtr(ui) ? ui : nullptr;
}

inline uint8_t* GetInventoryUI() {
    return GetUISingleton(addr::g_pInventoryUI);
}

inline uint8_t* GetBaseWndRoot(uint8_t* uiObj) {
    if (!IsValidPtr(uiObj)) return nullptr;
    uint8_t* root = *reinterpret_cast<uint8_t* const*>(uiObj + 0x04);
    return IsValidPtr(root) ? root : nullptr;
}

inline bool IsBaseWndVisible(const uint8_t* wnd) {
    if (!IsValidPtr(wnd)) return false;
    return *reinterpret_cast<const uint8_t*>(wnd + 0x20) != 0;
}

inline void SetBaseWndVisible(uint8_t* wnd, bool visible) {
    if (!IsValidPtr(wnd)) return;
    *reinterpret_cast<uint8_t*>(wnd + 0x20) = visible ? 1u : 0u;
}

inline bool GetBaseWndRect(const uint8_t* wnd, RectI32& outRect) {
    if (!IsValidPtr(wnd)) return false;
    const uint8_t* prop = *reinterpret_cast<const uint8_t* const*>(wnd + 0x08);
    if (!IsValidPtr(prop)) return false;
    outRect.left   = *reinterpret_cast<const int32_t*>(prop + 0x0C);
    outRect.top    = *reinterpret_cast<const int32_t*>(prop + 0x10);
    outRect.right  = *reinterpret_cast<const int32_t*>(prop + 0x14);
    outRect.bottom = *reinterpret_cast<const int32_t*>(prop + 0x18);
    return outRect.right > outRect.left && outRect.bottom > outRect.top;
}

inline uint32_t GetMaxSlotWindowIdAt(const uint8_t* uiObj, size_t offset) {
    if (!IsValidPtr(uiObj)) return 0;
    return *reinterpret_cast<const uint32_t*>(uiObj + offset);
}

inline uint16_t GetSlotDisplayCount(const uint8_t* slotWnd) {
    if (!IsValidPtr(slotWnd)) return 0;
    return *reinterpret_cast<const uint16_t*>(slotWnd + 0x70);
}

inline uint8_t* GetSlotCountTextWnd(uint8_t* slotWnd) {
    if (!IsValidPtr(slotWnd)) return nullptr;
    uint8_t* txtWnd = *reinterpret_cast<uint8_t* const*>(slotWnd + 0x3C);
    return IsValidPtr(txtWnd) ? txtWnd : nullptr;
}

inline uint32_t GetInventoryMaxSlotWindowId(const uint8_t* inventoryUI) {
    return GetMaxSlotWindowIdAt(inventoryUI, 0xB0);
}

inline bool IsStorageBagActive(uint8_t* mgr, uint16_t bagId) {
    if (!IsValidPtr(mgr)) return false;
    using Fn = uint32_t (__thiscall*)(uint8_t*, uint16_t);
    return reinterpret_cast<Fn>(addr::fnIsStorageBagActive)(mgr, bagId) != 0;
}

inline uint8_t* GetChildWnd(uint8_t* rootWnd, int windowId) {
    if (!IsValidPtr(rootWnd)) return nullptr;
    using Fn = uint8_t* (__thiscall*)(uint8_t*, int);
    return reinterpret_cast<Fn>(addr::fnGetChildWnd)(rootWnd, windowId);
}

inline bool SlotToBagAndIndex(uint8_t* mgr, int containerType, int flatSlot, uint16_t& outBag, uint16_t& outSlot) {
    if (!IsValidPtr(mgr) || flatSlot < 0) return false;
    using Fn = bool (__thiscall*)(uint8_t*, int, int, uint16_t*, uint16_t*);
    return reinterpret_cast<Fn>(addr::fnSlotToBagAndIndex)(mgr, containerType, flatSlot, &outBag, &outSlot);
}

inline size_t GetBagMapHeadOffset(int containerType) {
    // Returns offset to MSVC8 std::map::_Myhead (sentinel node) inside CItemContainerMgr.
    switch (containerType) {
        case 0:  return 0x04; // Player inventory (map at +0x00, _Myhead at +0x04)
        case 8:  return 0x10; // Sprite inventory (map at +0x0C, _Myhead at +0x10)
        case 4:  return 0x28; // Bank / Storage   (map at +0x24, _Myhead at +0x28)
        default: return 0;
    }
}

inline const uint8_t* GetSlotItemPtr(const uint8_t* mgr, int containerType, uint16_t bagId, uint16_t slotIdx) {
    if (!IsValidPtr(mgr)) return nullptr;
    const size_t headOff = GetBagMapHeadOffset(containerType);
    if (headOff == 0) return nullptr;

    const auto* sentinel = *reinterpret_cast<const BagMapNode* const*>(mgr + headOff);
    if (!IsValidPtr(sentinel)) return nullptr;

    const BagMapNode* cur = sentinel->parent;
    int depth = 0;
    while (IsValidPtr(cur) && cur != sentinel && cur->isNil == 0 && depth < 32) {
        if (bagId < cur->bagId) {
            cur = cur->left;
        } else if (bagId > cur->bagId) {
            cur = cur->right;
        } else {
            const CItemContainer* cont = cur->container;
            if (!IsValidPtr(cont) || !IsValidPtr(cont->begin) || !IsValidPtr(cont->end)) return nullptr;
            const int count = cont->slotCount();
            if (static_cast<int>(slotIdx) >= count) return nullptr;
            const uint8_t* item = cont->begin[slotIdx];
            return IsValidPtr(item) ? item : nullptr;
        }
        ++depth;
    }
    return nullptr;
}

inline uint32_t GetItemId(const uint8_t* item) {
    if (!IsValidPtr(item)) return 0;
    return *reinterpret_cast<const uint32_t*>(item + 0x5C);
}

inline int16_t GetItemStackCount(const uint8_t* item) {
    if (!IsValidPtr(item)) return 0;
    return *reinterpret_cast<const int16_t*>(item + 0x6C);
}

inline uint16_t GetItemSpecialUid(const uint8_t* item) {
    if (!IsValidPtr(item)) return 0;
    return *reinterpret_cast<const uint16_t*>(item + 0x96);
}

inline uint16_t GetItemSpecialLevel(const uint8_t* item) {
    if (!IsValidPtr(item)) return 0;
    using Fn = uint16_t (__thiscall*)(const uint8_t*);
    return reinterpret_cast<Fn>(addr::fnGetItemSpecialLvl)(item);
}

inline uint8_t* GetItemData(uint32_t itemId) {
    if (itemId == 0) return nullptr;
    uint8_t* mgr = *reinterpret_cast<uint8_t* const*>(addr::g_pItemDataMgr);
    if (!IsValidPtr(mgr)) return nullptr;
    void** vtable = *reinterpret_cast<void***>(mgr);
    if (!IsValidPtr(vtable)) return nullptr;
    using Fn = uint8_t* (__thiscall*)(uint8_t*, uint32_t);
    return reinterpret_cast<Fn>(vtable[6])(mgr, itemId); // vtable + 0x18
}

inline void GetItemDataNameRaw(const uint8_t* itemData, const char*& outPtr, uint32_t& outLen) {
    outPtr = nullptr;
    outLen = 0;
    if (!IsValidPtr(itemData)) return;
    // MSVC 2005 std::string (28 bytes) at +0x88: +0x04 buf[16]/ptr, +0x14 size, +0x18 capacity.
    const uint8_t* str = itemData + 0x88;
    const uint32_t len = *reinterpret_cast<const uint32_t*>(str + 0x14);
    const uint32_t cap = *reinterpret_cast<const uint32_t*>(str + 0x18);
    if (len == 0 || len > 512 || cap < len) return;
    const char* raw = (cap < 0x10u)
        ? reinterpret_cast<const char*>(str + 0x04)
        : *reinterpret_cast<const char* const*>(str + 0x04);
    if (!IsValidPtr(raw)) return;
    outPtr = raw;
    outLen = len;
}

inline uint32_t GetItemDataType(const uint8_t* itemData) {
    return IsValidPtr(itemData) ? *reinterpret_cast<const uint32_t*>(itemData + 0xA4) : 0;
}

inline uint32_t GetItemDataEquipType(const uint8_t* itemData) {
    return IsValidPtr(itemData) ? *reinterpret_cast<const uint32_t*>(itemData + 0xA8) : 0;
}

inline uint16_t GetItemDataMaxStack(const uint8_t* itemData) {
    return IsValidPtr(itemData) ? *reinterpret_cast<const uint16_t*>(itemData + 0x19E) : 0;
}

inline uint32_t GetItemDataSortType(const uint8_t* itemData) {
    if (!IsValidPtr(itemData)) return 0x35;
    uint32_t st = *reinterpret_cast<const uint32_t*>(itemData + 0x1D4);
    return st != 0 ? st : 0x35u;
}

inline bool IsUiDragging() {
    const uint8_t* dragMgr = *reinterpret_cast<const uint8_t* const*>(addr::g_pDragMgr);
    if (!IsValidPtr(dragMgr)) return false;
    return *reinterpret_cast<const uint8_t*>(dragMgr + 0x04) != 0;
}

inline void SendAutoSortPacket(int containerType,
                               const MsvcVectorU16& srcBags,
                               const MsvcVectorU16& srcSlots,
                               const MsvcVectorU16& dstBags,
                               const MsvcVectorU16& dstSlots) {
    using Fn = void (__cdecl*)(int, const MsvcVectorU16*, const MsvcVectorU16*, const MsvcVectorU16*, const MsvcVectorU16*);
    reinterpret_cast<Fn>(addr::fnSendAutoSortPacket)(containerType, &srcBags, &srcSlots, &dstBags, &dstSlots);
}

} // namespace gf
