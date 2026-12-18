#include "overlay_hook.h"

#include "mhw_hook/detour.h"
#include "mhw_hook/memory.h"

#include <cstdio>

namespace mhw_overlay {
namespace hook {
namespace {

constexpr std::size_t kPoolPageCount = 4U; // 16 KB reservation (we only hook 2 sites, + headroom)
mhw_hook::DetourEngine g_engine;

} // namespace

bool InitPool(std::uintptr_t moduleLo, std::uintptr_t moduleHi) noexcept {
    return g_engine.InitPoolOnly(moduleLo, moduleHi, kPoolPageCount);
}

bool CheckUnpackedTailSEH(std::uintptr_t site,
                          std::size_t tailOff,
                          const std::uint8_t* expectedTail,
                          std::size_t tailLen) noexcept {
    if (!site || !expectedTail || tailLen == 0U) return false;
    return mhw_hook::CheckBytesSEH(site + tailOff, expectedTail, tailLen);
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
    mhw_hook::DetourInfo info{};
    const bool ok = g_engine.InstallStandalone5(
        site, detourFn, outOrigTrampoline, expected5, &info);
    if (!ok) {
        if (outErrBuf && errBufCap > 0U) {
            std::snprintf(outErrBuf, errBufCap, "%s", info.error);
        }
        return false;
    }
    if (outWasChained)    *outWasChained    = info.wasChained;
    if (outChainedTarget) *outChainedTarget = info.chainedTarget;
    if (outRelay)         *outRelay         = info.relay;
    return true;
}

void RemoveAllHooks() noexcept {
    g_engine.RemoveAll();
}

} // namespace hook
} // namespace mhw_overlay
