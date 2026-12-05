#pragma once
// ============================================================================
//  Verified MHW:I 15.23 (Steam build 15539686, ImageBase 0x140000000) RVAs &
//  struct offsets for mhw_overlay.dll.
//
//  Hook surface (strictly 2 .text sites — 0 collisions with all 81 mhw_tas_boot
//  hooks and all 31 rng_tas hooks):
//    1. cD3DRender::present  @ RVA 0x023AA290 (16B-aligned, 0 RIP-rel bytes)
//    2. sKeyboard::move      @ RVA 0x022E74F0 (16B-aligned, 0 RIP-rel bytes)
// ============================================================================

#include <cstddef>
#include <cstdint>

namespace mhw_overlay {
namespace addr {

inline bool IsValidUserPtr(std::uintptr_t p) noexcept {
    return p >= 0x100000ULL && p <= 0x00007FFFFFFF0000ULL && (p & 0x7ULL) == 0ULL;
}

// ---- 1. Hooked .text Entry Points (15.23) ----

// cD3DRender::present(cD3DRender* this, UINT swapInterval, bool param_3) @ 0x1423AA290
//   [0..4]  48 89 5C 24 18        mov [rsp+18h], rbx
//   [5..11] 48 89 7C 24 20 41 56  mov [rsp+20h], rdi ; push r14
constexpr std::uintptr_t kRvaD3DPresent = 0x023AA290U;
constexpr std::uint8_t kPrologueD3DPresent[5] = {
    0x48, 0x89, 0x5C, 0x24, 0x18
};
constexpr std::size_t kTailOffD3DPresent = 5U;
constexpr std::uint8_t kTailD3DPresent[7] = {
    0x48, 0x89, 0x7C, 0x24, 0x20, 0x41, 0x56
};

// sKeyboard::move(sKeyboard* this) @ 0x1422E74F0
//   [0..4]  48 89 5C 24 08        mov [rsp+8], rbx
//   [5..9]  48 89 6C 24 10        mov [rsp+10h], rbp
constexpr std::uintptr_t kRvaSKeyboardMove = 0x022E74F0U;
constexpr std::uint8_t kPrologueSKeyboardMove[5] = {
    0x48, 0x89, 0x5C, 0x24, 0x08
};
constexpr std::size_t kTailOffSKeyboardMove = 5U;
constexpr std::uint8_t kTailSKeyboardMove[5] = {
    0x48, 0x89, 0x6C, 0x24, 0x10
};

// ---- 2. cD3DRender / sMhRender / DX11 & DX12 Offsets ----

constexpr std::uintptr_t kRvaSMhRenderInstance     = 0x051C4480U; // sMhRender*
constexpr std::uintptr_t kRvaIsD3D12Byte           = 0x051CC080U; // uint8_t: 0 = DX11, != 0 = DX12
constexpr std::size_t    kOffRenderHdrOutput       = 0x021AU;     // uint8_t
constexpr std::size_t    kOffRenderHdrWhiteNits    = 0x021CU;     // float [50..2000]

// cD3DRender shared offsets
constexpr std::size_t kOffD3DSwapHwnd              = 0x1460U;     // HWND
constexpr std::size_t kOffD3DOccludedByte          = 0x1482U;     // uint8_t
constexpr std::size_t kOffD3DSwapChainCount        = 0x14A0U;     // uint32_t
constexpr std::size_t kOffD3DPresentLock           = 0x1620U;     // CRITICAL_SECTION (outer lock)

// cD3DRender DX11 offsets
constexpr std::size_t kOffD3DDevice11              = 0x13F8U;     // ID3D11Device*
constexpr std::size_t kOffD3DContext11             = 0x1400U;     // ID3D11DeviceContext*
constexpr std::size_t kOffD3DSwapChain11           = 0x1488U;     // IDXGISwapChain*
constexpr std::size_t kOffD3DImmediateContextCs    = 0x15F8U;     // CRITICAL_SECTION (inner lock; matches rng_tas DrainDx11GpuSEH)

// cD3DRender DX12 offsets
constexpr std::size_t kOffD3DDevice12              = 0x0018U;     // ID3D12Device*
constexpr std::size_t kOffD3DCmdQueue12            = 0x0020U;     // ID3D12CommandQueue*
constexpr std::size_t kOffD3DRtvDescSize12         = 0x01D8U;     // uint32_t
constexpr std::size_t kOffD3DBackBuffers12         = 0x0240U;     // ID3D12Resource*[3]
constexpr std::size_t kOffD3DRtvHeap12             = 0x0258U;     // ID3D12DescriptorHeap*
constexpr std::size_t kOffD3DRtvStart12            = 0x0260U;     // SIZE_T (CPU descriptor handle ptr)
constexpr std::size_t kOffD3DFullscreenLatch       = 0x026CU;     // uint8_t
constexpr std::size_t kOffD3DSwapChain12           = 0x1470U;     // IDXGISwapChain3*

// ---- 3. WndProc, Input Arbitration, Cursor & IME Offsets ----

constexpr std::uintptr_t kRvaGlobalWndProc         = 0x0047FD50U; // Global::WndProc (cycle fallback)
constexpr std::uintptr_t kRvaSMhInputTextInstance  = 0x04CB8498U; // sMhInputText*
constexpr std::size_t    kOffInputTextEditor       = 0x1D9E8U;    // cInputTextEditor*
constexpr std::size_t    kOffMhInputTextUnfocused  = 0x1DA00U;    // uint8_t (0 == focused)
constexpr std::size_t    kOffInputEditorState      = 0x00188U;    // int32_t (2 == active editing)

constexpr std::uintptr_t kRvaSAppExtInstance       = 0x051C5320U; // sAppExt*
constexpr std::size_t    kOffAppExtCursorDirty     = 0x2C23U;     // uint8_t
constexpr std::size_t    kOffAppExtForceShowCursor = 0x2C26U;     // uint8_t
constexpr std::size_t    kOffAppExtOverlayActive   = 0x2CD9U;     // uint8_t

constexpr std::uintptr_t kRvaSMouseInstance        = 0x051C5370U; // sMouse*
constexpr std::size_t    kOffSMouseDiscardNextDelta= 0x00E0U;     // uint8_t

constexpr std::size_t    kOffSKeyboardStateBlock   = 0x0138U;     // mOn..holdTimers
constexpr std::size_t    kSizeSKeyboardStateBlock  = 0x08C0U;
constexpr std::size_t    kOffSKeyboardOn           = 0x0138U;
constexpr std::size_t    kOffSKeyboardTrg          = 0x0178U;
constexpr std::size_t    kOffSKeyboardRel          = 0x0198U;
constexpr std::size_t    kOffSKeyboardChg          = 0x01B8U;
constexpr std::size_t    kOffSKeyboardRep          = 0x01D8U;

} // namespace addr
} // namespace mhw_overlay
