#pragma once
// ============================================================================
//  Bespoke Win32 Keyboard-Only WndProc Subclass, XInput Gamepad Poller,
//  Thread-Safe POD Input Queue, Game Input Suppression, and IME Bridge for
//  mhw_overlay.dll.
//
//  Design & Safety Invariants (#6, #12, #13):
//   - Keyboard + Gamepad navigation + safe panel-scoped mouse wheel / scrollbar / click
//     handling ONLY when interactive panel is open (ImGuiConfigFlags_NoMouseCursorChange).
//   - NEVER swallows WM_MOUSE* when closed or Pinned Read-Only; NEVER touches
//     sAppExt ForceShowCursor/CursorDirty or sMouse+0xE0.
//   - NEVER calls SetPropA(hwnd, "IMGUI_CONTEXT", ...) (SPL winmm.dll safe!).
//   - Subclasses GWLP_WNDPROC strictly once on the window thread at frame >= 2
//     (chain order: mhw_rng -> mhw_overlay -> SPL -> Global::WndProc).
//   - Cycle/reentrancy guard falling back to Global::WndProc @ RVA 0x0047FD50.
//   - Dynamically loads XInput (xinput1_4 / xinput1_3 / xinput9_1_0) for zero
//     extra static DLL imports.
//   - Respects IsGameTextInputActive() so MHW chat & ime_cand_wrap.dll run untouched.
// ============================================================================

#include <cstdint>

#include "overlay_backend.h"

namespace mhw_overlay {

// Optional UI-thread pre-filter callback for registered hotkeys.
// Called on the window thread for WM_KEYDOWN / WM_SYSKEYDOWN when !gameTextInputActive.
// Return true if the key should be consumed (not forwarded to the game).
using HotkeyPreFilterFn = bool (*)(uint32_t vkCode, uint32_t keyMods, bool isRepeat, bool wantTextInput);

// Initializes the WndProc + XInput input bridge with game exeBase and this DLL's HMODULE.
void InitWndProc(std::uintptr_t exeBase,
                 void* selfModule,
                 HotkeyPreFilterFn hotkeyFilter = nullptr) noexcept;

// Tears down the bridge: restores sAppExt+0x2CD9 if applied, detaches IME if we attached it,
// removes any pending bootstrap hook, unsubclasses GWLP_WNDPROC if still top, and frees XInput DLL.
void ShutdownWndProc() noexcept;

// Called once per Present frame on RenderingThread with cD3DRender's HWND.
// Bootstraps window-thread subclassing starting on Present frame >= 2.
void OnPresentWndProcTick(void* hwnd, uint64_t frameIndex) noexcept;

// Configures ImGuiIO for Keyboard + Gamepad navigation ONLY (ImGuiConfigFlags_NoMouse,
// NavEnableKeyboard | NavEnableGamepad, HasGamepad) and wires Platform_SetImeDataFn.
// Does NOT touch HWND window properties.
void InstallImGuiPlatformHooks(ImGuiIO& io) noexcept;

// Publishes the current interactive panel rectangle in backbuffer pixel space so
// WndProc safely scopes mouse click/scrollbar-drag capture to the visible drawer.
void UpdateInteractivePanelRect(bool active,
                                float minX,
                                float minY,
                                float maxX,
                                float maxY,
                                uint32_t bbW,
                                uint32_t bbH) noexcept;

// Drains queued UI-thread keyboard/IME/mouse POD events AND polls XInput gamepad state into
// ImGuiIO on RenderingThread strictly BEFORE ImGui::NewFrame().
// Also populates `outSnap` (including optional read-only mouse client pos & button mask).
void DrainInputEventsToImGui(ImGuiIO& io,
                             uint32_t backbufferWidth,
                             uint32_t backbufferHeight,
                             float deltaSec,
                             bool allowPanelMouse,
                             FrameInputSnapshot& outSnap) noexcept;

// Discards stale queued Win32 input events accumulated while the overlay was completely
// idle (hasWork == false), preventing old gameplay keypresses from bursting into Dear ImGui
// on the first frame the panel opens.
void DiscardQueuedInputEvents() noexcept;

// Synchronizes keyboard/gamepad capture flags, edge-triggered sAppExt+0x2CD9
// (OverlayActive pad mute — NEVER touches ForceShowCursor/sMouse!), and IME attach/detach.
void SyncCaptureState(bool wantCaptureKeyboard,
                      bool wantCaptureGamepad,
                      bool wantTextInput,
                      bool forceRelease = false) noexcept;

// Keeps sAppExt+0x2CD9 muted after panel close while gamepad buttons are still held,
// draining on the idle path as soon as buttons are released (or timeout expires).
bool HasPendingPadSwallow() noexcept;
void TickPendingPadSwallow() noexcept;

// Called from Hook_SKeyboardMove on main thread.
// Clears sKb+0x138 (0x8C0 B) when capturing keyboard and !IsGameTextInputActive(),
// and drains trailing release-swallow mask on close (VK_ESCAPE + hubToggleVk + cleanShotVk).
void ApplyKeyboardBlockOnMove(std::uintptr_t sKb,
                              uint32_t hubToggleVk,
                              uint32_t cleanShotVk) noexcept;

// Sets explicit IME caret position in client pixels (for MhwOverlayInputApi::SetImeCaretPos).
void SetCustomImeCaretPos(float clientX, float clientY, float lineHeightPx) noexcept;

// Returns true if MHW's native chat/text input editor is actively focused (SEH-guarded).
bool IsGameTextInputActive() noexcept;

// Returns a thread-safe snapshot of the WndProc/input bridge state.
WndProcState GetWndProcState() noexcept;

// Queries current client area dimensions of the tracked game HWND.
void GetTrackedClientSize(uint32_t& outW, uint32_t& outH) noexcept;

// Convenience helper: returns true on the rising edge of LB + Back (default gamepad panel toggle).
inline bool IsGamepadToggleComboPressed(const GamepadState& pad) noexcept {
    return pad.connected &&
           ((pad.buttons & kMhwOvlPadLB) != 0U) &&
           ((pad.buttonsPressed & kMhwOvlPadBack) != 0U);
}

} // namespace mhw_overlay
