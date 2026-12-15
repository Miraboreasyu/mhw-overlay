#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#include "overlay_wndproc.h"
#include "overlay_addresses.h"

#include <windows.h>
#include <imm.h>

#include <algorithm>
#include <atomic>
#include <cfloat>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <vector>

#include "imgui.h"

namespace mhw_overlay {
namespace {

constexpr UINT kMsgBootstrapSubclass = WM_APP + 0x4F56U; // 'OV'
constexpr UINT kMsgImeSync           = WM_APP + 0x4F57U;

// ---- Minimal XInput ABI structs (loaded dynamically; zero static xinput*.lib import) ----
struct XInputGamepadPod {
    WORD  wButtons;
    BYTE  bLeftTrigger;
    BYTE  bRightTrigger;
    SHORT sThumbLX;
    SHORT sThumbLY;
    SHORT sThumbRX;
    SHORT sThumbRY;
};

struct XInputStatePod {
    DWORD            dwPacketNumber;
    XInputGamepadPod Gamepad;
};

constexpr WORD kXiDpadUp        = 0x0001;
constexpr WORD kXiDpadDown      = 0x0002;
constexpr WORD kXiDpadLeft      = 0x0004;
constexpr WORD kXiDpadRight     = 0x0008;
constexpr WORD kXiStart         = 0x0010;
constexpr WORD kXiBack          = 0x0020;
constexpr WORD kXiLeftThumb     = 0x0040;
constexpr WORD kXiRightThumb    = 0x0080;
constexpr WORD kXiLeftShoulder  = 0x0100;
constexpr WORD kXiRightShoulder = 0x0200;
constexpr WORD kXiA             = 0x1000;
constexpr WORD kXiB             = 0x2000;
constexpr WORD kXiX             = 0x4000;
constexpr WORD kXiY             = 0x8000;

constexpr float kLeftThumbDeadzone  = 7849.0f;
constexpr float kRightThumbDeadzone = 8689.0f;
constexpr float kTriggerThreshold   = 30.0f;

struct XInputDispatch {
    using FnGetState = DWORD(WINAPI*)(DWORD dwUserIndex, XInputStatePod* pState);

    HMODULE    dll        = nullptr;
    FnGetState getState   = nullptr;
    bool       triedLoad  = false;

    void ensureLoaded() noexcept {
        if (triedLoad) return;
        triedLoad = true;
        static constexpr const wchar_t* kDlls[] = {
            L"xinput1_4.dll",
            L"xinput1_3.dll",
            L"xinput9_1_0.dll",
        };
        for (const wchar_t* name : kDlls) {
            HMODULE h = ::LoadLibraryW(name);
            if (h) {
                auto fn = reinterpret_cast<FnGetState>(::GetProcAddress(h, "XInputGetState"));
                if (fn) {
                    dll      = h;
                    getState = fn;
                    return;
                }
                ::FreeLibrary(h);
            }
        }
    }

    void unload() noexcept {
        if (dll) {
            ::FreeLibrary(dll);
            dll = nullptr;
        }
        getState  = nullptr;
        triedLoad = false;
    }
} g_xinput;

// ---- Dynamic IMM32 resolution ----
struct ImmDispatch {
    using FnGetContext           = HIMC(WINAPI*)(HWND);
    using FnReleaseContext       = BOOL(WINAPI*)(HWND, HIMC);
    using FnAssociateContextEx   = BOOL(WINAPI*)(HWND, HIMC, DWORD);
    using FnNotifyIME            = BOOL(WINAPI*)(HIMC, DWORD, DWORD, DWORD);
    using FnSetCompositionWindow = BOOL(WINAPI*)(HIMC, LPCOMPOSITIONFORM);
    using FnSetCandidateWindow   = BOOL(WINAPI*)(HIMC, LPCANDIDATEFORM);

    FnGetContext           getContext           = nullptr;
    FnReleaseContext       releaseContext       = nullptr;
    FnAssociateContextEx   associateContextEx   = nullptr;
    FnNotifyIME            notifyIME            = nullptr;
    FnSetCompositionWindow setCompositionWindow = nullptr;
    FnSetCandidateWindow   setCandidateWindow   = nullptr;
    std::once_flag         once{};
    bool                   ready                = false;

    bool ensure() noexcept {
        std::call_once(once, [this]() {
            HMODULE mod = ::GetModuleHandleW(L"imm32.dll");
            if (!mod) mod = ::LoadLibraryW(L"imm32.dll");
            if (!mod) return;
            getContext           = reinterpret_cast<FnGetContext>(::GetProcAddress(mod, "ImmGetContext"));
            releaseContext       = reinterpret_cast<FnReleaseContext>(::GetProcAddress(mod, "ImmReleaseContext"));
            associateContextEx   = reinterpret_cast<FnAssociateContextEx>(::GetProcAddress(mod, "ImmAssociateContextEx"));
            notifyIME            = reinterpret_cast<FnNotifyIME>(::GetProcAddress(mod, "ImmNotifyIME"));
            setCompositionWindow = reinterpret_cast<FnSetCompositionWindow>(::GetProcAddress(mod, "ImmSetCompositionWindow"));
            setCandidateWindow   = reinterpret_cast<FnSetCandidateWindow>(::GetProcAddress(mod, "ImmSetCandidateWindow"));
            ready = (getContext && releaseContext && associateContextEx);
        });
        return ready;
    }
} g_imm;

// ---- Core WndProc & Bootstrap Globals ----
std::uintptr_t               g_exeBase          = 0U;
HMODULE                      g_selfModule       = nullptr;
HotkeyPreFilterFn            g_hotkeyFilter     = nullptr;

std::atomic<HWND>            g_gameHwnd{nullptr};
std::atomic<HWND>            g_subclassedHwnd{nullptr};
std::atomic<WNDPROC>         g_origWndProc{nullptr};
std::atomic<bool>            g_subclassed{false};
std::atomic<bool>            g_bootstrapArmed{false};
std::atomic<bool>            g_detaching{false};
HHOOK                        g_getMsgHook       = nullptr;
std::mutex                   g_hookMx;

// ---- Capture & State Atomics ----
std::atomic<bool>            g_wantCaptureKeyboard{false};
std::atomic<bool>            g_wantCaptureGamepad{false};
std::atomic<bool>            g_wantTextInput{false};
std::atomic<bool>            g_focused{true};
std::atomic<uint8_t>         g_swallowVkMask{0U};
std::atomic<uint32_t>        g_swallowPadMask{0U};
std::atomic<uint64_t>        g_swallowPadArmedMs{0ULL};
constexpr uint64_t           kPadSwallowTimeoutMs = 2000ULL;
std::atomic<uint32_t>        g_hotkeyConsumedDownMask[8]{};
std::atomic<uint32_t>        g_hotkeySwallowKbMask[8]{};
bool                         g_swallowNextSysChar = false; // UI-thread only
std::atomic<uint32_t>        g_lastBbW{1920U};
std::atomic<uint32_t>        g_lastBbH{1080U};

// ---- Gamepad Overlay-Mute Save/Restore State (ONLY sAppExt+0x2CD9, NEVER ForceShowCursor!) ----
std::mutex                   g_overlayMuteMx;
bool                         g_overlayMuteApplied = false;
uint8_t                      g_savedOverlayActive = 0U;

// ---- IME State ----
std::mutex                   g_imeMx;
ImeCaretState                g_imeCaret{};
std::atomic<bool>            g_imeSyncPending{false};
std::atomic<bool>            g_imeSyncPosted{false};
bool                         g_weAttachedIme    = false;
bool                         g_inImeSync        = false;

// ---- UI Thread -> RenderingThread POD Event Queue ----
std::mutex                   g_queueMx;
std::vector<InputEvent>      g_eventQueue;
uint8_t                      g_prevKeyDown[256]{};
uint32_t                     g_prevPadButtons   = 0U;

// ---- Panel-Scoped Mouse Rect & Capture Guards ----
std::mutex                   g_panelRectMx;
bool                         g_panelRectActive    = false;
float                        g_panelMinX          = 0.0f;
float                        g_panelMinY          = 0.0f;
float                        g_panelMaxX          = 0.0f;
float                        g_panelMaxY          = 0.0f;
uint32_t                     g_panelBbW           = 0U;
uint32_t                     g_panelBbH           = 0U;
bool                         g_lmbCapturedInPanel = false; // UI-thread only
bool                         g_imguiLmbDown       = false; // RenderingThread only

// ---- Cycle/Reentrancy Guard (matches mhw_rng pattern) ----
struct WndProcNest {
    HWND         hwnd;
    UINT         msg;
    WPARAM       wParam;
    LPARAM       lParam;
    WndProcNest* prev;

    WndProcNest(HWND h, UINT m, WPARAM w, LPARAM l) noexcept;
    ~WndProcNest() noexcept;
    WndProcNest(const WndProcNest&) = delete;
    WndProcNest& operator=(const WndProcNest&) = delete;
};

thread_local WndProcNest* tls_nestHead  = nullptr;
thread_local int          tls_nestDepth = 0;

WndProcNest::WndProcNest(HWND h, UINT m, WPARAM w, LPARAM l) noexcept
    : hwnd(h), msg(m), wParam(w), lParam(l), prev(tls_nestHead) {
    tls_nestHead = this;
    ++tls_nestDepth;
}

WndProcNest::~WndProcNest() noexcept {
    tls_nestHead = prev;
    --tls_nestDepth;
}

int CountMsgNest(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) noexcept {
    int count = 0;
    for (const WndProcNest* cur = tls_nestHead; cur != nullptr; cur = cur->prev) {
        if (cur->hwnd == hwnd && cur->msg == msg && cur->wParam == wParam && cur->lParam == lParam) {
            ++count;
        }
    }
    return count;
}

// ---- SEH Helpers (zero C++ destructors inside __try) ----

bool IsGameTextInputActiveSEH(std::uintptr_t exeBase) noexcept {
    if (!exeBase) return false;
    __try {
        const std::uintptr_t mhInputText = *reinterpret_cast<const std::uintptr_t*>(
            exeBase + addr::kRvaSMhInputTextInstance);
        if (!addr::IsValidUserPtr(mhInputText)) return false;

        const uint8_t unfocused = *reinterpret_cast<const uint8_t*>(
            mhInputText + addr::kOffMhInputTextUnfocused);
        if (unfocused != 0U) return false;

        const std::uintptr_t editor = *reinterpret_cast<const std::uintptr_t*>(
            mhInputText + addr::kOffInputTextEditor);
        if (!addr::IsValidUserPtr(editor)) return false;

        const int32_t state = *reinterpret_cast<const int32_t*>(
            editor + addr::kOffInputEditorState);
        return (state == 2);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

// Edge-triggered sAppExt+0x2CD9 (OverlayActive) ONLY — mutes game gamepad/menu input
// while panel is open WITHOUT touching sAppExt+0x2C26 (ForceShowCursor) or sMouse+0xE0!
void ApplyOverlayActiveMuteSEH(std::uintptr_t exeBase,
                               bool wantMute,
                               bool& ioApplied,
                               uint8_t& ioSavedOverlay) noexcept {
    if (!exeBase) return;
    __try {
        const std::uintptr_t sAppExt = *reinterpret_cast<const std::uintptr_t*>(
            exeBase + addr::kRvaSAppExtInstance);
        if (!addr::IsValidUserPtr(sAppExt)) return;

        auto* pOverlay = reinterpret_cast<uint8_t*>(sAppExt + addr::kOffAppExtOverlayActive);
        if (wantMute) {
            if (!ioApplied) {
                ioSavedOverlay = *pOverlay;
                ioApplied      = true;
            }
            *pOverlay = 1U;
        } else if (ioApplied) {
            *pOverlay = ioSavedOverlay;
            ioApplied = false;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

void ApplyKeyboardBlockSEH(std::uintptr_t sKb,
                           bool wantBlock,
                           uint8_t swallowMask,
                           uint32_t hubToggleVk,
                           uint32_t cleanShotVk,
                           const uint32_t hotkeySwallowBits[8],
                           const uint32_t hotkeyHeldBits[8],
                           uint8_t& outNewMask,
                           uint32_t outClearHotkeyBits[8]) noexcept {
    outNewMask = swallowMask;
    for (int i = 0; i < 8; ++i) {
        outClearHotkeyBits[i] = 0U;
    }
    __try {
        if (wantBlock) {
            std::memset(reinterpret_cast<void*>(sKb + addr::kOffSKeyboardStateBlock),
                        0,
                        addr::kSizeSKeyboardStateBlock);
            outNewMask = 0x07U;
            return;
        }
        auto* mOn  = reinterpret_cast<uint32_t*>(sKb + addr::kOffSKeyboardOn);
        auto* mTrg = reinterpret_cast<uint32_t*>(sKb + addr::kOffSKeyboardTrg);
        auto* mRel = reinterpret_cast<uint32_t*>(sKb + addr::kOffSKeyboardRel);
        auto* mChg = reinterpret_cast<uint32_t*>(sKb + addr::kOffSKeyboardChg);
        auto* mRep = reinterpret_cast<uint32_t*>(sKb + addr::kOffSKeyboardRep);

        if (swallowMask != 0U) {
            const uint32_t vks[3] = { VK_ESCAPE, hubToggleVk, cleanShotVk };
            uint8_t nextMask = swallowMask;
            for (int i = 0; i < 3; ++i) {
                const uint8_t bit = static_cast<uint8_t>(1U << i);
                if ((swallowMask & bit) == 0U) continue;
                const uint32_t vk = vks[i];
                if (vk > 0U && vk < 256U) {
                    const uint32_t wIdx = vk >> 5U;
                    const uint32_t wBit = 1U << (vk & 31U);
                    if ((mOn[wIdx] & wBit) != 0U || (mRel[wIdx] & wBit) != 0U) {
                        mOn[wIdx]  &= ~wBit;
                        mTrg[wIdx] &= ~wBit;
                        mRel[wIdx] &= ~wBit;
                        mChg[wIdx] &= ~wBit;
                        mRep[wIdx] &= ~wBit;
                    } else {
                        nextMask &= static_cast<uint8_t>(~bit);
                    }
                } else {
                    nextMask &= static_cast<uint8_t>(~bit);
                }
            }
            outNewMask = nextMask;
        }

        // Suppress any VK consumed by a registered/built-in hotkey (ConsumeKey) while panel
        // is closed so the key never leaks into MHW's sKeyboard polling on the main thread.
        for (int w = 0; w < 8; ++w) {
            const uint32_t hkMask = hotkeySwallowBits[w];
            if (hkMask == 0U) continue;
            const uint32_t activeInKb = (mOn[w] | mRel[w]) & hkMask;
            const uint32_t clearBits  = hkMask & ~(activeInKb | hotkeyHeldBits[w]);
            mOn[w]  &= ~hkMask;
            mTrg[w] &= ~hkMask;
            mRel[w] &= ~hkMask;
            mChg[w] &= ~hkMask;
            mRep[w] &= ~hkMask;
            outClearHotkeyBits[w] = clearBits;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

// ---- Key, Modifier & Gamepad Helpers ----

uint32_t QueryCurrentKeyMods() noexcept {
    uint32_t mods = kMhwOverlayModNone;
    if ((::GetKeyState(VK_CONTROL) & 0x8000) != 0) mods |= kMhwOverlayModCtrl;
    if ((::GetKeyState(VK_SHIFT)   & 0x8000) != 0) mods |= kMhwOverlayModShift;
    if ((::GetKeyState(VK_MENU)    & 0x8000) != 0) mods |= kMhwOverlayModAlt;
    return mods;
}

uint32_t ResolveExtendedVk(WPARAM wParam, LPARAM lParam) noexcept {
    const uint32_t vk = static_cast<uint32_t>(wParam);
    const uint32_t scancode = static_cast<uint32_t>((lParam >> 16) & 0xFF);
    const bool isExtended = ((lParam & (1LL << 24)) != 0);
    if (vk == VK_SHIFT) {
        const UINT mapped = ::MapVirtualKeyW(scancode, MAPVK_VSC_TO_VK_EX);
        return (mapped != 0U) ? mapped : VK_LSHIFT;
    }
    if (vk == VK_CONTROL) return isExtended ? VK_RCONTROL : VK_LCONTROL;
    if (vk == VK_MENU)    return isExtended ? VK_RMENU    : VK_LMENU;
    return vk;
}

ImGuiKey VirtualKeyToImGuiKey(uint32_t vk) noexcept {
    switch (vk) {
        case VK_TAB:         return ImGuiKey_Tab;
        case VK_LEFT:        return ImGuiKey_LeftArrow;
        case VK_RIGHT:       return ImGuiKey_RightArrow;
        case VK_UP:          return ImGuiKey_UpArrow;
        case VK_DOWN:        return ImGuiKey_DownArrow;
        case VK_PRIOR:       return ImGuiKey_PageUp;
        case VK_NEXT:        return ImGuiKey_PageDown;
        case VK_HOME:        return ImGuiKey_Home;
        case VK_END:         return ImGuiKey_End;
        case VK_INSERT:      return ImGuiKey_Insert;
        case VK_DELETE:      return ImGuiKey_Delete;
        case VK_BACK:        return ImGuiKey_Backspace;
        case VK_SPACE:       return ImGuiKey_Space;
        case VK_RETURN:      return ImGuiKey_Enter;
        case VK_ESCAPE:      return ImGuiKey_Escape;
        case VK_OEM_7:       return ImGuiKey_Apostrophe;
        case VK_OEM_COMMA:   return ImGuiKey_Comma;
        case VK_OEM_MINUS:   return ImGuiKey_Minus;
        case VK_OEM_PERIOD:  return ImGuiKey_Period;
        case VK_OEM_2:       return ImGuiKey_Slash;
        case VK_OEM_1:       return ImGuiKey_Semicolon;
        case VK_OEM_PLUS:    return ImGuiKey_Equal;
        case VK_OEM_4:       return ImGuiKey_LeftBracket;
        case VK_OEM_5:       return ImGuiKey_Backslash;
        case VK_OEM_6:       return ImGuiKey_RightBracket;
        case VK_OEM_3:       return ImGuiKey_GraveAccent;
        case VK_CAPITAL:     return ImGuiKey_CapsLock;
        case VK_SCROLL:      return ImGuiKey_ScrollLock;
        case VK_NUMLOCK:     return ImGuiKey_NumLock;
        case VK_SNAPSHOT:    return ImGuiKey_PrintScreen;
        case VK_PAUSE:       return ImGuiKey_Pause;
        case VK_NUMPAD0:     return ImGuiKey_Keypad0;
        case VK_NUMPAD1:     return ImGuiKey_Keypad1;
        case VK_NUMPAD2:     return ImGuiKey_Keypad2;
        case VK_NUMPAD3:     return ImGuiKey_Keypad3;
        case VK_NUMPAD4:     return ImGuiKey_Keypad4;
        case VK_NUMPAD5:     return ImGuiKey_Keypad5;
        case VK_NUMPAD6:     return ImGuiKey_Keypad6;
        case VK_NUMPAD7:     return ImGuiKey_Keypad7;
        case VK_NUMPAD8:     return ImGuiKey_Keypad8;
        case VK_NUMPAD9:     return ImGuiKey_Keypad9;
        case VK_DECIMAL:     return ImGuiKey_KeypadDecimal;
        case VK_DIVIDE:      return ImGuiKey_KeypadDivide;
        case VK_MULTIPLY:    return ImGuiKey_KeypadMultiply;
        case VK_SUBTRACT:    return ImGuiKey_KeypadSubtract;
        case VK_ADD:         return ImGuiKey_KeypadAdd;
        case VK_LSHIFT:      return ImGuiKey_LeftShift;
        case VK_LCONTROL:    return ImGuiKey_LeftCtrl;
        case VK_LMENU:       return ImGuiKey_LeftAlt;
        case VK_LWIN:        return ImGuiKey_LeftSuper;
        case VK_RSHIFT:      return ImGuiKey_RightShift;
        case VK_RCONTROL:    return ImGuiKey_RightCtrl;
        case VK_RMENU:       return ImGuiKey_RightAlt;
        case VK_RWIN:        return ImGuiKey_RightSuper;
        case VK_APPS:        return ImGuiKey_Menu;
        case '0':            return ImGuiKey_0;
        case '1':            return ImGuiKey_1;
        case '2':            return ImGuiKey_2;
        case '3':            return ImGuiKey_3;
        case '4':            return ImGuiKey_4;
        case '5':            return ImGuiKey_5;
        case '6':            return ImGuiKey_6;
        case '7':            return ImGuiKey_7;
        case '8':            return ImGuiKey_8;
        case '9':            return ImGuiKey_9;
        case 'A':            return ImGuiKey_A;
        case 'B':            return ImGuiKey_B;
        case 'C':            return ImGuiKey_C;
        case 'D':            return ImGuiKey_D;
        case 'E':            return ImGuiKey_E;
        case 'F':            return ImGuiKey_F;
        case 'G':            return ImGuiKey_G;
        case 'H':            return ImGuiKey_H;
        case 'I':            return ImGuiKey_I;
        case 'J':            return ImGuiKey_J;
        case 'K':            return ImGuiKey_K;
        case 'L':            return ImGuiKey_L;
        case 'M':            return ImGuiKey_M;
        case 'N':            return ImGuiKey_N;
        case 'O':            return ImGuiKey_O;
        case 'P':            return ImGuiKey_P;
        case 'Q':            return ImGuiKey_Q;
        case 'R':            return ImGuiKey_R;
        case 'S':            return ImGuiKey_S;
        case 'T':            return ImGuiKey_T;
        case 'U':            return ImGuiKey_U;
        case 'V':            return ImGuiKey_V;
        case 'W':            return ImGuiKey_W;
        case 'X':            return ImGuiKey_X;
        case 'Y':            return ImGuiKey_Y;
        case 'Z':            return ImGuiKey_Z;
        case VK_F1:          return ImGuiKey_F1;
        case VK_F2:          return ImGuiKey_F2;
        case VK_F3:          return ImGuiKey_F3;
        case VK_F4:          return ImGuiKey_F4;
        case VK_F5:          return ImGuiKey_F5;
        case VK_F6:          return ImGuiKey_F6;
        case VK_F7:          return ImGuiKey_F7;
        case VK_F8:          return ImGuiKey_F8;
        case VK_F9:          return ImGuiKey_F9;
        case VK_F10:         return ImGuiKey_F10;
        case VK_F11:         return ImGuiKey_F11;
        case VK_F12:         return ImGuiKey_F12;
        default:             return ImGuiKey_None;
    }
}

float NormalizeStickAxis(SHORT raw, float deadzone) noexcept {
    const float v = static_cast<float>(raw);
    if (v > deadzone) {
        return std::clamp((v - deadzone) / (32767.0f - deadzone), 0.0f, 1.0f);
    }
    if (v < -deadzone) {
        return -std::clamp((-v - deadzone) / (32768.0f - deadzone), 0.0f, 1.0f);
    }
    return 0.0f;
}

float NormalizeTrigger(BYTE raw) noexcept {
    const float v = static_cast<float>(raw);
    if (v <= kTriggerThreshold) return 0.0f;
    return std::clamp((v - kTriggerThreshold) / (255.0f - kTriggerThreshold), 0.0f, 1.0f);
}

uint32_t MapXInputButtons(WORD w) noexcept {
    uint32_t mask = kMhwOvlPadNone;
    if (w & kXiDpadUp)        mask |= kMhwOvlPadDpadUp;
    if (w & kXiDpadDown)      mask |= kMhwOvlPadDpadDown;
    if (w & kXiDpadLeft)      mask |= kMhwOvlPadDpadLeft;
    if (w & kXiDpadRight)     mask |= kMhwOvlPadDpadRight;
    if (w & kXiStart)         mask |= kMhwOvlPadStart;
    if (w & kXiBack)          mask |= kMhwOvlPadBack;
    if (w & kXiLeftThumb)     mask |= kMhwOvlPadL3;
    if (w & kXiRightThumb)    mask |= kMhwOvlPadR3;
    if (w & kXiLeftShoulder)  mask |= kMhwOvlPadLB;
    if (w & kXiRightShoulder) mask |= kMhwOvlPadRB;
    if (w & kXiA)             mask |= kMhwOvlPadA;
    if (w & kXiB)             mask |= kMhwOvlPadB;
    if (w & kXiX)             mask |= kMhwOvlPadX;
    if (w & kXiY)             mask |= kMhwOvlPadY;
    return mask;
}

uint32_t QueryLiveXInputButtonsMask() noexcept {
    g_xinput.ensureLoaded();
    if (!g_xinput.getState) return 0U;
    XInputStatePod xs{};
    if (g_xinput.getState(0U, &xs) != ERROR_SUCCESS) return 0U;
    return MapXInputButtons(xs.Gamepad.wButtons);
}

// Keeps sAppExt+0x2CD9 muted until every gamepad button that was still physically held
// when gamepad capture ended is released, preventing B/LB+Back release leaks into MHW.
bool UpdatePadSwallow(bool forceClear) noexcept {
    if (forceClear) {
        g_swallowPadMask.store(0U, std::memory_order_release);
        g_swallowPadArmedMs.store(0ULL, std::memory_order_release);
        return false;
    }
    uint32_t mask = g_swallowPadMask.load(std::memory_order_acquire);
    if (mask == 0U) return false;

    const uint64_t armedMs = g_swallowPadArmedMs.load(std::memory_order_relaxed);
    const uint64_t nowMs   = GetTickCount64();
    if (armedMs != 0ULL && (nowMs - armedMs) >= kPadSwallowTimeoutMs) {
        g_swallowPadMask.store(0U, std::memory_order_release);
        g_swallowPadArmedMs.store(0ULL, std::memory_order_release);
        return false;
    }

    mask &= QueryLiveXInputButtonsMask();
    g_swallowPadMask.store(mask, std::memory_order_release);
    if (mask == 0U) {
        g_swallowPadArmedMs.store(0ULL, std::memory_order_release);
        return false;
    }
    return true;
}

void PollXInputToImGui(ImGuiIO& io, GamepadState& outPad) noexcept {
    outPad = GamepadState{};
    g_xinput.ensureLoaded();
    if (!g_xinput.getState) {
        g_prevPadButtons = 0U;
        return;
    }

    XInputStatePod xs{};
    const DWORD res = g_xinput.getState(0U, &xs);
    if (res != ERROR_SUCCESS) {
        g_prevPadButtons = 0U;
        // Release all ImGui gamepad keys cleanly when disconnected
        io.AddKeyEvent(ImGuiKey_GamepadStart,       false);
        io.AddKeyEvent(ImGuiKey_GamepadBack,        false);
        io.AddKeyEvent(ImGuiKey_GamepadFaceLeft,    false);
        io.AddKeyEvent(ImGuiKey_GamepadFaceRight,   false);
        io.AddKeyEvent(ImGuiKey_GamepadFaceUp,      false);
        io.AddKeyEvent(ImGuiKey_GamepadFaceDown,    false);
        io.AddKeyEvent(ImGuiKey_GamepadDpadLeft,    false);
        io.AddKeyEvent(ImGuiKey_GamepadDpadRight,   false);
        io.AddKeyEvent(ImGuiKey_GamepadDpadUp,      false);
        io.AddKeyEvent(ImGuiKey_GamepadDpadDown,    false);
        io.AddKeyEvent(ImGuiKey_GamepadL1,          false);
        io.AddKeyEvent(ImGuiKey_GamepadR1,          false);
        io.AddKeyEvent(ImGuiKey_GamepadL3,          false);
        io.AddKeyEvent(ImGuiKey_GamepadR3,          false);
        io.AddKeyAnalogEvent(ImGuiKey_GamepadL2,           false, 0.0f);
        io.AddKeyAnalogEvent(ImGuiKey_GamepadR2,           false, 0.0f);
        io.AddKeyAnalogEvent(ImGuiKey_GamepadLStickLeft,   false, 0.0f);
        io.AddKeyAnalogEvent(ImGuiKey_GamepadLStickRight,  false, 0.0f);
        io.AddKeyAnalogEvent(ImGuiKey_GamepadLStickUp,     false, 0.0f);
        io.AddKeyAnalogEvent(ImGuiKey_GamepadLStickDown,   false, 0.0f);
        io.AddKeyAnalogEvent(ImGuiKey_GamepadRStickLeft,   false, 0.0f);
        io.AddKeyAnalogEvent(ImGuiKey_GamepadRStickRight,  false, 0.0f);
        io.AddKeyAnalogEvent(ImGuiKey_GamepadRStickUp,     false, 0.0f);
        io.AddKeyAnalogEvent(ImGuiKey_GamepadRStickDown,   false, 0.0f);
        return;
    }

    const XInputGamepadPod& gp = xs.Gamepad;
    const WORD w = gp.wButtons;

    const uint32_t mask = MapXInputButtons(w);

    outPad.connected      = true;
    outPad.buttons        = mask;
    outPad.buttonsPressed = mask & ~g_prevPadButtons;
    outPad.leftStickX     = NormalizeStickAxis(gp.sThumbLX, kLeftThumbDeadzone);
    outPad.leftStickY     = NormalizeStickAxis(gp.sThumbLY, kLeftThumbDeadzone);
    outPad.rightStickX    = NormalizeStickAxis(gp.sThumbRX, kRightThumbDeadzone);
    outPad.rightStickY    = NormalizeStickAxis(gp.sThumbRY, kRightThumbDeadzone);
    outPad.leftTrigger    = NormalizeTrigger(gp.bLeftTrigger);
    outPad.rightTrigger   = NormalizeTrigger(gp.bRightTrigger);
    g_prevPadButtons      = mask;

    // Feed ImGui Gamepad nav inputs (only when game window has focus)
    const bool focused = g_focused.load(std::memory_order_acquire);
    auto mapBtn = [&](ImGuiKey key, uint32_t bit) {
        io.AddKeyEvent(key, focused && ((mask & bit) != 0U));
    };
    auto mapAnalog = [&](ImGuiKey key, float v) {
        const float clamped = focused ? std::clamp(v, 0.0f, 1.0f) : 0.0f;
        io.AddKeyAnalogEvent(key, clamped > 0.10f, clamped);
    };

    mapBtn(ImGuiKey_GamepadStart,      kMhwOvlPadStart);
    mapBtn(ImGuiKey_GamepadBack,       kMhwOvlPadBack);
    mapBtn(ImGuiKey_GamepadFaceDown,   kMhwOvlPadA);
    mapBtn(ImGuiKey_GamepadFaceRight,  kMhwOvlPadB);
    mapBtn(ImGuiKey_GamepadFaceLeft,   kMhwOvlPadX);
    mapBtn(ImGuiKey_GamepadFaceUp,     kMhwOvlPadY);
    mapBtn(ImGuiKey_GamepadDpadUp,     kMhwOvlPadDpadUp);
    mapBtn(ImGuiKey_GamepadDpadDown,   kMhwOvlPadDpadDown);
    mapBtn(ImGuiKey_GamepadDpadLeft,   kMhwOvlPadDpadLeft);
    mapBtn(ImGuiKey_GamepadDpadRight,  kMhwOvlPadDpadRight);
    mapBtn(ImGuiKey_GamepadL1,         kMhwOvlPadLB);
    mapBtn(ImGuiKey_GamepadR1,         kMhwOvlPadRB);
    mapBtn(ImGuiKey_GamepadL3,         kMhwOvlPadL3);
    mapBtn(ImGuiKey_GamepadR3,         kMhwOvlPadR3);

    mapAnalog(ImGuiKey_GamepadL2,           outPad.leftTrigger);
    mapAnalog(ImGuiKey_GamepadR2,           outPad.rightTrigger);
    mapAnalog(ImGuiKey_GamepadLStickLeft,  -outPad.leftStickX);
    mapAnalog(ImGuiKey_GamepadLStickRight,  outPad.leftStickX);
    mapAnalog(ImGuiKey_GamepadLStickUp,     outPad.leftStickY);
    mapAnalog(ImGuiKey_GamepadLStickDown,  -outPad.leftStickY);
    mapAnalog(ImGuiKey_GamepadRStickLeft,  -outPad.rightStickX);
    mapAnalog(ImGuiKey_GamepadRStickRight,  outPad.rightStickX);
    mapAnalog(ImGuiKey_GamepadRStickUp,     outPad.rightStickY);
    mapAnalog(ImGuiKey_GamepadRStickDown,  -outPad.rightStickY);
}

void QueryReadOnlyMouseSnapshot(HWND hwnd,
                                float& outClientX,
                                float& outClientY,
                                uint32_t& outButtonsMask) noexcept {
    outClientX = 0.0f;
    outClientY = 0.0f;
    outButtonsMask = 0U;
    POINT pt{};
    if (::GetCursorPos(&pt)) {
        if (hwnd && ::ScreenToClient(hwnd, &pt)) {
            outClientX = static_cast<float>(pt.x);
            outClientY = static_cast<float>(pt.y);
        }
    }
    if ((::GetAsyncKeyState(VK_LBUTTON)  & 0x8000) != 0) outButtonsMask |= (1U << 0);
    if ((::GetAsyncKeyState(VK_RBUTTON)  & 0x8000) != 0) outButtonsMask |= (1U << 1);
    if ((::GetAsyncKeyState(VK_MBUTTON)  & 0x8000) != 0) outButtonsMask |= (1U << 2);
    if ((::GetAsyncKeyState(VK_XBUTTON1) & 0x8000) != 0) outButtonsMask |= (1U << 3);
    if ((::GetAsyncKeyState(VK_XBUTTON2) & 0x8000) != 0) outButtonsMask |= (1U << 4);
}

void PushEvent(const InputEvent& ev) noexcept {
    std::lock_guard<std::mutex> lk(g_queueMx);
    if (g_eventQueue.size() >= 1024U) return;
    g_eventQueue.push_back(ev);
}

inline int ExtractSignedLoword(LPARAM lParam) noexcept {
    return static_cast<int>(static_cast<short>(LOWORD(lParam)));
}

inline int ExtractSignedHiword(LPARAM lParam) noexcept {
    return static_cast<int>(static_cast<short>(HIWORD(lParam)));
}

bool IsCursorVisibleWin32() noexcept {
    CURSORINFO ci{};
    ci.cbSize = sizeof(ci);
    return ::GetCursorInfo(&ci) && ((ci.flags & CURSOR_SHOWING) != 0U);
}

bool IsMousePointerActiveForPanel(HWND hwnd, int cx, int cy, bool dragging) noexcept {
    if (dragging || IsCursorVisibleWin32()) {
        return true;
    }
    if (!hwnd) {
        return false;
    }
    RECT cr{};
    if (::GetClientRect(hwnd, &cr)) {
        const int cw = cr.right - cr.left;
        const int ch = cr.bottom - cr.top;
        if (cw > 0 && ch > 0 && std::abs(cx - (cw / 2)) <= 2 && std::abs(cy - (ch / 2)) <= 2) {
            return false;
        }
    }
    return true;
}

void ClientToBackbuffer(HWND hwnd,
                        float cx,
                        float cy,
                        uint32_t bbW,
                        uint32_t bbH,
                        float& outBx,
                        float& outBy) noexcept {
    outBx = cx;
    outBy = cy;
    if (!hwnd || bbW == 0U || bbH == 0U) {
        return;
    }
    RECT cr{};
    if (::GetClientRect(hwnd, &cr)) {
        const int cw = cr.right - cr.left;
        const int ch = cr.bottom - cr.top;
        if (cw > 0 && ch > 0) {
            outBx = cx * (static_cast<float>(bbW) / static_cast<float>(cw));
            outBy = cy * (static_cast<float>(bbH) / static_cast<float>(ch));
        }
    }
}

bool PointInPanelClient(HWND hwnd, int cx, int cy) noexcept {
    bool     active = false;
    float    minX   = 0.0f;
    float    minY   = 0.0f;
    float    maxX   = 0.0f;
    float    maxY   = 0.0f;
    uint32_t bbW    = 0U;
    uint32_t bbH    = 0U;
    {
        std::lock_guard<std::mutex> lk(g_panelRectMx);
        active = g_panelRectActive;
        minX   = g_panelMinX;
        minY   = g_panelMinY;
        maxX   = g_panelMaxX;
        maxY   = g_panelMaxY;
        bbW    = g_panelBbW;
        bbH    = g_panelBbH;
    }
    if (!active) {
        return false;
    }
    float bx = 0.0f;
    float by = 0.0f;
    ClientToBackbuffer(hwnd, static_cast<float>(cx), static_cast<float>(cy), bbW, bbH, bx, by);
    return bx >= minX && bx <= maxX && by >= minY && by <= maxY;
}

// ---- IME Synchronization (strictly on window thread) ----

void UpdateImeWindowPosition(HWND hwnd, HIMC himc) noexcept {
    if (!hwnd || !himc || !g_imm.ready) return;
    ImeCaretState caret{};
    {
        std::lock_guard<std::mutex> lk(g_imeMx);
        caret = g_imeCaret;
    }
    if (!caret.valid) return;

    const LONG cx = static_cast<LONG>(std::lround(caret.clientX));
    const LONG cy = static_cast<LONG>(std::lround(caret.clientY));
    const LONG lh = (std::max)(static_cast<LONG>(12), static_cast<LONG>(std::lround(caret.lineHeightPx)));

    if (g_imm.setCompositionWindow) {
        COMPOSITIONFORM cf{};
        cf.dwStyle        = CFS_FORCE_POSITION;
        cf.ptCurrentPos.x = cx;
        cf.ptCurrentPos.y = cy;
        g_imm.setCompositionWindow(himc, &cf);
    }
    if (g_imm.setCandidateWindow) {
        CANDIDATEFORM cand{};
        cand.dwIndex        = 0;
        cand.dwStyle        = CFS_EXCLUDE;
        cand.ptCurrentPos.x = cx;
        cand.ptCurrentPos.y = cy;
        cand.rcArea.left    = cx;
        cand.rcArea.top     = cy;
        cand.rcArea.right   = cx + 1;
        cand.rcArea.bottom  = cy + lh;
        g_imm.setCandidateWindow(himc, &cand);
    }
}

void SyncImeOnWindowThread(HWND hwnd, bool forceDetach) noexcept {
    if (!hwnd || g_inImeSync || !g_imm.ensure()) return;
    g_inImeSync = true;
    g_imeSyncPending.store(false, std::memory_order_release);
    g_imeSyncPosted.store(false, std::memory_order_release);

    const bool gameTyping = IsGameTextInputActiveSEH(g_exeBase);
    const bool wantIme = !forceDetach && !gameTyping &&
                         g_focused.load(std::memory_order_acquire) &&
                         g_wantTextInput.load(std::memory_order_acquire);

    if (wantIme) {
        HIMC himc = g_imm.getContext(hwnd);
        if (!himc) {
            if (g_imm.associateContextEx(hwnd, nullptr, IACE_DEFAULT)) {
                g_weAttachedIme = true;
            }
            himc = g_imm.getContext(hwnd);
        }
        if (himc) {
            UpdateImeWindowPosition(hwnd, himc);
            g_imm.releaseContext(hwnd, himc);
        }
    } else if (g_weAttachedIme) {
        if (HIMC himc = g_imm.getContext(hwnd)) {
            if (g_imm.notifyIME) {
                g_imm.notifyIME(himc, NI_COMPOSITIONSTR, CPS_CANCEL, 0U);
            }
            g_imm.releaseContext(hwnd, himc);
        }
        if (!gameTyping) {
            g_imm.associateContextEx(hwnd, nullptr, 0U);
        }
        g_weAttachedIme = false;
    }

    g_inImeSync = false;
}

void RequestImeSync() noexcept {
    g_imeSyncPending.store(true, std::memory_order_release);
    if (!g_imeSyncPosted.exchange(true, std::memory_order_acq_rel)) {
        HWND hwnd = g_subclassedHwnd.load(std::memory_order_acquire);
        if (hwnd && ::IsWindow(hwnd)) {
            ::PostMessageW(hwnd, kMsgImeSync, 0, 0);
        } else {
            g_imeSyncPosted.store(false, std::memory_order_release);
        }
    }
}

void OverlaySetImeDataFn(ImGuiContext* ctx, ImGuiViewport* viewport, ImGuiPlatformImeData* data) {
    (void)ctx;
    (void)viewport;
    if (!data) return;

    const bool wantVisible = (data->WantVisible != 0);
    if (wantVisible) {
        HWND hwnd = g_gameHwnd.load(std::memory_order_acquire);
        float cx = data->InputPos.x;
        float cy = data->InputPos.y;
        float lh = (data->InputLineHeight > 4.0f) ? data->InputLineHeight : 18.0f;

        if (hwnd) {
            RECT cr{};
            if (::GetClientRect(hwnd, &cr)) {
                const int cw = cr.right - cr.left;
                const int ch = cr.bottom - cr.top;
                const uint32_t bbW = g_lastBbW.load(std::memory_order_relaxed);
                const uint32_t bbH = g_lastBbH.load(std::memory_order_relaxed);
                if (cw > 0 && ch > 0 && bbW > 0U && bbH > 0U) {
                    const float sx = static_cast<float>(cw) / static_cast<float>(bbW);
                    const float sy = static_cast<float>(ch) / static_cast<float>(bbH);
                    cx *= sx;
                    cy *= sy;
                    lh *= sy;
                }
            }
        }
        {
            std::lock_guard<std::mutex> lk(g_imeMx);
            g_imeCaret.valid        = true;
            g_imeCaret.clientX      = cx;
            g_imeCaret.clientY      = cy;
            g_imeCaret.lineHeightPx = lh;
        }
        RequestImeSync();
    } else {
        bool hadCaret = false;
        {
            std::lock_guard<std::mutex> lk(g_imeMx);
            hadCaret = g_imeCaret.valid;
            g_imeCaret.valid = false;
        }
        if (hadCaret) {
            RequestImeSync();
        }
    }
}

// ---- Forward & Subclassed Window Procedure (Keyboard + IME ONLY; WM_MOUSE* untouched!) ----

LRESULT CALLBACK OverlayWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);

LRESULT ForwardToOrig(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam, WNDPROC orig, int nest) noexcept {
    if (nest > 3 || tls_nestDepth > 12) {
        return ::DefWindowProcW(hwnd, msg, wParam, lParam);
    }
    if (nest > 1 || tls_nestDepth > 10) {
        if (g_exeBase != 0U) {
            const auto globalWp = reinterpret_cast<WNDPROC>(g_exeBase + addr::kRvaGlobalWndProc);
            if (globalWp != &OverlayWndProc && globalWp != orig) {
                return ::CallWindowProcW(globalWp, hwnd, msg, wParam, lParam);
            }
        }
        return ::DefWindowProcW(hwnd, msg, wParam, lParam);
    }
    if (orig && orig != &OverlayWndProc) {
        return ::CallWindowProcW(orig, hwnd, msg, wParam, lParam);
    }
    return ::DefWindowProcW(hwnd, msg, wParam, lParam);
}

LRESULT CALLBACK OverlayWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    WNDPROC orig = g_origWndProc.load(std::memory_order_acquire);
    WndProcNest nestGuard(hwnd, msg, wParam, lParam);
    const int nest = CountMsgNest(hwnd, msg, wParam, lParam);

    if (msg == WM_NCDESTROY) {
        g_lmbCapturedInPanel = false;
        UpdateInteractivePanelRect(false, 0.0f, 0.0f, 0.0f, 0.0f, 0U, 0U);
        SyncImeOnWindowThread(hwnd, /*forceDetach=*/true);
        SyncCaptureState(false, false, false, /*forceRelease=*/true);
        if (g_subclassed.load(std::memory_order_acquire) && orig &&
            reinterpret_cast<WNDPROC>(::GetWindowLongPtrW(hwnd, GWLP_WNDPROC)) == &OverlayWndProc) {
            ::SetWindowLongPtrW(hwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(orig));
        }
        g_subclassed.store(false, std::memory_order_release);
        g_subclassedHwnd.store(nullptr, std::memory_order_release);
        return ForwardToOrig(hwnd, msg, wParam, lParam, orig, nest);
    }

    if (msg == kMsgImeSync) {
        SyncImeOnWindowThread(hwnd, /*forceDetach=*/false);
        return 0;
    }

    if (g_imeSyncPending.load(std::memory_order_acquire) && !g_inImeSync) {
        SyncImeOnWindowThread(hwnd, /*forceDetach=*/false);
    }

    if (g_detaching.load(std::memory_order_acquire)) {
        return ForwardToOrig(hwnd, msg, wParam, lParam, orig, nest);
    }

    if (msg == WM_KILLFOCUS) {
        g_focused.store(false, std::memory_order_release);
        for (int i = 0; i < 8; ++i) {
            g_hotkeyConsumedDownMask[i].store(0U, std::memory_order_release);
        }
        g_swallowNextSysChar = false;
        if (g_lmbCapturedInPanel) {
            g_lmbCapturedInPanel = false;
            InputEvent upEv{};
            upEv.type        = InputEventType::MouseButton;
            upEv.down        = 0U;
            upEv.mouseButton = 0U;
            upEv.mouseX      = -FLT_MAX;
            upEv.mouseY      = -FLT_MAX;
            PushEvent(upEv);
        }
        InputEvent ev{};
        ev.type = InputEventType::Focus;
        ev.down = 0U;
        PushEvent(ev);
        SyncImeOnWindowThread(hwnd, /*forceDetach=*/true);
        SyncCaptureState(false, false, false, /*forceRelease=*/true);
        return ForwardToOrig(hwnd, msg, wParam, lParam, orig, nest);
    }

    if (msg == WM_SETFOCUS || (msg == WM_ACTIVATEAPP && wParam != 0)) {
        g_focused.store(true, std::memory_order_release);
        InputEvent ev{};
        ev.type = InputEventType::Focus;
        ev.down = 1U;
        PushEvent(ev);
        const LRESULT res = ForwardToOrig(hwnd, msg, wParam, lParam, orig, nest);
        if (g_wantTextInput.load(std::memory_order_acquire)) {
            SyncImeOnWindowThread(hwnd, /*forceDetach=*/false);
        }
        return res;
    }

    const bool gameTyping = IsGameTextInputActiveSEH(g_exeBase);
    const bool capKb      = g_wantCaptureKeyboard.load(std::memory_order_acquire) && !gameTyping;
    const bool wantText   = g_wantTextInput.load(std::memory_order_acquire) && !gameTyping;

    if ((!capKb || gameTyping) && g_lmbCapturedInPanel) {
        g_lmbCapturedInPanel = false;
        InputEvent upEv{};
        upEv.type        = InputEventType::MouseButton;
        upEv.down        = 0U;
        upEv.mouseButton = 0U;
        upEv.mouseX      = -FLT_MAX;
        upEv.mouseY      = -FLT_MAX;
        PushEvent(upEv);
    }

    // Panel-scoped mouse wheel / click / scrollbar-drag handling (active ONLY when capKb && !gameTyping).
    switch (msg) {
        case WM_KEYDOWN:
        case WM_SYSKEYDOWN: {
            if (gameTyping) {
                break; // Never interfere with MHW chat or ime_cand_wrap.dll
            }
            const uint32_t vk       = ResolveExtendedVk(wParam, lParam);
            const uint32_t scanCode = static_cast<uint32_t>((lParam >> 16) & 0xFF);
            const bool     isRepeat = ((lParam & (1LL << 30)) != 0);

            bool consumedByHotkey = false;
            if (g_hotkeyFilter != nullptr) {
                uint32_t mods = QueryCurrentKeyMods();
                // For WM_SYSKEYDOWN, lParam bit 29 is the Win32 Alt context code (1 for Alt+key,
                // 0 for standalone F10). Reflect it into kMhwOverlayModAlt so Alt+F6/Alt+F8 match
                // reliably even if Alt was released right before message dispatch.
                if (msg == WM_SYSKEYDOWN && ((lParam & (1LL << 29)) != 0)) {
                    mods |= kMhwOverlayModAlt;
                }
                consumedByHotkey = g_hotkeyFilter(vk, mods, isRepeat, wantText);
            }

            bool alreadyConsumedHeld = false;
            if (vk < 256U) {
                const uint32_t wIdx = vk >> 5U;
                const uint32_t wBit = 1U << (vk & 31U);
                if (consumedByHotkey) {
                    g_hotkeyConsumedDownMask[wIdx].fetch_or(wBit, std::memory_order_acq_rel);
                    g_hotkeySwallowKbMask[wIdx].fetch_or(wBit, std::memory_order_acq_rel);
                } else if (isRepeat) {
                    alreadyConsumedHeld =
                        ((g_hotkeyConsumedDownMask[wIdx].load(std::memory_order_acquire) & wBit) != 0U);
                }
            }
            const bool swallowKey = consumedByHotkey || alreadyConsumedHeld;
            if (swallowKey && msg == WM_SYSKEYDOWN) {
                g_swallowNextSysChar = true;
            }

            if (!swallowKey) {
                InputEvent ev{};
                ev.type     = InputEventType::Key;
                ev.down     = 1U;
                ev.isRepeat = isRepeat ? 1U : 0U;
                ev.vkCode   = vk;
                ev.scanCode = scanCode;
                PushEvent(ev);
            }

            if (capKb || swallowKey) {
                return 0;
            }
            break;
        }
        case WM_KEYUP:
        case WM_SYSKEYUP: {
            if (gameTyping) {
                break;
            }
            const uint32_t vk       = ResolveExtendedVk(wParam, lParam);
            const uint32_t scanCode = static_cast<uint32_t>((lParam >> 16) & 0xFF);
            bool swallowedByHotkey = false;
            if (vk < 256U) {
                const uint32_t wIdx = vk >> 5U;
                const uint32_t wBit = 1U << (vk & 31U);
                const uint32_t prev = g_hotkeyConsumedDownMask[wIdx].fetch_and(~wBit, std::memory_order_acq_rel);
                swallowedByHotkey = ((prev & wBit) != 0U);
            }
            if (msg == WM_SYSKEYUP) {
                g_swallowNextSysChar = false;
            }
            if (!swallowedByHotkey) {
                InputEvent ev{};
                ev.type     = InputEventType::Key;
                ev.down     = 0U;
                ev.vkCode   = vk;
                ev.scanCode = scanCode;
                PushEvent(ev);
            }
            if (capKb || swallowedByHotkey) {
                return 0;
            }
            break;
        }
        case WM_SYSCHAR: {
            if (gameTyping) {
                break;
            }
            const bool swallowSysChar = g_swallowNextSysChar;
            g_swallowNextSysChar = false;
            if (capKb || swallowSysChar) {
                return 0;
            }
            break;
        }
        case WM_CHAR: {
            if (gameTyping) {
                break;
            }
            if (wParam > 0U && wParam < 0x10000U) {
                InputEvent ev{};
                ev.type     = InputEventType::CharUtf16;
                ev.charCode = static_cast<uint32_t>(wParam);
                PushEvent(ev);
            }
            if (capKb || wantText) {
                return 0;
            }
            break;
        }
        case WM_IME_STARTCOMPOSITION:
        case WM_IME_COMPOSITION:
        case WM_IME_ENDCOMPOSITION: {
            if (!gameTyping && wantText && g_imm.ensure()) {
                if (HIMC himc = g_imm.getContext(hwnd)) {
                    UpdateImeWindowPosition(hwnd, himc);
                    g_imm.releaseContext(hwnd, himc);
                }
            }
            break;
        }
        case WM_MOUSEWHEEL:
        case WM_MOUSEHWHEEL: {
            if (!capKb || gameTyping) {
                break;
            }
            const float delta = static_cast<float>(static_cast<short>(HIWORD(wParam))) / static_cast<float>(WHEEL_DELTA);
            POINT pt{ ExtractSignedLoword(lParam), ExtractSignedHiword(lParam) };
            ::ScreenToClient(hwnd, &pt);
            InputEvent ev{};
            ev.type   = InputEventType::MouseWheel;
            ev.mouseX = static_cast<float>(pt.x);
            ev.mouseY = static_cast<float>(pt.y);
            ev.wheelX = (msg == WM_MOUSEHWHEEL) ? -delta : 0.0f;
            ev.wheelY = (msg == WM_MOUSEWHEEL) ? delta : 0.0f;
            PushEvent(ev);
            return 0;
        }
        case WM_MOUSEMOVE: {
            const int cx = ExtractSignedLoword(lParam);
            const int cy = ExtractSignedHiword(lParam);
            if (capKb && !gameTyping && IsMousePointerActiveForPanel(hwnd, cx, cy, g_lmbCapturedInPanel)) {
                InputEvent ev{};
                ev.type   = InputEventType::MousePos;
                ev.mouseX = static_cast<float>(cx);
                ev.mouseY = static_cast<float>(cy);
                PushEvent(ev);
            }
            if (g_lmbCapturedInPanel) {
                return 0;
            }
            break;
        }
        case WM_LBUTTONDOWN:
        case WM_LBUTTONDBLCLK: {
            const int cx = ExtractSignedLoword(lParam);
            const int cy = ExtractSignedHiword(lParam);
            if (capKb && !gameTyping &&
                IsMousePointerActiveForPanel(hwnd, cx, cy, false) &&
                PointInPanelClient(hwnd, cx, cy)) {
                g_lmbCapturedInPanel = true;
                InputEvent posEv{};
                posEv.type   = InputEventType::MousePos;
                posEv.mouseX = static_cast<float>(cx);
                posEv.mouseY = static_cast<float>(cy);
                PushEvent(posEv);

                InputEvent btnEv{};
                btnEv.type        = InputEventType::MouseButton;
                btnEv.down        = 1U;
                btnEv.mouseButton = 0U;
                btnEv.mouseX      = static_cast<float>(cx);
                btnEv.mouseY      = static_cast<float>(cy);
                PushEvent(btnEv);
                return 0;
            }
            break;
        }
        case WM_LBUTTONUP: {
            if (g_lmbCapturedInPanel) {
                g_lmbCapturedInPanel = false;
                const int cx = ExtractSignedLoword(lParam);
                const int cy = ExtractSignedHiword(lParam);
                InputEvent posEv{};
                posEv.type   = InputEventType::MousePos;
                posEv.mouseX = static_cast<float>(cx);
                posEv.mouseY = static_cast<float>(cy);
                PushEvent(posEv);

                InputEvent btnEv{};
                btnEv.type        = InputEventType::MouseButton;
                btnEv.down        = 0U;
                btnEv.mouseButton = 0U;
                btnEv.mouseX      = static_cast<float>(cx);
                btnEv.mouseY      = static_cast<float>(cy);
                PushEvent(btnEv);
                return 0;
            }
            break;
        }
        case WM_CANCELMODE:
        case WM_CAPTURECHANGED: {
            if (g_lmbCapturedInPanel) {
                g_lmbCapturedInPanel = false;
                InputEvent btnEv{};
                btnEv.type        = InputEventType::MouseButton;
                btnEv.down        = 0U;
                btnEv.mouseButton = 0U;
                btnEv.mouseX      = -FLT_MAX;
                btnEv.mouseY      = -FLT_MAX;
                PushEvent(btnEv);
            }
            break;
        }
        default:
            break;
    }

    return ForwardToOrig(hwnd, msg, wParam, lParam, orig, nest);
}

// ---- Window-Thread Bootstrap via WH_GETMESSAGE ----

void TryInstallSubclassOnWindowThread(HWND hwnd) noexcept {
    if (!hwnd || !::IsWindow(hwnd)) return;
    if (g_subclassed.load(std::memory_order_acquire)) return;

    const auto curProc = reinterpret_cast<WNDPROC>(::GetWindowLongPtrW(hwnd, GWLP_WNDPROC));
    if (!curProc || curProc == &OverlayWndProc) {
        return;
    }

    g_origWndProc.store(curProc, std::memory_order_release);
    const LONG_PTR prev = ::SetWindowLongPtrW(hwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(&OverlayWndProc));
    if (prev != 0) {
        g_origWndProc.store(reinterpret_cast<WNDPROC>(prev), std::memory_order_release);
        g_subclassedHwnd.store(hwnd, std::memory_order_release);
        g_subclassed.store(true, std::memory_order_release);
    }
}

LRESULT CALLBACK BootstrapGetMsgProc(int code, WPARAM wParam, LPARAM lParam) {
    if (code >= 0 && lParam != 0) {
        auto* pMsg = reinterpret_cast<MSG*>(lParam);
        HWND target = g_gameHwnd.load(std::memory_order_acquire);
        if (target && !g_subclassed.load(std::memory_order_acquire)) {
            if (::GetWindowThreadProcessId(target, nullptr) == ::GetCurrentThreadId()) {
                TryInstallSubclassOnWindowThread(target);
                if (g_subclassed.load(std::memory_order_acquire)) {
                    HHOOK hookToRemove = nullptr;
                    {
                        std::lock_guard<std::mutex> lk(g_hookMx);
                        hookToRemove = g_getMsgHook;
                        g_getMsgHook = nullptr;
                    }
                    if (hookToRemove) {
                        ::UnhookWindowsHookEx(hookToRemove);
                    }
                }
            }
        }
        if (pMsg->message == kMsgBootstrapSubclass) {
            pMsg->message = WM_NULL;
        }
    }
    return ::CallNextHookEx(nullptr, code, wParam, lParam);
}

} // namespace

void InitWndProc(std::uintptr_t exeBase,
                 void* selfModule,
                 HotkeyPreFilterFn hotkeyFilter) noexcept {
    g_exeBase      = exeBase;
    g_selfModule   = static_cast<HMODULE>(selfModule);
    g_hotkeyFilter = hotkeyFilter;
    g_detaching.store(false, std::memory_order_release);
    g_focused.store(true, std::memory_order_release);
    g_subclassed.store(false, std::memory_order_release);
    g_bootstrapArmed.store(false, std::memory_order_release);
    g_swallowVkMask.store(0U, std::memory_order_release);
    for (int i = 0; i < 8; ++i) {
        g_hotkeyConsumedDownMask[i].store(0U, std::memory_order_release);
        g_hotkeySwallowKbMask[i].store(0U, std::memory_order_release);
    }
    g_swallowNextSysChar = false;
    g_lmbCapturedInPanel = false;
    g_imguiLmbDown       = false;
    g_prevPadButtons     = 0U;
    std::memset(g_prevKeyDown, 0, sizeof(g_prevKeyDown));
    UpdateInteractivePanelRect(false, 0.0f, 0.0f, 0.0f, 0.0f, 0U, 0U);
    {
        std::lock_guard<std::mutex> lk(g_queueMx);
        g_eventQueue.clear();
        g_eventQueue.reserve(64U);
    }
}

void ShutdownWndProc() noexcept {
    g_detaching.store(true, std::memory_order_release);
    SyncCaptureState(false, false, false, /*forceRelease=*/true);
    UpdateInteractivePanelRect(false, 0.0f, 0.0f, 0.0f, 0.0f, 0U, 0U);
    g_lmbCapturedInPanel = false;
    g_imguiLmbDown       = false;

    HHOOK hookToRemove = nullptr;
    {
        std::lock_guard<std::mutex> lk(g_hookMx);
        hookToRemove = g_getMsgHook;
        g_getMsgHook = nullptr;
    }
    if (hookToRemove) {
        ::UnhookWindowsHookEx(hookToRemove);
    }

    HWND hwnd = g_subclassedHwnd.load(std::memory_order_acquire);
    WNDPROC orig = g_origWndProc.load(std::memory_order_acquire);
    if (hwnd && ::IsWindow(hwnd) && g_subclassed.load(std::memory_order_acquire)) {
        if (orig && reinterpret_cast<WNDPROC>(::GetWindowLongPtrW(hwnd, GWLP_WNDPROC)) == &OverlayWndProc) {
            ::SetWindowLongPtrW(hwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(orig));
        }
    }
    g_subclassed.store(false, std::memory_order_release);
    g_subclassedHwnd.store(nullptr, std::memory_order_release);
    g_gameHwnd.store(nullptr, std::memory_order_release);
    g_bootstrapArmed.store(false, std::memory_order_release);
    for (int i = 0; i < 8; ++i) {
        g_hotkeyConsumedDownMask[i].store(0U, std::memory_order_release);
        g_hotkeySwallowKbMask[i].store(0U, std::memory_order_release);
    }
    g_swallowNextSysChar = false;
    g_xinput.unload();
}

void OnPresentWndProcTick(void* hwndVoid, uint64_t frameIndex) noexcept {
    auto hwnd = static_cast<HWND>(hwndVoid);
    if (!hwnd || !::IsWindow(hwnd)) return;

    HWND prev = g_gameHwnd.exchange(hwnd, std::memory_order_acq_rel);
    if (prev != nullptr && prev != hwnd) {
        g_subclassed.store(false, std::memory_order_release);
        g_subclassedHwnd.store(nullptr, std::memory_order_release);
        g_bootstrapArmed.store(false, std::memory_order_release);
    }

    // Subclass strictly on Present frame >= 2 (after SPL init at frame 1, before mhw_rng at frame 10).
    if (frameIndex < 2ULL || g_subclassed.load(std::memory_order_acquire)) {
        return;
    }

    if (!g_bootstrapArmed.exchange(true, std::memory_order_acq_rel)) {
        const DWORD wndTid = ::GetWindowThreadProcessId(hwnd, nullptr);
        if (wndTid == 0U) {
            g_bootstrapArmed.store(false, std::memory_order_release);
            return;
        }
        if (wndTid == ::GetCurrentThreadId()) {
            TryInstallSubclassOnWindowThread(hwnd);
        } else {
            HHOOK h = ::SetWindowsHookExW(WH_GETMESSAGE, BootstrapGetMsgProc, g_selfModule, wndTid);
            if (h) {
                {
                    std::lock_guard<std::mutex> lk(g_hookMx);
                    if (g_getMsgHook) {
                        ::UnhookWindowsHookEx(g_getMsgHook);
                    }
                    g_getMsgHook = h;
                }
                ::PostMessageW(hwnd, kMsgBootstrapSubclass, 0, 0);
            } else {
                g_bootstrapArmed.store(false, std::memory_order_release);
            }
        }
    }
}

void UpdateInteractivePanelRect(bool active,
                                float minX,
                                float minY,
                                float maxX,
                                float maxY,
                                uint32_t bbW,
                                uint32_t bbH) noexcept {
    std::lock_guard<std::mutex> lk(g_panelRectMx);
    g_panelRectActive = active;
    g_panelMinX       = minX;
    g_panelMinY       = minY;
    g_panelMaxX       = maxX;
    g_panelMaxY       = maxY;
    g_panelBbW        = bbW;
    g_panelBbH        = bbH;
}

void InstallImGuiPlatformHooks(ImGuiIO& io) noexcept {
    // IMPORTANT: Never call SetPropA(hwnd, "IMGUI_CONTEXT", ...) — collides with SPL winmm.dll!
    io.BackendPlatformName = "mhw_overlay_kb_pad";
    io.ConfigFlags |= ImGuiConfigFlags_NoMouse |
                      ImGuiConfigFlags_NoMouseCursorChange |
                      ImGuiConfigFlags_NavEnableKeyboard |
                      ImGuiConfigFlags_NavEnableGamepad;
    io.ConfigFlags &= ~ImGuiConfigFlags_ViewportsEnable;
    io.BackendFlags |= ImGuiBackendFlags_HasGamepad;

    ImGuiPlatformIO& pio = ImGui::GetPlatformIO();
    pio.Platform_SetImeDataFn = OverlaySetImeDataFn;
}

void DrainInputEventsToImGui(ImGuiIO& io,
                             uint32_t backbufferWidth,
                             uint32_t backbufferHeight,
                             float deltaSec,
                             bool allowPanelMouse,
                             FrameInputSnapshot& outSnap) noexcept {
    g_lastBbW.store(backbufferWidth, std::memory_order_relaxed);
    g_lastBbH.store(backbufferHeight, std::memory_order_relaxed);

    io.DisplaySize = ImVec2(
        static_cast<float>(backbufferWidth > 0U ? backbufferWidth : 1U),
        static_cast<float>(backbufferHeight > 0U ? backbufferHeight : 1U));
    io.DisplayFramebufferScale = ImVec2(1.0f, 1.0f);
    io.DeltaTime = (deltaSec > 0.0001f && deltaSec < 1.0f) ? deltaSec : (1.0f / 60.0f);
    io.ConfigFlags |= ImGuiConfigFlags_NoMouseCursorChange;

    std::vector<InputEvent> local;
    {
        std::lock_guard<std::mutex> lk(g_queueMx);
        local.swap(g_eventQueue);
    }

    outSnap = FrameInputSnapshot{};
    std::memcpy(outSnap.keyDown, g_prevKeyDown, sizeof(outSnap.keyDown));
    outSnap.gameTextInputActive = IsGameTextInputActiveSEH(g_exeBase);

    HWND hwnd = g_gameHwnd.load(std::memory_order_acquire);
    QueryReadOnlyMouseSnapshot(hwnd,
                               outSnap.mouseClientX,
                               outSnap.mouseClientY,
                               outSnap.mouseButtonsMask);

    const bool mouseEnabled = allowPanelMouse && g_focused.load(std::memory_order_acquire);
    bool pointerActive = false;
    if (mouseEnabled) {
        io.ConfigFlags &= ~ImGuiConfigFlags_NoMouse;
        pointerActive = IsMousePointerActiveForPanel(
            hwnd,
            static_cast<int>(outSnap.mouseClientX),
            static_cast<int>(outSnap.mouseClientY),
            g_imguiLmbDown);
        outSnap.mousePointerActive = pointerActive;
        if (pointerActive) {
            float bx = 0.0f;
            float by = 0.0f;
            ClientToBackbuffer(hwnd, outSnap.mouseClientX, outSnap.mouseClientY,
                               backbufferWidth, backbufferHeight, bx, by);
            io.AddMousePosEvent(bx, by);
        } else {
            io.AddMousePosEvent(-FLT_MAX, -FLT_MAX);
        }
    } else {
        io.ConfigFlags |= ImGuiConfigFlags_NoMouse;
        if (g_imguiLmbDown) {
            io.AddMouseButtonEvent(0, false);
            g_imguiLmbDown = false;
        }
        io.AddMousePosEvent(-FLT_MAX, -FLT_MAX);
    }

    bool sawLmbDownThisFrame = false;

    for (const InputEvent& ev : local) {
        switch (ev.type) {
            case InputEventType::Key: {
                const bool isDown = (ev.down != 0U);
                const ImGuiKey ik = VirtualKeyToImGuiKey(ev.vkCode);
                if (ik != ImGuiKey_None) {
                    io.AddKeyEvent(ik, isDown);
                    io.SetKeyEventNativeData(ik, static_cast<int>(ev.vkCode), static_cast<int>(ev.scanCode));
                }
                if (ev.vkCode < 256U) {
                    if (isDown) {
                        if (ev.isRepeat == 0U && outSnap.keyDown[ev.vkCode] == 0U) {
                            outSnap.keyPressed[ev.vkCode] = 1U;
                        }
                        outSnap.keyPressedRepeat[ev.vkCode] = 1U;
                        outSnap.keyDown[ev.vkCode] = 1U;
                    } else {
                        outSnap.keyDown[ev.vkCode] = 0U;
                    }
                }
                break;
            }
            case InputEventType::CharUtf16: {
                if (ev.charCode > 0U && ev.charCode < 0x10000U) {
                    io.AddInputCharacterUTF16(static_cast<ImWchar16>(ev.charCode));
                }
                break;
            }
            case InputEventType::Focus: {
                const bool gained = (ev.down != 0U);
                io.AddFocusEvent(gained);
                if (!gained) {
                    std::memset(outSnap.keyDown, 0, sizeof(outSnap.keyDown));
                    if (g_imguiLmbDown) {
                        io.AddMouseButtonEvent(0, false);
                        g_imguiLmbDown = false;
                    }
                    io.AddMousePosEvent(-FLT_MAX, -FLT_MAX);
                }
                break;
            }
            case InputEventType::MousePos: {
                if (mouseEnabled && (pointerActive || g_imguiLmbDown) && ev.mouseX > -1e30f) {
                    float bx = 0.0f;
                    float by = 0.0f;
                    ClientToBackbuffer(hwnd, ev.mouseX, ev.mouseY,
                                       backbufferWidth, backbufferHeight, bx, by);
                    io.AddMousePosEvent(bx, by);
                }
                break;
            }
            case InputEventType::MouseButton: {
                if (mouseEnabled && ev.mouseButton == 0U) {
                    const bool isDown = (ev.down != 0U);
                    if (isDown) {
                        if (ev.mouseX > -1e30f) {
                            float bx = 0.0f;
                            float by = 0.0f;
                            ClientToBackbuffer(hwnd, ev.mouseX, ev.mouseY,
                                               backbufferWidth, backbufferHeight, bx, by);
                            io.AddMousePosEvent(bx, by);
                        }
                        io.AddMouseButtonEvent(0, true);
                        g_imguiLmbDown = true;
                        sawLmbDownThisFrame = true;
                    } else if (g_imguiLmbDown) {
                        if (ev.mouseX > -1e30f) {
                            float bx = 0.0f;
                            float by = 0.0f;
                            ClientToBackbuffer(hwnd, ev.mouseX, ev.mouseY,
                                               backbufferWidth, backbufferHeight, bx, by);
                            io.AddMousePosEvent(bx, by);
                        }
                        io.AddMouseButtonEvent(0, false);
                        g_imguiLmbDown = false;
                    }
                }
                break;
            }
            case InputEventType::MouseWheel: {
                if (mouseEnabled) {
                    outSnap.mouseWheelX += ev.wheelX;
                    outSnap.mouseWheelY += ev.wheelY;
                    if (pointerActive) {
                        io.AddMouseWheelEvent(ev.wheelX, ev.wheelY);
                    }
                }
                break;
            }
        }
    }

    if (mouseEnabled && g_imguiLmbDown && !sawLmbDownThisFrame && ((outSnap.mouseButtonsMask & 1U) == 0U)) {
        io.AddMouseButtonEvent(0, false);
        g_imguiLmbDown = false;
    }

    // Sync modifier keys cleanly with OS state
    const bool ctrlDown  = (::GetKeyState(VK_CONTROL) & 0x8000) != 0;
    const bool shiftDown = (::GetKeyState(VK_SHIFT)   & 0x8000) != 0;
    const bool altDown   = (::GetKeyState(VK_MENU)    & 0x8000) != 0;
    const bool superDown = ((::GetKeyState(VK_LWIN) | ::GetKeyState(VK_RWIN)) & 0x8000) != 0;
    io.AddKeyEvent(ImGuiMod_Ctrl,  ctrlDown);
    io.AddKeyEvent(ImGuiMod_Shift, shiftDown);
    io.AddKeyEvent(ImGuiMod_Alt,   altDown);
    io.AddKeyEvent(ImGuiMod_Super, superDown);

    uint32_t mods = kMhwOverlayModNone;
    if (ctrlDown)  mods |= kMhwOverlayModCtrl;
    if (shiftDown) mods |= kMhwOverlayModShift;
    if (altDown)   mods |= kMhwOverlayModAlt;
    outSnap.keyMods = mods;

    std::memcpy(g_prevKeyDown, outSnap.keyDown, sizeof(g_prevKeyDown));

    // Poll XInput gamepad (player 0) and feed Dear ImGui nav
    PollXInputToImGui(io, outSnap.gamepad);
}

void DiscardQueuedInputEvents() noexcept {
    {
        std::lock_guard<std::mutex> lk(g_queueMx);
        g_eventQueue.clear();
    }
    std::memset(g_prevKeyDown, 0, sizeof(g_prevKeyDown));
    g_imguiLmbDown = false;
}

void SyncCaptureState(bool wantCaptureKeyboard,
                      bool wantCaptureGamepad,
                      bool wantTextInput,
                      bool forceRelease) noexcept {
    const bool effKb   = !forceRelease && wantCaptureKeyboard;
    const bool effPad  = !forceRelease && wantCaptureGamepad;
    const bool effText = !forceRelease && wantTextInput;

    const bool prevKb = g_wantCaptureKeyboard.exchange(effKb, std::memory_order_acq_rel);
    const bool prevPad = g_wantCaptureGamepad.exchange(effPad, std::memory_order_acq_rel);
    const bool prevText = g_wantTextInput.exchange(effText, std::memory_order_acq_rel);

    if (prevKb && !effKb) {
        // Arm trailing release-swallow mask so closing panel with Esc / F10 / ScrollLock
        // never opens MHW's Pause Menu.
        g_swallowVkMask.store(0x07U, std::memory_order_release);
    }

    if (forceRelease || effPad) {
        UpdatePadSwallow(/*forceClear=*/true);
    } else if (prevPad && !effPad) {
        const uint32_t heldMask = QueryLiveXInputButtonsMask();
        if (heldMask != 0U) {
            g_swallowPadMask.store(heldMask, std::memory_order_release);
            g_swallowPadArmedMs.store(GetTickCount64(), std::memory_order_release);
        }
    }
    const bool padSwallowActive = !forceRelease && !effPad && UpdatePadSwallow(/*forceClear=*/false);

    if (prevText != effText || forceRelease) {
        RequestImeSync();
    }

    // Mute game pad input via sAppExt+0x2CD9 (OverlayActive) ONLY when capturing gamepad
    // (or draining trailing release of panel-close pad buttons) and window is focused
    // — NEVER touches ForceShowCursor (+0x2C26) or sMouse (+0xE0)!
    const bool wantPadMute =
        !forceRelease && (effPad || padSwallowActive) && g_focused.load(std::memory_order_acquire);
    {
        std::lock_guard<std::mutex> lk(g_overlayMuteMx);
        ApplyOverlayActiveMuteSEH(g_exeBase,
                                  wantPadMute,
                                  g_overlayMuteApplied,
                                  g_savedOverlayActive);
    }
}

bool HasPendingPadSwallow() noexcept {
    return g_swallowPadMask.load(std::memory_order_acquire) != 0U;
}

void TickPendingPadSwallow() noexcept {
    if (!HasPendingPadSwallow()) return;
    const bool effPad = g_wantCaptureGamepad.load(std::memory_order_acquire);
    const bool padSwallowActive = !effPad && UpdatePadSwallow(/*forceClear=*/false);
    const bool wantPadMute =
        (effPad || padSwallowActive) && g_focused.load(std::memory_order_acquire);
    std::lock_guard<std::mutex> lk(g_overlayMuteMx);
    ApplyOverlayActiveMuteSEH(g_exeBase,
                              wantPadMute,
                              g_overlayMuteApplied,
                              g_savedOverlayActive);
}

void ApplyKeyboardBlockOnMove(std::uintptr_t sKb,
                              uint32_t hubToggleVk,
                              uint32_t cleanShotVk) noexcept {
    if (!addr::IsValidUserPtr(sKb)) return;
    if (g_detaching.load(std::memory_order_acquire)) return;

    const bool gameTyping = IsGameTextInputActiveSEH(g_exeBase);
    const bool wantBlock  = g_wantCaptureKeyboard.load(std::memory_order_acquire) && !gameTyping;
    const uint8_t mask    = g_swallowVkMask.load(std::memory_order_relaxed);

    uint32_t hkSwallow[8]{};
    uint32_t hkHeld[8]{};
    uint32_t hkAny = 0U;
    for (int i = 0; i < 8; ++i) {
        hkSwallow[i] = g_hotkeySwallowKbMask[i].load(std::memory_order_acquire);
        hkHeld[i]    = g_hotkeyConsumedDownMask[i].load(std::memory_order_acquire);
        hkAny |= hkSwallow[i];
    }
    if (!wantBlock && mask == 0U && hkAny == 0U) return;

    uint8_t newMask = mask;
    uint32_t clearHk[8]{};
    ApplyKeyboardBlockSEH(sKb, wantBlock, mask, hubToggleVk, cleanShotVk, hkSwallow, hkHeld, newMask, clearHk);
    if (newMask != mask) {
        g_swallowVkMask.store(newMask, std::memory_order_release);
    }
    for (int i = 0; i < 8; ++i) {
        if (clearHk[i] != 0U) {
            g_hotkeySwallowKbMask[i].fetch_and(~clearHk[i], std::memory_order_acq_rel);
        }
    }
}

void SetCustomImeCaretPos(float clientX, float clientY, float lineHeightPx) noexcept {
    {
        std::lock_guard<std::mutex> lk(g_imeMx);
        g_imeCaret.valid        = true;
        g_imeCaret.clientX      = clientX;
        g_imeCaret.clientY      = clientY;
        g_imeCaret.lineHeightPx = (lineHeightPx > 4.0f) ? lineHeightPx : 18.0f;
    }
    RequestImeSync();
}

bool IsGameTextInputActive() noexcept {
    return IsGameTextInputActiveSEH(g_exeBase);
}

WndProcState GetWndProcState() noexcept {
    WndProcState st{};
    st.hwnd                = g_gameHwnd.load(std::memory_order_acquire);
    st.subclassed          = g_subclassed.load(std::memory_order_acquire);
    st.focused             = g_focused.load(std::memory_order_acquire);
    st.wantCaptureKeyboard = g_wantCaptureKeyboard.load(std::memory_order_acquire);
    st.wantCaptureGamepad  = g_wantCaptureGamepad.load(std::memory_order_acquire);
    st.wantTextInput       = g_wantTextInput.load(std::memory_order_acquire);
    st.gameTextInputActive = IsGameTextInputActiveSEH(g_exeBase);
    st.keyMods             = QueryCurrentKeyMods();
    return st;
}

void GetTrackedClientSize(uint32_t& outW, uint32_t& outH) noexcept {
    outW = 0U;
    outH = 0U;
    HWND hwnd = g_gameHwnd.load(std::memory_order_acquire);
    if (!hwnd) return;
    RECT cr{};
    if (::GetClientRect(hwnd, &cr)) {
        if (cr.right > cr.left) outW = static_cast<uint32_t>(cr.right - cr.left);
        if (cr.bottom > cr.top) outH = static_cast<uint32_t>(cr.bottom - cr.top);
    }
}

} // namespace mhw_overlay
