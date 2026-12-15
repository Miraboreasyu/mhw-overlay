// ============================================================================
//  dllmain.cpp -- mhw_overlay.dll Entrypoint, C ABI Export, Chained Hooks &
//  Per-Frame Orchestration (DX11/DX12/HDR + CJK Fonts + KB/Gamepad Unified Panel)
// ============================================================================
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include "../include/mhw_overlay_api.h"
#include "overlay_addresses.h"
#include "overlay_backend.h"
#include "overlay_fonts.h"
#include "overlay_hook.h"
#include "overlay_hub.h"
#include "overlay_state.h"
#include "overlay_wndproc.h"

#include "imgui.h"

#include <atomic>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

namespace mhw_overlay {
namespace {

using D3DPresentFn    = std::uint64_t(__fastcall*)(std::uintptr_t, std::uint64_t, std::uint64_t, std::uint64_t);
using SKeyboardMoveFn = void(__fastcall*)(std::uintptr_t);
using GetDpiForWindowFn = UINT(WINAPI*)(HWND);

// ---- Module / Runtime Globals ----
HMODULE                    g_selfModule        = nullptr;
HANDLE                     g_initThread        = nullptr;
std::uintptr_t             g_exeBase           = 0U;
std::uintptr_t             g_exeEnd            = 0U;
std::atomic<bool>          g_detaching{false};
std::atomic<bool>          g_hooksInstalled{false};

void*                      g_origPresentRaw    = nullptr;
void*                      g_origKbMoveRaw     = nullptr;

std::atomic<uint64_t>      g_presentFrameCount{0ULL};
std::atomic<uint32_t>      g_cachedPanelVk{kDefaultPanelHotkeyVk};     // VK_F10
std::atomic<uint32_t>      g_cachedCleanShotVk{kDefaultCleanShotHotkeyVk}; // VK_SCROLL

ImGuiContext*              g_imguiCtx          = nullptr;
IOverlayBackend*           g_activeBackend     = nullptr;
IOverlayBackend*           g_loggedBackend     = nullptr;
uint32_t                   g_uploadedFontGen   = 0U;
bool                       g_lastCaptureActive = false;
bool                       g_wasIdle           = true;
LARGE_INTEGER              g_qpcFreq{};
LARGE_INTEGER              g_lastQpc{};
bool                       g_qpcInit           = false;

// ---- Lightweight Idle Gamepad Toggle Poller (Zero-Cost When Disconnected) ----
struct IdleXInputGamepad {
    uint16_t wButtons;
    uint8_t  bLeftTrigger;
    uint8_t  bRightTrigger;
    int16_t  sThumbLX;
    int16_t  sThumbLY;
    int16_t  sThumbRX;
    int16_t  sThumbRY;
};
struct IdleXInputState {
    uint32_t          dwPacketNumber;
    IdleXInputGamepad Gamepad;
};
using IdleXInputGetStateFn = DWORD(WINAPI*)(DWORD, IdleXInputState*);

struct IdleGamepadPoller {
    HMODULE              mod = nullptr;
    IdleXInputGetStateFn getState = nullptr;
    bool                 triedLoad = false;
    bool                 connected = false;
    uint32_t             prevMask = 0U;
    uint64_t             nextProbeFrame = 0ULL;

    void ensureLoaded() noexcept {
        if (triedLoad) return;
        triedLoad = true;
        static const wchar_t* kDlls[] = { L"xinput1_4.dll", L"xinput1_3.dll", L"xinput9_1_0.dll" };
        for (const wchar_t* name : kDlls) {
            HMODULE h = ::GetModuleHandleW(name);
            if (!h) h = ::LoadLibraryW(name);
            if (h) {
                auto fn = reinterpret_cast<IdleXInputGetStateFn>(::GetProcAddress(h, "XInputGetState"));
                if (fn) {
                    mod = h;
                    getState = fn;
                    return;
                }
            }
        }
    }

    bool pollToggleEdge(uint64_t frameIndex, uint32_t toggleMask) noexcept {
        if (toggleMask == 0U) return false;
        // When disconnected, probe only once every 120 frames (~2s) to stay near-zero overhead.
        if (!connected && frameIndex < nextProbeFrame) {
            return false;
        }
        ensureLoaded();
        if (!getState) {
            nextProbeFrame = frameIndex + 600ULL;
            return false;
        }
        IdleXInputState xs{};
        if (getState(0U, &xs) != ERROR_SUCCESS) {
            connected = false;
            prevMask = 0U;
            nextProbeFrame = frameIndex + 120ULL;
            return false;
        }
        connected = true;
        const uint16_t b = xs.Gamepad.wButtons;
        uint32_t mask = 0U;
        if (b & 0x0001U) mask |= kMhwOvlPadDpadUp;
        if (b & 0x0002U) mask |= kMhwOvlPadDpadDown;
        if (b & 0x0004U) mask |= kMhwOvlPadDpadLeft;
        if (b & 0x0008U) mask |= kMhwOvlPadDpadRight;
        if (b & 0x0010U) mask |= kMhwOvlPadStart;
        if (b & 0x0020U) mask |= kMhwOvlPadBack;
        if (b & 0x0040U) mask |= kMhwOvlPadL3;
        if (b & 0x0080U) mask |= kMhwOvlPadR3;
        if (b & 0x0100U) mask |= kMhwOvlPadLB;
        if (b & 0x0200U) mask |= kMhwOvlPadRB;
        if (b & 0x1000U) mask |= kMhwOvlPadA;
        if (b & 0x2000U) mask |= kMhwOvlPadB;
        if (b & 0x4000U) mask |= kMhwOvlPadX;
        if (b & 0x8000U) mask |= kMhwOvlPadY;

        const uint32_t pressed = mask & ~prevMask;
        prevMask = mask;
        return ((mask & toggleMask) == toggleMask) && ((pressed & toggleMask) != 0U);
    }
} g_idlePad;

// ---- File Logger (nativePC\plugins\mhw_overlay.log) ----
std::mutex  g_logMx;
std::string g_logPath = "nativePC\\plugins\\mhw_overlay.log";
bool        g_logTruncated = false;

std::string ResolveModuleSiblingPath(HMODULE mod, const char* fileName) {
    char buf[MAX_PATH] = {};
    DWORD len = ::GetModuleFileNameA(mod, buf, MAX_PATH);
    if (len > 0 && len < MAX_PATH) {
        std::string full(buf, len);
        size_t slash = full.find_last_of("\\/");
        if (slash != std::string::npos) {
            return full.substr(0, slash + 1) + fileName;
        }
    }
    return std::string("nativePC\\plugins\\") + fileName;
}

void LogLine(const char* fmt, ...) noexcept {
    try {
        std::lock_guard<std::mutex> lk(g_logMx);
        const char* mode = g_logTruncated ? "a" : "w";
        FILE* fp = nullptr;
        if (::fopen_s(&fp, g_logPath.c_str(), mode) != 0 || !fp) {
            return;
        }
        g_logTruncated = true;

        SYSTEMTIME st{};
        ::GetLocalTime(&st);
        std::fprintf(fp, "[%02u:%02u:%02u.%03u] ",
                     st.wHour, st.wMinute, st.wSecond, st.wMilliseconds);
        va_list ap;
        va_start(ap, fmt);
        std::vfprintf(fp, fmt, ap);
        va_end(ap);
        std::fputc('\n', fp);
        std::fclose(fp);
    } catch (...) {}
}

// ---- SEH Helpers (separated from C++ objects for /EHsc compatibility) ----

HWND ReadSwapHwndSEH(std::uintptr_t d3dRender) noexcept {
    if (!addr::IsValidUserPtr(d3dRender)) return nullptr;
    __try {
        return *reinterpret_cast<HWND*>(d3dRender + addr::kOffD3DSwapHwnd);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return nullptr;
    }
}

bool ReadIsDx12SEH(std::uintptr_t exeBase) noexcept {
    if (!exeBase) return false;
    __try {
        return *reinterpret_cast<const uint8_t*>(exeBase + addr::kRvaIsD3D12Byte) != 0U;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

void InvokeLayerCallbackSEH(MhwOverlayRenderFn fn,
                            const MhwOverlayFrameCtx* ctx,
                            void* userData) noexcept {
    if (!fn || !ctx) return;
    __try {
        fn(ctx, userData);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        // Swallow third-party plugin faults to keep the game alive.
    }
}

float QueryDpiScaleForWindow(HWND hwnd) noexcept {
    static GetDpiForWindowFn s_getDpi = []() noexcept -> GetDpiForWindowFn {
        HMODULE u32 = ::GetModuleHandleW(L"user32.dll");
        return u32 ? reinterpret_cast<GetDpiForWindowFn>(::GetProcAddress(u32, "GetDpiForWindow")) : nullptr;
    }();
    if (s_getDpi && hwnd && ::IsWindow(hwnd)) {
        const UINT dpi = s_getDpi(hwnd);
        if (dpi >= 48U && dpi <= 480U) {
            return static_cast<float>(dpi) / 96.0f;
        }
    }
    return 1.0f;
}

float ComputeDeltaSec() noexcept {
    if (!g_qpcInit) {
        ::QueryPerformanceFrequency(&g_qpcFreq);
        ::QueryPerformanceCounter(&g_lastQpc);
        g_qpcInit = true;
        return 1.0f / 60.0f;
    }
    LARGE_INTEGER now{};
    ::QueryPerformanceCounter(&now);
    const double dt = (g_qpcFreq.QuadPart > 0)
        ? static_cast<double>(now.QuadPart - g_lastQpc.QuadPart) / static_cast<double>(g_qpcFreq.QuadPart)
        : (1.0 / 60.0);
    g_lastQpc = now;
    if (dt < 0.0005) return 0.0005f;
    if (dt > 0.25)   return 0.25f;
    return static_cast<float>(dt);
}

// ---- Root C ABI Callbacks & Table ----

bool MHW_OVERLAY_CALL Root_IsReady() {
    return GetOverlayState().IsReady();
}

void MHW_OVERLAY_CALL Root_GetDisplayInfo(MhwOverlayDisplayInfo* outInfo) {
    GetOverlayState().GetDisplayInfo(outInfo);
}

const MhwOverlayApi g_rootApi = {
    MHW_OVERLAY_MAGIC,
    MHW_OVERLAY_API_VERSION,
    static_cast<uint32_t>(sizeof(MhwOverlayApi)),
    MHW_OVERLAY_RUNTIME_BUILD,
    GetLayerApiTable(),
    GetUiApiTable(),
    GetDrawApiTable(),
    GetTexApiTable(),
    GetInputApiTable(),
    &Root_IsReady,
    &Root_GetDisplayInfo
};

// ---- UI-Thread Hotkey Pre-Filter ----

bool OnUiThreadHotkeyPreFilter(uint32_t vkCode, uint32_t keyMods, bool isRepeat, bool wantTextInput) {
    if (g_detaching.load(std::memory_order_acquire)) {
        return false;
    }
    return GetOverlayState().ProcessKeyDown(vkCode, keyMods, isRepeat, wantTextInput);
}

// ---- ImGui Context Bootstrap (RenderingThread only) ----

bool EnsureImGuiInitialized() noexcept {
    if (g_imguiCtx != nullptr) {
        ImGui::SetCurrentContext(g_imguiCtx);
        return true;
    }
    try {
        IMGUI_CHECKVERSION();
        g_imguiCtx = ImGui::CreateContext();
        if (!g_imguiCtx) return false;
        ImGui::SetCurrentContext(g_imguiCtx);

        ImGuiIO& io = ImGui::GetIO();
        io.IniFilename = nullptr; // Never write imgui.ini into game root
        io.LogFilename = nullptr;

        InitOverlayBaseStyle();
        ApplyOverlayHubStyle();
        CaptureOverlayBaseStyle();
        InstallImGuiPlatformHooks(io);
        GetOverlayState().SetReady(true);
        LogLine("ImGui context initialized (KB+Gamepad nav, NoMouse)");
        return true;
    } catch (...) {
        return false;
    }
}

// ---- Hook 2: sKeyboard::move @ RVA 0x022E74F0 ----

void __fastcall Hook_SKeyboardMove(std::uintptr_t sKb) {
    auto orig = reinterpret_cast<SKeyboardMoveFn>(g_origKbMoveRaw);
    if (orig) {
        orig(sKb);
    }
    if (g_detaching.load(std::memory_order_acquire)) {
        return;
    }
    ApplyKeyboardBlockOnMove(
        sKb,
        g_cachedPanelVk.load(std::memory_order_relaxed),
        g_cachedCleanShotVk.load(std::memory_order_relaxed));
}

// ---- Per-Frame Render Driver (RenderingThread) ----

void RenderOverlayFrame(std::uintptr_t d3dRender, uint64_t frameIndex) noexcept {
    OverlayState& state = GetOverlayState();

    const bool isDx12 = ReadIsDx12SEH(g_exeBase);
    IOverlayBackend* backend = isDx12 ? GetDx12Backend() : GetDx11Backend();
    if (!backend) return;

    if (g_activeBackend != nullptr && g_activeBackend != backend) {
        g_activeBackend->Shutdown();
        ResetAllTextureBackendIds();
        g_uploadedFontGen = 0U;
    }
    g_activeBackend = backend;

    const OverlayConfig cfg = state.GetConfig();
    g_cachedPanelVk.store(cfg.panelHotkeyVk, std::memory_order_relaxed);
    g_cachedCleanShotVk.store(cfg.cleanShotHotkeyVk, std::memory_order_relaxed);

    RenderFrameParams params{};
    if (!backend->QueryFrameInfo(reinterpret_cast<void*>(d3dRender), cfg.hdrWhiteNits, params)) {
        UpdateInteractivePanelRect(false, 0.0f, 0.0f, 0.0f, 0.0f, 0U, 0U);
        if (g_lastCaptureActive) {
            SyncCaptureState(false, false, false, /*forceRelease=*/true);
            g_lastCaptureActive = false;
        }
        return;
    }

    if (!EnsureImGuiInitialized()) {
        return;
    }

    HWND hwnd = static_cast<HWND>(params.hwnd);
    const float dpiScale = QueryDpiScaleForWindow(hwnd);
    uint32_t clientW = 0U;
    uint32_t clientH = 0U;
    GetTrackedClientSize(clientW, clientH);
    if (clientW == 0U) clientW = params.backbufferWidth;
    if (clientH == 0U) clientH = params.backbufferHeight;

    // 1. Rebuild shared CJK font atlas strictly between frames (calls WaitForIdle on DX12).
    FontConfig fontCfg{};
    fontCfg.baseSizePx       = 16.0f;
    fontCfg.userUiScale      = cfg.uiScale;
    fontCfg.dpiScale         = dpiScale;
    fontCfg.backbufferHeight = params.backbufferHeight;

    FontAtlasPixels fontPixels{};
    bool fontRebuilt = false;
    float effectiveScale = 1.0f;
    EnsureFontAtlas(fontCfg, backend, fontPixels, fontRebuilt, effectiveScale);

    params.fontAtlasDirty = fontRebuilt || (g_uploadedFontGen != fontPixels.generation);
    params.fontAtlasGen   = fontPixels.generation;

    // 2. Drain pending thread-safe dynamic RGBA texture ops and prepare GPU resources.
    std::vector<TextureOp> texOps;
    DrainTextureOps(texOps);

    if (!backend->PrepareFrame(params, fontPixels, texOps)) {
        return;
    }
    g_uploadedFontGen = fontPixels.generation;
    if (g_loggedBackend != backend) {
        g_loggedBackend = backend;
        LogLine("Backend active: backend=%s, res=%ux%u, hdrMode=%u, hdrActive=%d, whiteNits=%.1f, uiScale=%.2f",
                backend->Name(),
                params.backbufferWidth,
                params.backbufferHeight,
                static_cast<unsigned>(params.hdr.mode),
                params.hdr.hdrActive ? 1 : 0,
                params.hdr.effectiveWhiteNits,
                effectiveScale);
    }

    // 3. Drain Win32 POD keyboard/IME/mouse queue + poll XInput gamepad into ImGuiIO before NewFrame().
    const float deltaSec = ComputeDeltaSec();
    const bool allowPanelMouse = state.IsPanelOpen() && !state.IsCleanScreenshotMode();
    FrameInputSnapshot inputSnap{};
    DrainInputEventsToImGui(ImGui::GetIO(),
                            params.backbufferWidth,
                            params.backbufferHeight,
                            deltaSec,
                            allowPanelMouse,
                            inputSnap);
    state.UpdateFrameInput(inputSnap);

    // 4. Process gamepad panel toggle (LB+Back) and vertical tab switching (LB/RB).
    const bool typingActive = inputSnap.gameTextInputActive || state.IsImGuiWantTextInput();
    state.ProcessGamepadEdges(inputSnap.gamepad, typingActive);

    // 5. Apply any custom IME caret position reported via MhwOverlayInputApi::SetImeCaretPos.
    ImeCaretState customCaret{};
    if (state.ConsumeImeCaretState(customCaret) && customCaret.valid) {
        SetCustomImeCaretPos(customCaret.clientX, customCaret.clientY, customCaret.lineHeightPx);
    }

    // 6. Publish per-frame display snapshot.
    DisplaySnapshot dispSnap{};
    dispSnap.width        = params.backbufferWidth;
    dispSnap.height       = params.backbufferHeight;
    dispSnap.clientWidth  = clientW;
    dispSnap.clientHeight = clientH;
    dispSnap.dpiScale     = dpiScale;
    dispSnap.uiScale      = effectiveScale;
    dispSnap.deltaSec     = deltaSec;
    dispSnap.frameIndex   = frameIndex;
    dispSnap.isDx12       = isDx12;
    dispSnap.hdr          = params.hdr;
    dispSnap.hwnd         = params.hwnd;
    state.UpdateDisplaySnapshot(dispSnap);

    MhwOverlayDisplayInfo dispInfo{};
    state.GetDisplayInfo(&dispInfo);

    // 7. Build ImGui frame: always-on 2D Background/Hud layers + Unified Vertical-Tab Panel.
    ImGui::NewFrame();

    const std::vector<RenderLayerItem> layers = state.CollectRenderLayers();
    for (const RenderLayerItem& layer : layers) {
        MhwOverlayFrameCtx fctx{};
        fctx.structSize   = static_cast<uint32_t>(sizeof(MhwOverlayFrameCtx));
        fctx.api          = &g_rootApi;
        fctx.layer        = layer.handle;
        fctx.display      = dispInfo;
        fctx.layerOpacity = layer.effectiveOpacity;
        SetCurrentHudLayerOpacity(layer.effectiveOpacity, true);
        InvokeLayerCallbackSEH(layer.onRender, &fctx, layer.userData);
        SetCurrentHudLayerOpacity(1.0f, false);
    }

    RenderOverlayHub(&g_rootApi);

    ImGui::Render();

    // 8. Zero-draw early-out: dispatch DX11/DX12 draw ONLY when vertices exist or texture ops staged.
    ImDrawData* drawData = ImGui::GetDrawData();
    const bool hasDraw = (drawData != nullptr &&
                          drawData->CmdListsCount > 0 &&
                          drawData->TotalVtxCount > 0);
    if (hasDraw || !texOps.empty()) {
        backend->RenderDrawData(params, drawData);
    }

    // 9. Sync capture flags (keyboard block + sAppExt+0x2CD9 pad mute + IME).
    const bool panelActive = state.IsPanelOpen() && !state.IsCleanScreenshotMode();
    const bool wantText = panelActive && ImGui::GetIO().WantTextInput;
    state.SetImGuiWantTextInput(wantText);

    const bool capKb  = state.IsOverlayCapturingKeyboard();
    const bool capPad = state.IsOverlayCapturingGamepad();
    SyncCaptureState(capKb, capPad, wantText, /*forceRelease=*/false);
    g_lastCaptureActive = (capKb || capPad || wantText);
}

// ---- Hook 1: cD3DRender::present @ RVA 0x023AA290 ----

std::uint64_t __fastcall Hook_D3DPresent(std::uintptr_t d3dRender,
                                         std::uint64_t a2,
                                         std::uint64_t a3,
                                         std::uint64_t a4) {
    auto orig = reinterpret_cast<D3DPresentFn>(g_origPresentRaw);
    if (g_detaching.load(std::memory_order_acquire)) {
        return orig ? orig(d3dRender, a2, a3, a4) : 0ULL;
    }

    const uint64_t frameIndex = g_presentFrameCount.fetch_add(1ULL, std::memory_order_relaxed) + 1ULL;

    // Bootstrap window-thread WndProc subclass on Present frame >= 2 even when overlay is idle.
    HWND hwnd = ReadSwapHwndSEH(d3dRender);
    if (hwnd) {
        OnPresentWndProcTick(hwnd, frameIndex);
    }

    OverlayState& state = GetOverlayState();

    // Zero-idle fast path: single relaxed atomic check when panel closed, no visible 2D layers,
    // and no pending dynamic texture operations.
    bool hasWork = state.HasActiveRenderWork() || HasPendingTextureOps();
    if (!hasWork) {
        // Release any lingering capture state once when transitioning to idle.
        if (g_lastCaptureActive) {
            UpdateInteractivePanelRect(false, 0.0f, 0.0f, 0.0f, 0.0f, 0U, 0U);
            SyncCaptureState(false, false, false, /*forceRelease=*/false);
            g_lastCaptureActive = false;
        } else if (HasPendingPadSwallow()) {
            TickPendingPadSwallow();
        }
        // Lightweight gamepad toggle wake-up (LB+Back) while idle.
        const OverlayConfig cfg = state.GetConfig();
        if (cfg.gamepadToggleMask != 0U &&
            !state.HasExternalCapture() &&
            !IsGameTextInputActive() &&
            g_idlePad.pollToggleEdge(frameIndex, cfg.gamepadToggleMask)) {
            state.SetPanelOpen(true);
            if (state.IsCleanScreenshotMode()) {
                state.SetCleanScreenshotMode(false);
            }
            hasWork = true;
        }
    }

    if (hasWork) {
        if (g_wasIdle) {
            DiscardQueuedInputEvents();
            g_wasIdle = false;
        }
        RenderOverlayFrame(d3dRender, frameIndex);
    } else {
        g_wasIdle = true;
    }

    return orig ? orig(d3dRender, a2, a3, a4) : 0ULL;
}

// ---- Background Init Thread (Waits for SteamStub Unpack & Installs 2 Chained Hooks) ----

DWORD WINAPI InitThreadProc(LPVOID) {
    HMODULE exeMod = ::GetModuleHandleW(nullptr);
    g_exeBase = reinterpret_cast<std::uintptr_t>(exeMod);
    g_exeEnd  = g_exeBase + 0x06000000ULL;

    if (g_exeBase) {
        auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(g_exeBase);
        if (dos->e_magic == IMAGE_DOS_SIGNATURE) {
            auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(g_exeBase + dos->e_lfanew);
            if (nt->Signature == IMAGE_NT_SIGNATURE) {
                g_exeEnd = g_exeBase + nt->OptionalHeader.SizeOfImage;
            }
        }
    }

    g_logPath = ResolveModuleSiblingPath(g_selfModule, "mhw_overlay.log");
    const std::string iniPath = ResolveModuleSiblingPath(g_selfModule, "mhw_overlay.ini");
    GetOverlayState().SetIniPath(iniPath);
    const bool loadedIni = GetOverlayState().LoadIni(iniPath);

    const OverlayConfig cfg = GetOverlayState().GetConfig();
    g_cachedPanelVk.store(cfg.panelHotkeyVk, std::memory_order_relaxed);
    g_cachedCleanShotVk.store(cfg.cleanShotHotkeyVk, std::memory_order_relaxed);

    LogLine("mhw_overlay.dll starting (exeBase=0x%llX, exeEnd=0x%llX, ini=%s [%s])",
            static_cast<unsigned long long>(g_exeBase),
            static_cast<unsigned long long>(g_exeEnd),
            iniPath.c_str(),
            loadedIni ? "loaded" : "defaults");

    InitWndProc(g_exeBase, g_selfModule, &OnUiThreadHotkeyPreFilter);

    const std::uintptr_t presentSite = g_exeBase + addr::kRvaD3DPresent;
    const std::uintptr_t kbMoveSite  = g_exeBase + addr::kRvaSKeyboardMove;

    // Wait for SteamStub unpack by checking post-prologue tails (works even if mhw_rng already chained).
    bool unpacked = false;
    for (int i = 0; i < 2400 && !g_detaching.load(std::memory_order_acquire); ++i) {
        const bool okPresent = hook::CheckUnpackedTailSEH(
            presentSite, addr::kTailOffD3DPresent, addr::kTailD3DPresent, sizeof(addr::kTailD3DPresent));
        const bool okKb = hook::CheckUnpackedTailSEH(
            kbMoveSite, addr::kTailOffSKeyboardMove, addr::kTailSKeyboardMove, sizeof(addr::kTailSKeyboardMove));
        if (okPresent && okKb) {
            unpacked = true;
            break;
        }
        ::Sleep(25);
    }

    if (g_detaching.load(std::memory_order_acquire)) {
        return 0;
    }
    if (!unpacked) {
        LogLine("ERROR: Timed out waiting for MHW 15.23 SteamStub unpack (present=0x%llX, kbMove=0x%llX)",
                static_cast<unsigned long long>(presentSite),
                static_cast<unsigned long long>(kbMoveSite));
        return 1;
    }

    if (!hook::InitPool(g_exeBase, g_exeEnd)) {
        LogLine("ERROR: Failed to initialize W^X trampoline pool within +-2GB of exe");
        return 1;
    }

    char errBuf[256] = {};
    bool chainedPresent = false;
    std::uintptr_t chainedTargetP = 0U;
    std::uintptr_t relayP = 0U;
    if (!hook::InstallDetour5(presentSite,
                              reinterpret_cast<void*>(&Hook_D3DPresent),
                              &g_origPresentRaw,
                              addr::kPrologueD3DPresent,
                              &chainedPresent,
                              &chainedTargetP,
                              &relayP,
                              errBuf,
                              sizeof(errBuf))) {
        LogLine("ERROR: Failed to hook cD3DRender::present @ 0x%llX: %s",
                static_cast<unsigned long long>(presentSite), errBuf);
        return 1;
    }
    LogLine("Hooked cD3DRender::present @ 0x%llX (relay=0x%llX, chained=%d, prevTarget=0x%llX)",
            static_cast<unsigned long long>(presentSite),
            static_cast<unsigned long long>(relayP),
            chainedPresent ? 1 : 0,
            static_cast<unsigned long long>(chainedTargetP));

    bool chainedKb = false;
    std::uintptr_t chainedTargetK = 0U;
    std::uintptr_t relayK = 0U;
    errBuf[0] = '\0';
    if (!hook::InstallDetour5(kbMoveSite,
                              reinterpret_cast<void*>(&Hook_SKeyboardMove),
                              &g_origKbMoveRaw,
                              addr::kPrologueSKeyboardMove,
                              &chainedKb,
                              &chainedTargetK,
                              &relayK,
                              errBuf,
                              sizeof(errBuf))) {
        LogLine("WARN: Failed to hook sKeyboard::move @ 0x%llX: %s (continuing without kb block)",
                static_cast<unsigned long long>(kbMoveSite), errBuf);
    } else {
        LogLine("Hooked sKeyboard::move @ 0x%llX (relay=0x%llX, chained=%d, prevTarget=0x%llX)",
                static_cast<unsigned long long>(kbMoveSite),
                static_cast<unsigned long long>(relayK),
                chainedKb ? 1 : 0,
                static_cast<unsigned long long>(chainedTargetK));
    }

    g_hooksInstalled.store(true, std::memory_order_release);
    LogLine("mhw_overlay.dll ready (unified panel: %s / %s, cleanShot: %s)",
            FormatHotkeyText(cfg.panelHotkeyVk, cfg.panelHotkeyMods).c_str(),
            FormatGamepadMaskText(cfg.gamepadToggleMask).c_str(),
            FormatHotkeyText(cfg.cleanShotHotkeyVk, cfg.cleanShotHotkeyMods).c_str());
    return 0;
}

void ShutdownOverlay(bool processTerminating) noexcept {
    g_detaching.store(true, std::memory_order_release);
    GetOverlayState().SetReady(false);

    if (processTerminating) {
        // Minimal safe teardown during process exit (other threads may already be terminated).
        SyncCaptureState(false, false, false, /*forceRelease=*/true);
        return;
    }

    if (g_initThread) {
        ::WaitForSingleObject(g_initThread, 2000);
        ::CloseHandle(g_initThread);
        g_initThread = nullptr;
    }

    if (g_hooksInstalled.exchange(false, std::memory_order_acq_rel)) {
        hook::RemoveAllHooks();
    }

    ShutdownWndProc();

    if (g_activeBackend) {
        g_activeBackend->WaitForIdle();
        g_activeBackend->Shutdown();
        g_activeBackend = nullptr;
    }
    g_loggedBackend = nullptr;
    ResetAllTextureBackendIds();
    ResetFontManager();

    if (g_imguiCtx) {
        ImGui::DestroyContext(g_imguiCtx);
        g_imguiCtx = nullptr;
    }

    LogLine("mhw_overlay.dll detached cleanly");
}

} // namespace
} // namespace mhw_overlay

extern "C" __declspec(dllexport)
const MhwOverlayApi* MHW_OVERLAY_CALL MhwOverlay_GetApi(void) {
    return &mhw_overlay::g_rootApi;
}

BOOL APIENTRY DllMain(HMODULE hModule, DWORD ulReasonForCall, LPVOID lpvReserved) {
    if (ulReasonForCall == DLL_PROCESS_ATTACH) {
        mhw_overlay::g_selfModule = hModule;
        ::DisableThreadLibraryCalls(hModule);
        mhw_overlay::g_initThread = ::CreateThread(nullptr, 0, &mhw_overlay::InitThreadProc, nullptr, 0, nullptr);
    } else if (ulReasonForCall == DLL_PROCESS_DETACH) {
        mhw_overlay::ShutdownOverlay(lpvReserved != nullptr);
    }
    return TRUE;
}
