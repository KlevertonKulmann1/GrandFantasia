#include "AutoSortHook.hpp"
#include "GameStructs.hpp"
#include "HookEngine.hpp"
#include "Logger.hpp"
#include "SlotLockManager.hpp"

#include <algorithm>
#include <cstdint>
#include <unordered_map>
#include <vector>

namespace feat {
namespace {

using AutoSortFn = void (__thiscall*)(uint8_t* mgr, int containerType);

hook::InlineHook g_hkAutoSort{};
AutoSortFn       g_origAutoSort = nullptr;

struct UnlockedSlot {
    uint16_t bagId      = 0;
    uint16_t slotIdx    = 0;
    int      uid        = 0;
    uint32_t itemId     = 0;
    int16_t  stackCount = 0;
    uint16_t specialUid = 0;
    uint32_t sortType   = 0x35;
    uint32_t itemType   = 0;
    uint32_t equipType  = 0;
    uint16_t specialLvl = 0;
    uint16_t maxStack   = 0;
};

struct SortMove {
    uint16_t srcBag;
    uint16_t srcSlot;
    uint16_t dstBag;
    uint16_t dstSlot;
};

bool IsSupportedContainerType(int containerType) {
    return containerType == 0 || containerType == 4 || containerType == 8;
}

size_t GetBagMapHeadOffset(int containerType) {
    // Returns offset to MSVC8 std::map::_Myhead (sentinel node) inside CItemContainerMgr.
    switch (containerType) {
        case 0:  return 0x04; // Player inventory (map at +0x00, _Myhead at +0x04)
        case 8:  return 0x10; // Sprite inventory (map at +0x0C, _Myhead at +0x10)
        case 4:  return 0x28; // Bank / Storage   (map at +0x24, _Myhead at +0x28)
        default: return 0;
    }
}

void CollectBagsInOrder(const gf::BagMapNode* node,
                        const gf::BagMapNode* sentinel,
                        std::vector<const gf::BagMapNode*>& outNodes,
                        int depth = 0) {
    if (!gf::IsValidPtr(node) || node == sentinel || node->isNil != 0 || depth > 32) return;
    CollectBagsInOrder(node->left, sentinel, outNodes, depth + 1);
    outNodes.push_back(node);
    CollectBagsInOrder(node->right, sentinel, outNodes, depth + 1);
}

std::vector<UnlockedSlot> CollectUnlockedSlots(uint8_t* mgr, int containerType) {
    std::vector<UnlockedSlot> out;
    const size_t headOff = GetBagMapHeadOffset(containerType);
    if (headOff == 0) return out;

    const auto* sentinel = *reinterpret_cast<const gf::BagMapNode* const*>(mgr + headOff);
    if (!gf::IsValidPtr(sentinel)) return out;

    std::vector<const gf::BagMapNode*> bagNodes;
    CollectBagsInOrder(sentinel->parent, sentinel, bagNodes);

    int uidCounter = 0;
    for (const gf::BagMapNode* bn : bagNodes) {
        // For Bank/Storage (type 4), skip inactive/expired rented bags (mirrors 0x6b9e88).
        if (containerType == 4 && !gf::IsStorageBagActive(mgr, bn->bagId)) {
            continue;
        }

        const gf::CItemContainer* cont = bn->container;
        if (!gf::IsValidPtr(cont)) continue;
        const int count = cont->slotCount();
        for (int s = 0; s < count && s <= 0xFFFF; ++s) {
            const uint16_t bagId   = bn->bagId;
            const uint16_t slotIdx = static_cast<uint16_t>(s);
            if (SlotLockManager::IsLocked(containerType, bagId, slotIdx)) continue;

            const uint8_t* item = cont->begin[s];
            const uint32_t itemId = gf::GetItemId(item);

            UnlockedSlot entry{};
            entry.bagId   = bagId;
            entry.slotIdx = slotIdx;
            entry.uid     = uidCounter++;
            entry.itemId  = itemId;

            if (itemId != 0) {
                entry.stackCount = gf::GetItemStackCount(item);
                entry.specialUid = gf::GetItemSpecialUid(item);
                entry.specialLvl = gf::GetItemSpecialLevel(item);
                const uint8_t* data = gf::GetItemData(itemId);
                if (gf::IsValidPtr(data)) {
                    entry.sortType  = gf::GetItemDataSortType(data);
                    entry.itemType  = gf::GetItemDataType(data);
                    entry.equipType = gf::GetItemDataEquipType(data);
                    entry.maxStack  = gf::GetItemDataMaxStack(data);
                }
            }
            out.push_back(entry);
        }
    }
    return out;
}

void CopyItemState(UnlockedSlot& dst, const UnlockedSlot& src) {
    dst.uid        = src.uid;
    dst.itemId     = src.itemId;
    dst.stackCount = src.stackCount;
    dst.specialUid = src.specialUid;
    dst.sortType   = src.sortType;
    dst.itemType   = src.itemType;
    dst.equipType  = src.equipType;
    dst.specialLvl = src.specialLvl;
    dst.maxStack   = src.maxStack;
}

void ClearItemState(UnlockedSlot& slot) {
    slot.itemId     = 0;
    slot.stackCount = 0;
    slot.specialUid = 0;
    slot.sortType   = 0x35;
    slot.itemType   = 0;
    slot.equipType  = 0;
    slot.specialLvl = 0;
    slot.maxStack   = 0;
}

void SwapItemState(UnlockedSlot& a, UnlockedSlot& b) {
    UnlockedSlot tmp = a;
    CopyItemState(a, b);
    CopyItemState(b, tmp);
}

void RunLockedAwareSort(uint8_t* mgr, int containerType) {
    std::vector<UnlockedSlot> cur = CollectUnlockedSlots(mgr, containerType);
    if (cur.empty()) return;

    std::vector<SortMove> moves;

    // Step 1: Merge partial stacks among unlocked slots only (mirrors 0x6b9ff0..0x6ba394).
    std::unordered_map<uint32_t, size_t> partialIdx;
    for (size_t i = 0; i < cur.size(); ++i) {
        if (cur[i].itemId == 0 || cur[i].maxStack <= 1 || cur[i].specialUid != 0) continue;

        auto it = partialIdx.find(cur[i].itemId);
        if (it == partialIdx.end()) {
            if (cur[i].stackCount < static_cast<int16_t>(cur[i].maxStack)) {
                partialIdx[cur[i].itemId] = i;
            }
            continue;
        }

        const size_t dst = it->second;
        if (cur[dst].stackCount == static_cast<int16_t>(cur[dst].maxStack)) {
            partialIdx.erase(it);
            if (cur[i].stackCount < static_cast<int16_t>(cur[i].maxStack)) {
                partialIdx[cur[i].itemId] = i;
            }
            continue;
        }

        moves.push_back({cur[i].bagId, cur[i].slotIdx, cur[dst].bagId, cur[dst].slotIdx});

        const int combined = static_cast<int>(cur[dst].stackCount) + static_cast<int>(cur[i].stackCount);
        const int maxStack = static_cast<int>(cur[dst].maxStack);
        if (combined <= maxStack) {
            cur[dst].stackCount = static_cast<int16_t>(combined);
            ClearItemState(cur[i]);
            if (combined == maxStack) {
                partialIdx.erase(it);
            }
        } else {
            cur[i].stackCount   = static_cast<int16_t>(combined - maxStack);
            cur[dst].stackCount = static_cast<int16_t>(maxStack);
            it->second = i;
        }
    }

    // Step 2: Compute desired sorted order across unlocked slots (mirrors 0x6b94b0).
    std::vector<UnlockedSlot> target = cur;
    std::stable_sort(target.begin(), target.end(), [](const UnlockedSlot& a, const UnlockedSlot& b) {
        if ((a.itemId == 0) != (b.itemId == 0)) {
            return a.itemId != 0; // non-empty items first, empty slots at end
        }
        if (a.itemId == 0) return false;
        if (a.sortType   != b.sortType)   return a.sortType   < b.sortType;
        if (a.itemType   != b.itemType)   return a.itemType   < b.itemType;
        if (a.equipType  != b.equipType)  return a.equipType  < b.equipType;
        if (a.specialLvl != b.specialLvl) return a.specialLvl < b.specialLvl;
        if (a.itemId     != b.itemId)     return a.itemId     < b.itemId;
        const int16_t cntA = (a.maxStack > 1) ? a.stackCount : 1;
        const int16_t cntB = (b.maxStack > 1) ? b.stackCount : 1;
        return cntA < cntB;
    });

    // Step 3: Emit swap moves to transform `cur` into `target`.
    for (size_t j = 0; j < cur.size(); ++j) {
        if (target[j].itemId == 0 && cur[j].itemId == 0) continue;
        if (cur[j].uid == target[j].uid) continue;

        size_t p = j + 1;
        while (p < cur.size() && cur[p].uid != target[j].uid) {
            ++p;
        }
        if (p >= cur.size()) continue;

        const bool indistinguishable =
            cur[j].itemId != 0 &&
            cur[j].itemId == cur[p].itemId &&
            cur[j].stackCount == cur[p].stackCount &&
            cur[j].specialUid == 0 &&
            cur[p].specialUid == 0;
        if (!indistinguishable) {
            moves.push_back({cur[p].bagId, cur[p].slotIdx, cur[j].bagId, cur[j].slotIdx});
        }
        SwapItemState(cur[j], cur[p]);
    }

    celog::Write("AutoSort ctype=%d unlockedSlots=%u moves=%u",
                 containerType, static_cast<unsigned>(cur.size()), static_cast<unsigned>(moves.size()));
    if (moves.empty()) return;

    // Step 4: Send single AutoSortItem packet using MSVC8 std::vector<uint16_t> layout.
    std::vector<uint16_t> srcBags, srcSlots, dstBags, dstSlots;
    srcBags.reserve(moves.size());
    srcSlots.reserve(moves.size());
    dstBags.reserve(moves.size());
    dstSlots.reserve(moves.size());
    for (const SortMove& m : moves) {
        srcBags.push_back(m.srcBag);
        srcSlots.push_back(m.srcSlot);
        dstBags.push_back(m.dstBag);
        dstSlots.push_back(m.dstSlot);
    }

    auto makeMsvcVec = [](std::vector<uint16_t>& v) {
        gf::MsvcVectorU16 mv{};
        mv.first = v.data();
        mv.last  = v.data() + v.size();
        mv.end   = mv.last;
        return mv;
    };

    gf::SendAutoSortPacket(containerType,
                           makeMsvcVec(srcBags), makeMsvcVec(srcSlots),
                           makeMsvcVec(dstBags), makeMsvcVec(dstSlots));
}

void __fastcall HookedAutoSort(uint8_t* mgr, void* /*edx*/, int containerType) {
    if (!IsSupportedContainerType(containerType) || !gf::IsValidPtr(mgr)) {
        g_origAutoSort(mgr, containerType);
        return;
    }

    if (!SlotLockManager::EnsureLoadedForCurrentChar() || !SlotLockManager::HasAnyLocks(containerType)) {
        g_origAutoSort(mgr, containerType);
        return;
    }

    RunLockedAwareSort(mgr, containerType);
}

} // namespace

bool InstallAutoSortHook() {
    return hook::Install(g_hkAutoSort,
                         reinterpret_cast<void*>(gf::addr::fnAutoSort),
                         reinterpret_cast<void*>(HookedAutoSort),
                         reinterpret_cast<void**>(&g_origAutoSort));
}

void RemoveAutoSortHook() {
    hook::Remove(g_hkAutoSort);
}

} // namespace feat
