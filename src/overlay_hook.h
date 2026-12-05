#pragma once
// ============================================================================
//  Chained 5B E9 -> +-2GB W^X relay + 14B FF 25 trampoline engine for
//  mhw_overlay.dll. Layout matches mhw_rng.dll & mhw_tas so detours chain
//  cleanly in any load order with atomic 8B CAS patching.
// ============================================================================

#include <cstddef>
#include <cstdint>

namespace mhw_overlay {
namespace hook {

// Pre-reserves a small W^X trampoline page pool within +-2GB of [moduleLo, moduleHi).
bool InitPool(std::uintptr_t moduleLo, std::uintptr_t moduleHi) noexcept;

// Checks bytes at (site + tailOff) under SEH so SteamStub unpack is verified
// even when another plugin already chained a 5B E9 / 6B FF 25 at [site+0..4].
bool CheckUnpackedTailSEH(std::uintptr_t site,
                          std::size_t tailOff,
                          const std::uint8_t* expectedTail,
                          std::size_t tailLen) noexcept;

// Atomically installs a 5-byte E9 chained detour at `site` (must be 5B instruction
// boundary with 0 RIP-relative operands, or already patched with E9 / FF 25).
// Writes the callable original/chained trampoline into `*outOrigTrampoline`
// BEFORE patching `site`.
bool InstallDetour5(std::uintptr_t site,
                    void* detourFn,
                    void** outOrigTrampoline,
                    const std::uint8_t expected5[5],
                    bool* outWasChained = nullptr,
                    std::uintptr_t* outChainedTarget = nullptr,
                    std::uintptr_t* outRelay = nullptr,
                    char* outErrBuf = nullptr,
                    std::size_t errBufCap = 0U) noexcept;

// Restores any hook still at the head of its site (leaves externally chained sites intact).
void RemoveAllHooks() noexcept;

} // namespace hook
} // namespace mhw_overlay
