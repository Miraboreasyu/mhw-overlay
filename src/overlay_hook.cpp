#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#include "overlay_hook.h"

#include <windows.h>
#include <intrin.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <mutex>

namespace mhw_overlay {
namespace hook {
namespace {

constexpr std::size_t kCodePageSize  = 0x1000U; // 4 KB strict W^X PAGE_EXECUTE_READ page
constexpr std::size_t kPoolPageCount = 4U;      // 16 KB reservation (we only hook 2 sites, + headroom)
constexpr std::size_t kPoolSize      = kCodePageSize * kPoolPageCount;
constexpr std::size_t kMaxDetours    = 8U;

struct DetourEntry {
    bool           valid             = false;
    bool           active            = false;
    bool           externallyChained = false;
    bool           fromPool          = false;
    std::uintptr_t site              = 0U;
    std::uintptr_t relay             = 0U;
    std::uint8_t   orig5[5]{};
    std::uint8_t   jmp5[5]{};
};

std::mutex     g_mx;
std::uintptr_t g_moduleLo   = 0U;
std::uintptr_t g_moduleHi   = 0U;
std::uintptr_t g_poolBase   = 0U;
std::uint32_t  g_poolMask   = 0U;
DetourEntry    g_detours[kMaxDetours]{};
std::size_t    g_detourCount = 0U;

bool InRel32(std::uintptr_t from, std::uintptr_t to) noexcept {
    const std::int64_t delta = static_cast<std::int64_t>(to) - static_cast<std::int64_t>(from);
    return delta >= INT32_MIN && delta <= INT32_MAX;
}

bool TryReadPtrSEH(std::uintptr_t addr, std::uintptr_t& outVal) noexcept {
    __try {
        outVal = *reinterpret_cast<const std::uintptr_t*>(addr);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

void EmitAbsJmp14(std::uint8_t* dst, std::uintptr_t target) noexcept {
    dst[0] = 0xFF;
    dst[1] = 0x25;
    dst[2] = 0x00;
    dst[3] = 0x00;
    dst[4] = 0x00;
    dst[5] = 0x00;
    const auto t64 = static_cast<std::uint64_t>(target);
    std::memcpy(dst + 6U, &t64, 8U);
}

std::uintptr_t TryAllocRegionAt(std::uintptr_t addr,
                                std::size_t size,
                                DWORD allocType,
                                DWORD prot) noexcept {
    void* p = ::VirtualAlloc(reinterpret_cast<void*>(addr), size, allocType, prot);
    return reinterpret_cast<std::uintptr_t>(p);
}

std::uintptr_t ReserveNearRegion(std::uintptr_t minAddr,
                                 std::uintptr_t maxAddr,
                                 std::uintptr_t anchor,
                                 std::size_t allocSize,
                                 bool commitImmediately) noexcept {
    if (allocSize == 0U || maxAddr <= minAddr + allocSize) return 0U;

    SYSTEM_INFO si{};
    ::GetSystemInfo(&si);
    const std::uintptr_t gran  = si.dwAllocationGranularity ? si.dwAllocationGranularity : 0x10000ULL;
    const std::uintptr_t sysLo = reinterpret_cast<std::uintptr_t>(si.lpMinimumApplicationAddress);
    const std::uintptr_t sysHi = reinterpret_cast<std::uintptr_t>(si.lpMaximumApplicationAddress);

    minAddr = (std::max<std::uintptr_t>)(minAddr, (std::max<std::uintptr_t>)(gran, sysLo));
    maxAddr = (std::min<std::uintptr_t>)(maxAddr, sysHi);
    if (maxAddr <= minAddr + allocSize) return 0U;
    if (anchor < minAddr) anchor = minAddr;
    if (anchor > maxAddr) anchor = maxAddr;

    const DWORD allocType = commitImmediately ? (MEM_RESERVE | MEM_COMMIT) : MEM_RESERVE;
    const DWORD prot      = commitImmediately ? PAGE_READWRITE : PAGE_NOACCESS;

    // 1. Scan downward from anchor
    std::uintptr_t cur = anchor;
    for (int iter = 0; iter < 500000 && cur > minAddr; ++iter) {
        MEMORY_BASIC_INFORMATION mbi{};
        if (::VirtualQuery(reinterpret_cast<LPCVOID>(cur - 1U), &mbi, sizeof(mbi)) == 0U) {
            break;
        }
        const auto regBase = reinterpret_cast<std::uintptr_t>(mbi.BaseAddress);
        const auto regEnd  = regBase + mbi.RegionSize;
        if (mbi.State == MEM_FREE) {
            const std::uintptr_t lo = (std::max)(minAddr, regBase);
            const std::uintptr_t hi = (std::min)(cur, regEnd);
            if (hi >= lo + allocSize) {
                std::uintptr_t cand = (hi - allocSize) & ~(gran - 1ULL);
                for (int tries = 0; tries < 4096 && cand >= lo; ++tries) {
                    if (cand + allocSize <= hi) {
                        if (std::uintptr_t p = TryAllocRegionAt(cand, allocSize, allocType, prot)) {
                            return p;
                        }
                    }
                    if (cand < gran) break;
                    cand -= gran;
                }
            }
        }
        if (regBase <= minAddr || regBase >= cur) break;
        cur = regBase;
    }

    // 2. Scan upward from anchor
    cur = anchor;
    for (int iter = 0; iter < 500000 && cur + allocSize <= maxAddr; ++iter) {
        MEMORY_BASIC_INFORMATION mbi{};
        if (::VirtualQuery(reinterpret_cast<LPCVOID>(cur), &mbi, sizeof(mbi)) == 0U) {
            break;
        }
        const auto regBase = reinterpret_cast<std::uintptr_t>(mbi.BaseAddress);
        const auto regEnd  = regBase + mbi.RegionSize;
        if (mbi.State == MEM_FREE) {
            const std::uintptr_t lo = (std::max)(minAddr, regBase);
            const std::uintptr_t hi = (std::min)(maxAddr, regEnd);
            std::uintptr_t cand = (lo + gran - 1ULL) & ~(gran - 1ULL);
            for (int tries = 0; tries < 4096 && cand + allocSize <= hi; ++tries) {
                if (std::uintptr_t p = TryAllocRegionAt(cand, allocSize, allocType, prot)) {
                    return p;
                }
                cand += gran;
            }
        }
        if (regEnd <= cur || regEnd >= maxAddr) break;
        cur = regEnd;
    }

    // 3. Fallback: OS-chosen region validated within [minAddr, maxAddr)
    void* rejected[32]{};
    int rejectedCount = 0;
    std::uintptr_t chosen = 0U;
    for (int probe = 0; probe < 32; ++probe) {
        void* p = ::VirtualAlloc(nullptr, allocSize, allocType, prot);
        if (!p) break;
        const auto addr = reinterpret_cast<std::uintptr_t>(p);
        if (addr >= minAddr && addr + allocSize <= maxAddr) {
            chosen = addr;
            break;
        }
        rejected[rejectedCount++] = p;
    }
    for (int i = 0; i < rejectedCount; ++i) {
        ::VirtualFree(rejected[i], 0U, MEM_RELEASE);
    }
    return chosen;
}

std::uintptr_t AllocPageFromPool(std::uintptr_t site) noexcept {
    if (!g_poolBase) return 0U;
    for (std::size_t idx = 0U; idx < kPoolPageCount; ++idx) {
        if ((g_poolMask & (1U << idx)) != 0U) continue;
        const std::uintptr_t page = g_poolBase + idx * kCodePageSize;
        if (!InRel32(site + 5U, page)) continue;
        if (!::VirtualAlloc(reinterpret_cast<void*>(page), kCodePageSize, MEM_COMMIT, PAGE_READWRITE)) {
            continue;
        }
        g_poolMask |= (1U << idx);
        return page;
    }
    return 0U;
}

void ReleasePage(std::uintptr_t page, bool fromPool) noexcept {
    if (!page) return;
    if (fromPool) {
        if (g_poolBase && page >= g_poolBase && page < g_poolBase + kPoolSize) {
            const std::size_t idx = (page - g_poolBase) / kCodePageSize;
            ::VirtualFree(reinterpret_cast<void*>(page), kCodePageSize, MEM_DECOMMIT);
            g_poolMask &= ~(1U << idx);
        }
        return;
    }
    ::VirtualFree(reinterpret_cast<void*>(page), 0U, MEM_RELEASE);
}

bool CompareAndPatch5BytesAtomic(std::uintptr_t site,
                                 const std::uint8_t expected5[5],
                                 const std::uint8_t new5[5]) noexcept {
    DWORD oldProt = 0;
    if (!::VirtualProtect(reinterpret_cast<void*>(site), 8U, PAGE_EXECUTE_READWRITE, &oldProt)) {
        return false;
    }

    bool patched = false;
    if ((site & 0x7ULL) == 0ULL) {
        auto* qwordPtr = reinterpret_cast<volatile LONG64*>(site);
        LONG64 cur = *qwordPtr;
        for (;;) {
            if (std::memcmp(&cur, expected5, 5U) != 0) {
                patched = false;
                break;
            }
            LONG64 desired = cur;
            std::memcpy(&desired, new5, 5U);
            const LONG64 prev = _InterlockedCompareExchange64(qwordPtr, desired, cur);
            if (prev == cur) {
                patched = true;
                break;
            }
            cur = prev;
        }
    } else {
        if (std::memcmp(reinterpret_cast<const void*>(site), expected5, 5U) == 0) {
            std::memcpy(reinterpret_cast<void*>(site), new5, 5U);
            patched = true;
        }
    }

    DWORD tmp = 0;
    ::VirtualProtect(reinterpret_cast<void*>(site), 8U, oldProt, &tmp);
    if (patched) {
        ::FlushInstructionCache(::GetCurrentProcess(), reinterpret_cast<void*>(site), 8U);
    }
    return patched;
}

bool EmitDetourSlot5(std::uintptr_t site,
                     void* detourFn,
                     const std::uint8_t expected5[5],
                     std::uintptr_t slotBase,
                     DetourEntry& outEntry,
                     void** outOrigTrampoline,
                     bool* outWasChained,
                     std::uintptr_t* outChainedTarget) noexcept {
    const auto* cur = reinterpret_cast<const std::uint8_t*>(site);
    const bool matchesExpected = (std::memcmp(cur, expected5, 5U) == 0);
    const bool isAlreadyRelJmp = (cur[0] == 0xE9);
    const bool isAlreadyIndJmp = (cur[0] == 0xFF && cur[1] == 0x25);
    if (!matchesExpected && !isAlreadyRelJmp && !isAlreadyIndJmp) {
        return false;
    }
    if (!InRel32(site + 5U, slotBase)) {
        return false;
    }

    auto* out = reinterpret_cast<std::uint8_t*>(slotBase);
    // [0..13] Relay: FF 25 00 00 00 00 <u64 detourFn>
    EmitAbsJmp14(out, reinterpret_cast<std::uintptr_t>(detourFn));

    // [16..] Trampoline (matches mhw_rng relay+16 convention)
    const std::uintptr_t trampAddr = slotBase + 16U;
    auto* tramp = out + 16U;

    bool chained = false;
    std::uintptr_t prevTarget = 0U;
    if (isAlreadyRelJmp && !matchesExpected) {
        chained = true;
        std::int32_t prevRel = 0;
        std::memcpy(&prevRel, cur + 1U, 4U);
        prevTarget = static_cast<std::uintptr_t>(
            static_cast<std::int64_t>(site + 5U) + prevRel);
        EmitAbsJmp14(tramp, prevTarget);
    } else if (isAlreadyIndJmp && !matchesExpected) {
        chained = true;
        std::int32_t disp = 0;
        std::memcpy(&disp, cur + 2U, 4U);
        const std::uintptr_t ptrAddr = static_cast<std::uintptr_t>(
            static_cast<std::int64_t>(site + 6U) + disp);
        if (!TryReadPtrSEH(ptrAddr, prevTarget) ||
            prevTarget < 0x10000ULL || prevTarget > 0x00007FFFFFFF0000ULL) {
            return false;
        }
        EmitAbsJmp14(tramp, prevTarget);
    } else {
        std::memcpy(tramp, expected5, 5U);
        EmitAbsJmp14(tramp + 5U, site + 5U);
    }

    outEntry                   = DetourEntry{};
    outEntry.valid             = true;
    outEntry.active            = false;
    outEntry.externallyChained = false;
    outEntry.site              = site;
    outEntry.relay             = slotBase;
    std::memcpy(outEntry.orig5, cur, 5U);

    outEntry.jmp5[0] = 0xE9;
    const auto rel = static_cast<std::int32_t>(
        static_cast<std::int64_t>(slotBase) - static_cast<std::int64_t>(site + 5U));
    std::memcpy(outEntry.jmp5 + 1U, &rel, 4U);

    if (outOrigTrampoline) *outOrigTrampoline = reinterpret_cast<void*>(trampAddr);
    if (outWasChained)     *outWasChained     = chained;
    if (outChainedTarget)  *outChainedTarget  = prevTarget;
    return true;
}

void FormatErrWithBytesSEH(std::uintptr_t site,
                           const char* stage,
                           char* outErrBuf,
                           std::size_t errBufCap) noexcept {
    if (!outErrBuf || errBufCap == 0U) return;
    std::uint8_t b[8]{};
    __try {
        if (site) std::memcpy(b, reinterpret_cast<const void*>(site), 8U);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
    std::snprintf(outErrBuf, errBufCap,
                  "%s (gle=%lu, cur=%02X %02X %02X %02X %02X %02X)",
                  stage, ::GetLastError(), b[0], b[1], b[2], b[3], b[4], b[5]);
}

} // namespace

bool InitPool(std::uintptr_t moduleLo, std::uintptr_t moduleHi) noexcept {
    std::lock_guard<std::mutex> lk(g_mx);
    g_moduleLo = moduleLo;
    g_moduleHi = moduleHi;
    if (g_poolBase) return true;
    if (!moduleLo || moduleHi <= moduleLo) return false;

    const std::uintptr_t minAddr = (moduleHi > 0x7E000000ULL) ? (moduleHi - 0x7E000000ULL) : 0x10000ULL;
    const std::uintptr_t maxAddr = moduleLo + 0x7E000000ULL;
    g_poolBase = ReserveNearRegion(minAddr, maxAddr, moduleLo, kPoolSize, /*commitImmediately=*/false);
    g_poolMask = 0U;
    return g_poolBase != 0U;
}

bool CheckUnpackedTailSEH(std::uintptr_t site,
                          std::size_t tailOff,
                          const std::uint8_t* expectedTail,
                          std::size_t tailLen) noexcept {
    if (!site || !expectedTail || tailLen == 0U) return false;
    __try {
        return std::memcmp(reinterpret_cast<const void*>(site + tailOff), expectedTail, tailLen) == 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool InstallDetour5(std::uintptr_t site,
                    void* detourFn,
                    void** outOrigTrampoline,
                    const std::uint8_t expected5[5],
                    bool* outWasChained,
                    std::uintptr_t* outChainedTarget,
                    std::uintptr_t* outRelay,
                    char* outErrBuf,
                    std::size_t errBufCap) noexcept {
    std::lock_guard<std::mutex> lk(g_mx);
    if (!site || !detourFn || !outOrigTrampoline || !expected5 || g_detourCount >= kMaxDetours) {
        FormatErrWithBytesSEH(site, "invalid-args", outErrBuf, errBufCap);
        return false;
    }

    bool fromPool = false;
    std::uintptr_t page = AllocPageFromPool(site);
    if (page != 0U) {
        fromPool = true;
    } else {
        const std::uintptr_t minAddr = (site > 0x7E000000ULL) ? (site - 0x7E000000ULL) : 0x10000ULL;
        const std::uintptr_t maxAddr = site + 0x7E000000ULL;
        page = ReserveNearRegion(minAddr, maxAddr, site, kCodePageSize, /*commitImmediately=*/true);
    }
    if (!page) {
        FormatErrWithBytesSEH(site, "alloc-near-failed", outErrBuf, errBufCap);
        return false;
    }
    std::memset(reinterpret_cast<void*>(page), 0xCC, kCodePageSize);

    DetourEntry entry{};
    void* trampPtr = nullptr;
    bool chained = false;
    std::uintptr_t prevTarget = 0U;
    if (!EmitDetourSlot5(site, detourFn, expected5, page, entry, &trampPtr, &chained, &prevTarget)) {
        FormatErrWithBytesSEH(site, "emit-mismatch", outErrBuf, errBufCap);
        ReleasePage(page, fromPool);
        return false;
    }

    DWORD oldProt = 0;
    if (!::VirtualProtect(reinterpret_cast<void*>(page), kCodePageSize, PAGE_EXECUTE_READ, &oldProt)) {
        FormatErrWithBytesSEH(site, "protect-wx-failed", outErrBuf, errBufCap);
        ReleasePage(page, fromPool);
        return false;
    }
    ::FlushInstructionCache(::GetCurrentProcess(), reinterpret_cast<void*>(page), kCodePageSize);

    // Publish trampoline atomically BEFORE patching `site`.
    void* const prevPublished = *outOrigTrampoline;
    _InterlockedExchangePointer(reinterpret_cast<void* volatile*>(outOrigTrampoline), trampPtr);

    if (!CompareAndPatch5BytesAtomic(site, entry.orig5, entry.jmp5)) {
        FormatErrWithBytesSEH(site, "cas-patch-failed", outErrBuf, errBufCap);
        _InterlockedExchangePointer(reinterpret_cast<void* volatile*>(outOrigTrampoline), prevPublished);
        if (prevPublished == nullptr) {
            ReleasePage(page, fromPool);
        }
        return false;
    }

    entry.active   = true;
    entry.fromPool = fromPool;
    g_detours[g_detourCount++] = entry;

    if (outWasChained)    *outWasChained    = chained;
    if (outChainedTarget) *outChainedTarget = prevTarget;
    if (outRelay)         *outRelay         = entry.relay;
    return true;
}

void RemoveAllHooks() noexcept {
    std::lock_guard<std::mutex> lk(g_mx);
    for (std::size_t i = g_detourCount; i > 0U; --i) {
        DetourEntry& d = g_detours[i - 1U];
        if (!d.valid || !d.active || !d.site) continue;
        if (!CompareAndPatch5BytesAtomic(d.site, d.jmp5, d.orig5)) {
            d.externallyChained = true;
        }
        d.active = false;
    }
}

} // namespace hook
} // namespace mhw_overlay
