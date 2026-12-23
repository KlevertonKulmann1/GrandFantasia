#pragma once

#include <cstddef>
#include <cstdint>

namespace gf {

// Verified memory addresses and offsets for GrandFantasia.exe (v750, fixed ImageBase 0x400000).
namespace addr {
    constexpr uintptr_t g_pInventoryUI       = 0xde5890; // CInventoryUI* (container_type 0)
    constexpr uintptr_t g_pElfInventoryUI    = 0xde5a90; // CElfInventoryUI* (container_type 8)
    constexpr uintptr_t g_pStorageUI         = 0xde5ab8; // CStorageUI* (container_type 4)
    constexpr uintptr_t g_pStarAvenueWnd     = 0xde5bbc; // CStarAvenueWnd*
    constexpr uintptr_t g_pItemDataMgr       = 0xdea3bc; // CItemDataMgr*
    constexpr uintptr_t g_pDragMgr           = 0xde5858; // CDragMgr* (+0x04 isDragging byte)
    constexpr uintptr_t g_pDiMouseObj        = 0xddff2c; // DirectInput mouse state (+0x81/+0x83 LMB, +0xA1/+0xA3 RMB)
    constexpr uintptr_t g_pDiKeyObj          = 0xddff30; // NiInputKeyboard* (+0x21..+0x60 256-bit current/prev key states)
    constexpr uintptr_t g_mouseCursorX       = 0xde6884; // int32_t client X
    constexpr uintptr_t g_mouseCursorY       = 0xde6888; // int32_t client Y
    constexpr uintptr_t g_mouseButtonBits    = 0xde688c; // uint8_t (LMB 0x01|0x08|0x40, RMB 0x04|0x10|0x80)
    constexpr uintptr_t g_pRootWnd           = 0xde66dc; // BaseWnd*
    constexpr uintptr_t g_pHoveredWnd        = 0xde66e4; // BaseWnd*
    constexpr uintptr_t g_pTopWnd            = 0xde6700; // BaseWnd* (active popup/topmost window drawn after overlays)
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
    constexpr uintptr_t fnTextSetText        = 0xa1ff80; // void __thiscall CText::SetText(const char*, uint32_t color, uint32_t unk)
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

inline bool GetBaseWndChildren(const uint8_t* wnd, uint8_t* const*& outBegin, uint8_t* const*& outEnd) {
    if (!IsValidPtr(wnd)) return false;
    outBegin = *reinterpret_cast<uint8_t* const* const*>(wnd + 0x30);
    outEnd   = *reinterpret_cast<uint8_t* const* const*>(wnd + 0x34);
    if (!IsValidPtr(outBegin) || !IsValidPtr(outEnd) || outEnd < outBegin) return false;
    return (outEnd - outBegin) <= 256;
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

// ---------------------------------------------------------------------------
// SpellNormalWnd (Skills -> Falar) + Item Use + Item Icon Texture + DragMgr
// Verified against GrandFantasia.exe v750.
// ---------------------------------------------------------------------------
namespace timer_addr {
    constexpr uintptr_t fnGetGameWnd       = 0x6D3F00; // CUIDialog* __cdecl(int windowId)
    constexpr uintptr_t fnCanUseItem       = 0x6ABB80; // bool __thiscall(mgr, uint32_t itemId, bool showMsg, bool ignoreReq)
    constexpr uintptr_t fnUseBagItem       = 0x6B0C00; // void __thiscall(mgr, int bagIdx, int slotIdx, int unused, const MsvcString* target, int ctype)
    constexpr uintptr_t fnGetFlatSlot      = 0x6A9700; // int16_t __thiscall(mgr, int ctype, int bagIdx, int slotIdx)
    constexpr uintptr_t fnGetCharCooldown  = 0x6934C0; // uint32_t __thiscall(player, uint32_t key)
    constexpr uintptr_t fnClearUiDrag      = 0xA11600; // void __thiscall(dragMgr)
    constexpr uintptr_t fnSetTexPool       = 0xA400E0; // int __cdecl(int poolId)
    constexpr uintptr_t fnRestoreTexPool   = 0xA40130; // void __cdecl(int poolId)
    constexpr uintptr_t fnMakeNiFixedStr   = 0x456D90; // const char* __cdecl(const char*)
    constexpr uintptr_t fnReleaseNiFixedStr= 0x624180; // void __thiscall(const char**)
    constexpr uintptr_t fnLoadUITexture    = 0xA0E510; // uint8_t* __cdecl(const char** fixedStr, uint8_t prepare)
    constexpr uintptr_t fnRttiCast         = 0xA7D837; // void* __cdecl(ptr, vfDelta, srcType, dstType, isRef)
    constexpr uintptr_t rttiCUIWndBase     = 0xDAB32C;
    constexpr uintptr_t rttiCUIDialog      = 0xDAB3BC;
    constexpr uintptr_t rttiCUIControl     = 0xDAB814;
    constexpr uintptr_t rttiSpellNormalWnd = 0xDAB9FC;
    constexpr uintptr_t g_pRenderer        = 0xDDD298;
    constexpr int       kSpellNormalWndId  = 0x4D;     // 77 = Skills -> Falar
    constexpr int       kInventoryWndId    = 0x04;     // 4  = Mochila
    constexpr int       kMenuWndId         = 0x06;     // 6  = Menu.xml (slots 2001..2036: 1..=, C1..=, A1..=)
    constexpr int       kShortcutWndId     = 0xF4;     // 244 = ShortcutBar.xml (slots 40000..40023: F1..F12, SF1..SF12)
    constexpr uintptr_t fnMenuExecute      = 0x6FE090; // void __thiscall(CMenuWnd*, int btnId)
    constexpr uintptr_t fnShortcutExecute  = 0x787990; // void __thiscall(CShortcutWnd*, int btnId)
    constexpr uintptr_t g_isLoadingScreen  = 0xde4b4c; // uint8_t (!= 0 while loadingframe.dds is active)
}

inline bool IsLoadingScreenActive() {
    return *reinterpret_cast<const uint8_t*>(timer_addr::g_isLoadingScreen) != 0;
}

struct MsvcString28 {
    uint32_t allocatorProxy = 0;
    char     buf[16]{};
    uint32_t size     = 0;
    uint32_t capacity = 15;
};
static_assert(sizeof(MsvcString28) == 28, "MsvcString28 must be 28 bytes");

inline uint8_t* GetGameWnd(int windowId) {
    using Fn = uint8_t* (__cdecl*)(int);
    uint8_t* wnd = reinterpret_cast<Fn>(timer_addr::fnGetGameWnd)(windowId);
    return IsValidPtr(wnd) ? wnd : nullptr;
}

inline uint8_t* GetSpellNormalWnd() {
    uint8_t* raw = GetGameWnd(timer_addr::kSpellNormalWndId);
    if (!raw) return nullptr;
    using CastFn = uint8_t* (__cdecl*)(uint8_t*, uint32_t, uintptr_t, uintptr_t, uint32_t);
    uint8_t* wnd = reinterpret_cast<CastFn>(timer_addr::fnRttiCast)(
        raw, 0, timer_addr::rttiCUIDialog, timer_addr::rttiSpellNormalWnd, 0);
    return IsValidPtr(wnd) ? wnd : raw;
}

inline int16_t GetSpellNormalPage(const uint8_t* spellNormalWnd) {
    if (!IsValidPtr(spellNormalWnd)) return -1;
    return *reinterpret_cast<const int16_t*>(spellNormalWnd + 0xA4);
}

inline bool IsLocalPlayerBusy(const uint8_t* player) {
    if (!IsValidPtr(player)) return true;
    return *reinterpret_cast<const uint8_t*>(player + 0x15A4) != 0;
}

inline uint32_t GetCharacterCooldownStart(uint8_t* player, uint32_t key) {
    if (!IsValidPtr(player) || key == 0) return 0;
    using Fn = uint32_t (__thiscall*)(uint8_t*, uint32_t);
    return reinterpret_cast<Fn>(timer_addr::fnGetCharCooldown)(player, key);
}

inline bool CanUseItem(uint8_t* mgr, uint32_t itemId) {
    if (!IsValidPtr(mgr) || itemId == 0) return false;
    using Fn = bool (__thiscall*)(uint8_t*, uint32_t, uint8_t, uint8_t);
    return reinterpret_cast<Fn>(timer_addr::fnCanUseItem)(mgr, itemId, 0, 0);
}

inline void UseBagItem(uint8_t* mgr, int bagIdx, int slotIdx, int containerType = 0) {
    if (!IsValidPtr(mgr) || bagIdx < 0 || slotIdx < 0) return;
    MsvcString28 emptyTarget{};
    using Fn = void (__thiscall*)(uint8_t*, int, int, int, const MsvcString28*, int);
    reinterpret_cast<Fn>(timer_addr::fnUseBagItem)(mgr, bagIdx, slotIdx, -1, &emptyTarget, containerType);
}

inline bool IsItemSlotLocked(const uint8_t* item) {
    if (!IsValidPtr(item)) return true;
    return *reinterpret_cast<const uint32_t*>(item + 0x70) != 0 ||
           *reinterpret_cast<const uint8_t*>(item + 0xA4) == 0;
}

inline uint32_t GetItemDataCastType(const uint8_t* itemData) {
    return IsValidPtr(itemData) ? *reinterpret_cast<const uint32_t*>(itemData + 0x190) : 0;
}

inline uint32_t GetItemDataCastMs(const uint8_t* itemData) {
    return IsValidPtr(itemData) ? *reinterpret_cast<const uint32_t*>(itemData + 0x194) : 0;
}

inline void GetItemDataIconStemRaw(const uint8_t* itemData, const char*& outPtr, uint32_t& outLen) {
    outPtr = nullptr;
    outLen = 0;
    if (!IsValidPtr(itemData)) return;
    // MSVC 2005 std::string (28 bytes) at +0x04.
    const uint8_t* str = itemData + 0x04;
    const uint32_t len = *reinterpret_cast<const uint32_t*>(str + 0x14);
    const uint32_t cap = *reinterpret_cast<const uint32_t*>(str + 0x18);
    if (len == 0 || len > 128 || cap < len) return;
    const char* raw = (cap < 0x10u)
        ? reinterpret_cast<const char*>(str + 0x04)
        : *reinterpret_cast<const char* const*>(str + 0x04);
    if (!IsValidPtr(raw)) return;
    outPtr = raw;
    outLen = len;
}

inline void ClearUiDrag() {
    uint8_t* dragMgr = *reinterpret_cast<uint8_t* const*>(addr::g_pDragMgr);
    if (!IsValidPtr(dragMgr)) return;
    if (*reinterpret_cast<const uint8_t*>(dragMgr + 0x04) == 0) return;
    using Fn = void (__thiscall*)(uint8_t*);
    reinterpret_cast<Fn>(timer_addr::fnClearUiDrag)(dragMgr);
}

inline bool GetDragMochilaItemInfo(uint32_t& outItemId, uint16_t& outSlotWndId) {
    outItemId    = 0;
    outSlotWndId = 0;
    const uint8_t* dragMgr = *reinterpret_cast<const uint8_t* const*>(addr::g_pDragMgr);
    if (!IsValidPtr(dragMgr)) return false;
    if (*reinterpret_cast<const uint8_t*>(dragMgr + 0x04) == 0) return false;

    uint8_t* dragSrcRaw = *reinterpret_cast<uint8_t* const*>(dragMgr + 0x08);
    if (!IsValidPtr(dragSrcRaw)) return false;

    using CastFn = uint8_t* (__cdecl*)(uint8_t*, uint32_t, uintptr_t, uintptr_t, uint32_t);
    uint8_t* ctrl = reinterpret_cast<CastFn>(timer_addr::fnRttiCast)(
        dragSrcRaw, 0, timer_addr::rttiCUIControl, timer_addr::rttiCUIWndBase, 0);
    if (!IsValidPtr(ctrl)) {
        ctrl = dragSrcRaw;
    }

    const uint8_t* parentCtrl = *reinterpret_cast<const uint8_t* const*>(ctrl + 0x24);
    if (!IsValidPtr(parentCtrl)) return false;
    const uint32_t parentWndId = *reinterpret_cast<const uint32_t*>(parentCtrl + 0x10);
    if (parentWndId != static_cast<uint32_t>(timer_addr::kInventoryWndId)) return false;

    const uint8_t* srcBase = *reinterpret_cast<const uint8_t* const*>(ctrl + 0x08);
    if (!IsValidPtr(srcBase)) return false;
    const uint32_t slotId = *reinterpret_cast<const uint32_t*>(srcBase + 0x04);
    if (slotId < 2001u || slotId > 2288u) return false;

    uint8_t* mgr = GetItemContainerMgr();
    if (!mgr) return false;
    uint16_t bagId = 0, slotIdx = 0;
    if (!SlotToBagAndIndex(mgr, 0, static_cast<int>(slotId - 2001u), bagId, slotIdx)) return false;
    const uint8_t* item = GetSlotItemPtr(mgr, 0, bagId, slotIdx);
    const uint32_t itemId = GetItemId(item);
    if (itemId == 0) return false;

    outItemId    = itemId;
    outSlotWndId = static_cast<uint16_t>(slotId);
    return true;
}

inline int CountMochilaItem(const uint8_t* mgr, uint32_t itemId, uint16_t& outFirstBag, uint16_t& outFirstSlot, bool& outFirstLocked) {
    outFirstBag    = 0;
    outFirstSlot   = 0;
    outFirstLocked = false;
    if (!IsValidPtr(mgr) || itemId == 0) return 0;

    const auto* sentinel = *reinterpret_cast<const BagMapNode* const*>(mgr + 0x04);
    if (!IsValidPtr(sentinel)) return 0;

    // Traverse in-order RB-tree of Mochila bags (bag 0..N) so lowest bag/slot wins cleanly.
    const BagMapNode* stack[32]{};
    int sp = 0;
    const BagMapNode* cur = sentinel->parent;
    int total = 0;
    bool foundFirstUnlocked = false;
    bool foundAny = false;
    int guard = 0;

    while ((IsValidPtr(cur) && cur != sentinel && cur->isNil == 0) || sp > 0) {
        if (++guard > 128) break;
        while (IsValidPtr(cur) && cur != sentinel && cur->isNil == 0 && sp < 32) {
            stack[sp++] = cur;
            cur = cur->left;
        }
        if (sp == 0) break;
        cur = stack[--sp];

        const CItemContainer* cont = cur->container;
        if (IsValidPtr(cont) && IsValidPtr(cont->begin) && IsValidPtr(cont->end)) {
            const int count = cont->slotCount();
            for (int s = 0; s < count && s < 64; ++s) {
                const uint8_t* item = cont->begin[s];
                if (!IsValidPtr(item)) continue;
                if (GetItemId(item) != itemId) continue;
                const int16_t st = GetItemStackCount(item);
                if (st <= 0) continue;
                total += static_cast<int>(st);
                const bool locked = IsItemSlotLocked(item);
                if (!foundAny || (!foundFirstUnlocked && !locked)) {
                    outFirstBag    = cur->bagId;
                    outFirstSlot   = static_cast<uint16_t>(s);
                    outFirstLocked = locked;
                    foundAny = true;
                    if (!locked) foundFirstUnlocked = true;
                }
            }
        }
        cur = cur->right;
    }
    return total;
}

inline void* ResolvePoolD3D9Texture(int poolId, const char* fileName) {
    if (!fileName || fileName[0] == '\0') return nullptr;

    using SetPoolFn     = int (__cdecl*)(int);
    using RestorePoolFn = void (__cdecl*)(int);
    using MakeStrFn     = const char* (__cdecl*)(const char*);
    using RelStrFn      = void (__thiscall*)(const char**);
    using LoadTexFn     = uint8_t* (__cdecl*)(const char**, uint8_t);

    const int prevPool = reinterpret_cast<SetPoolFn>(timer_addr::fnSetTexPool)(poolId);
    const char* fixedStr = reinterpret_cast<MakeStrFn>(timer_addr::fnMakeNiFixedStr)(fileName);
    uint8_t* gameTex = nullptr;
    if (fixedStr) {
        gameTex = reinterpret_cast<LoadTexFn>(timer_addr::fnLoadUITexture)(&fixedStr, 1);
        reinterpret_cast<RelStrFn>(timer_addr::fnReleaseNiFixedStr)(&fixedStr);
    }
    reinterpret_cast<RestorePoolFn>(timer_addr::fnRestoreTexPool)(prevPool);

    if (!IsValidPtr(gameTex)) return nullptr;
    uint8_t* const* maps = *reinterpret_cast<uint8_t* const* const*>(gameTex + 0x24);
    if (!IsValidPtr(maps)) return nullptr;
    uint8_t* baseMap = maps[0];
    if (!IsValidPtr(baseMap)) return nullptr;
    uint8_t* srcTex = *reinterpret_cast<uint8_t* const*>(baseMap + 0x08);
    if (!IsValidPtr(srcTex)) return nullptr;

    uint8_t* texData = *reinterpret_cast<uint8_t* const*>(srcTex + 0x28);
    if (!IsValidPtr(texData)) {
        // Trigger NiSourceTexture::Prepare (vtable + 0x58) once if GPU texture wasn't uploaded yet.
        void** vt = *reinterpret_cast<void***>(srcTex);
        if (IsValidPtr(vt)) {
            using PrepFn = bool (__thiscall*)(uint8_t*);
            reinterpret_cast<PrepFn>(vt[0x58 / 4])(srcTex);
            texData = *reinterpret_cast<uint8_t* const*>(srcTex + 0x28);
        }
    }
    if (!IsValidPtr(texData)) return nullptr;
    void* d3dTex = *reinterpret_cast<void* const*>(texData + 0x5C);
    return IsValidPtr(d3dTex) ? d3dTex : nullptr;
}

inline void* ResolveUITexture(const char* ddsName) {
    return ResolvePoolD3D9Texture(0x0D, ddsName);
}

inline void* ResolveItemIconD3D9Texture(uint32_t itemId) {
    const uint8_t* itemData = GetItemData(itemId);
    const char* rawPtr = nullptr;
    uint32_t rawLen = 0;
    GetItemDataIconStemRaw(itemData, rawPtr, rawLen);
    if (!rawPtr || rawLen == 0) return nullptr;

    char fileBuf[160]{};
    const size_t copyLen = (rawLen < sizeof(fileBuf) - 5) ? rawLen : (sizeof(fileBuf) - 5);
    for (size_t i = 0; i < copyLen; ++i) {
        fileBuf[i] = rawPtr[i];
    }
    fileBuf[copyLen + 0] = '.';
    fileBuf[copyLen + 1] = 'd';
    fileBuf[copyLen + 2] = 'd';
    fileBuf[copyLen + 3] = 's';
    fileBuf[copyLen + 4] = '\0';

    return ResolvePoolD3D9Texture(0x0E, fileBuf);
}

// Transparent / floating / edge HUD dialogs that should never occlude overlays.
inline bool IsTransparentHudOverlay(const uint8_t* dlg) {
    if (!IsValidPtr(dlg)) return true;
    const uintptr_t vtbl = *reinterpret_cast<const uintptr_t*>(dlg);
    switch (vtbl) {
        case 0x00CFAB4Cu: // CMenuWnd (Menu.xml)
        case 0x00CFFE9Cu: // CShortcutWnd (ShortcutBar.xml)
        case 0x00CFC834u: // CChannelWnd (Channel.xml - Chat)
        case 0x00D08AA4u: // CQuestAutoNotifyWnd (QuestAutoNotify.xml)
        case 0x00D0918Cu: // CConstantMessageWnd (ConstantMessageWnd.xml)
        case 0x00D07C94u: // CNotifyWnd (Notify.xml)
        case 0x00D072D4u: // CCastingBarWnd (CastingBar.xml)
        case 0x00D05A84u: // CScreenMessageWnd (ScreenMessage.xml)
        case 0x00D0F93Cu: // CProgressWnd (Progress.xml)
        case 0x00D0D58Cu: // CSceneEventStateWnd (SceneEventState.xml)
        case 0x00D007CCu: // CTreasureInfoWnd (TreasureInfo.xml)
            return true;
        default:
            return false;
    }
}

inline bool IsPermanentHudDialog(const uint8_t* dlg) {
    if (IsTransparentHudOverlay(dlg)) return true;
    const uintptr_t vtbl = *reinterpret_cast<const uintptr_t*>(dlg);
    switch (vtbl) {
        case 0x00D049DCu: // CQuestTraceWnd (QuestTraceWnd.xml - Buscador)
        case 0x00D0F264u: // QuestTrace secondary (QuestTraceWnd.xml)
        case 0x00D08C2Cu: // CRadarWnd (Radar.xml - Minimap)
        case 0x00D08F94u: // CBasicCharWnd (BasicChar.xml)
        case 0x00D0909Cu: // CTargetWnd (Target.xml)
        case 0x00D01224u: // CTinyClockWnd (TinyClock.xml)
            return true;
        default:
            return false;
    }
}

} // namespace gf
