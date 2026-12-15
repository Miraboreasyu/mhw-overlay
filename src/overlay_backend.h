#pragma once

/*
 * overlay_backend.h -- Frozen internal C++ contract between:
 *  - Core state / Unified Panel / Texture staging (@ovl-core-dev)
 *  - DX11 / DX12 / HDR / Fonts / Keyboard+Gamepad WndProc (@ovl-dx-dev)
 *  - UI & 2D DrawList bridges + dllmain orchestration (@ovl-ui-dev)
 *
 * Keyboard + Gamepad navigation ONLY (zero mouse/cursor support).
 * Strictly CRT heap only (zero MtAllocator). Keep header free of <windows.h>,
 * <d3d11.h>, <d3d12.h>, and imgui.h so every module stays decoupled and testable.
 */

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "../include/mhw_overlay_api.h"

struct ImDrawData;
struct ImGuiContext;
struct ImGuiIO;

namespace mhw_overlay {

// ---- Shared Limits ----
inline constexpr uint32_t kMaxDynamicTextures = 252; // Fits DX12 256-slot heap (slot 0=font, 1..252=dyn)
inline constexpr uint32_t kMaxTextureDim      = 4096;

// ---- HDR & Display Contracts ----

enum class HdrMode : uint8_t {
    Sdr     = static_cast<uint8_t>(kMhwOverlayHdrModeSdr),
    Hdr10Pq = static_cast<uint8_t>(kMhwOverlayHdrModeHdr10Pq),
    ScRgb   = static_cast<uint8_t>(kMhwOverlayHdrModeScRgb),
};

struct HdrInfo {
    HdrMode mode = HdrMode::Sdr;
    bool    hdrActive = false;
    float   gameWhiteNits = 200.0f;      // Raw from sMhRender+0x21C (or 200.0f fallback)
    float   effectiveWhiteNits = 200.0f; // User override (80..1000) or auto clamp(game*0.85, 120, 320)
};

struct DisplaySnapshot {
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t clientWidth = 0;
    uint32_t clientHeight = 0;
    float    dpiScale = 1.0f;
    float    uiScale = 1.0f;
    float    deltaSec = 1.0f / 60.0f;
    uint64_t frameIndex = 0;
    bool     isDx12 = false;
    HdrInfo  hdr{};
    void*    hwnd = nullptr; // Win32 HWND cast as void*
};

// ---- Font Atlas Contract ----

struct FontConfig {
    float    baseSizePx = 16.0f;
    float    userUiScale = 0.0f;    // 0 = Auto from backbuffer height / 1080
    float    dpiScale = 1.0f;
    uint32_t backbufferHeight = 1080;
};

struct FontAtlasPixels {
    const uint8_t* rgba32 = nullptr; // ImGui GetTexDataAsRGBA32 pointer
    int            width = 0;
    int            height = 0;
    uint32_t       generation = 0;   // Incremented whenever atlas is rebuilt
};

// ---- Thread-Safe RGBA8 Texture Staging Queue ----

enum class TextureOpType : uint8_t {
    CreateOrUpdate = 0,
    Destroy        = 1,
};

struct TextureOp {
    TextureOpType        type = TextureOpType::CreateOrUpdate;
    MhwOverlayTexHandle  handle = MHW_OVERLAY_INVALID_HANDLE;
    uint32_t             slotIndex = 0;  // 1..kMaxDynamicTextures
    uint32_t             generation = 0;
    uint32_t             width = 0;
    uint32_t             height = 0;
    std::vector<uint8_t> rgbaPixels;     // Tightly packed width * height * 4 (CRT heap)
};

// Drain pending texture operations on RenderingThread before drawing.
void DrainTextureOps(std::vector<TextureOp>& outOps);

// Relaxed atomic fast check used by Hook_Present zero-idle fast path.
bool HasPendingTextureOps();

// Called by DX11/DX12 backend when SRV is created/updated (non-zero ImTextureID) or destroyed (0).
void SetTextureBackendId(MhwOverlayTexHandle handle, uint64_t imTexId);

// Called by overlay_api_ui.cpp & overlay_api_draw.cpp to map client handle -> ImTextureID (0 if invalid/pending).
uint64_t ResolveImTextureId(MhwOverlayTexHandle handle);

// Clear all bound GPU texture IDs on device loss / shutdown (preserves handle generation safety).
void ResetAllTextureBackendIds();

// Reset entire texture store (offline unit tests only).
void ResetTextureStoreForTests();

// ---- Win32 UI-Thread -> RenderingThread Keyboard-Only POD Queue + XInput Gamepad ----

enum class InputEventType : uint8_t {
    Key         = 0,
    CharUtf16   = 1,
    Focus       = 2,
    MousePos    = 3,
    MouseButton = 4,
    MouseWheel  = 5,
};

struct InputEvent {
    InputEventType type        = InputEventType::Key;
    uint8_t        down        = 0;      // 1=down/gained-focus, 0=up/lost-focus
    uint8_t        isRepeat    = 0;      // 1=auto-repeat keydown
    uint8_t        mouseButton = 0;      // 0=left mouse button
    uint32_t       vkCode      = 0;      // Win32 VK_*
    uint32_t       scanCode    = 0;      // Win32 scan code
    uint32_t       charCode    = 0;      // UTF-16 code unit for CharUtf16
    float          mouseX      = 0.0f;   // Client X for MousePos/MouseButton/MouseWheel
    float          mouseY      = 0.0f;   // Client Y for MousePos/MouseButton/MouseWheel
    float          wheelX      = 0.0f;   // Horizontal wheel delta (in notches)
    float          wheelY      = 0.0f;   // Vertical wheel delta (in notches)
};

struct GamepadState {
    bool     connected = false;
    uint32_t buttons = 0;         // MhwOverlayGamepadBtn bitmask (current frame)
    uint32_t buttonsPressed = 0;  // 0->1 rising edges this frame
    float    leftStickX = 0.0f;   // [-1, 1] after deadzone
    float    leftStickY = 0.0f;   // [-1, 1] after deadzone (+up)
    float    rightStickX = 0.0f;
    float    rightStickY = 0.0f;
    float    leftTrigger = 0.0f;  // [0, 1]
    float    rightTrigger = 0.0f; // [0, 1]
};

struct WndProcState {
    void*    hwnd = nullptr;
    bool     subclassed = false;
    bool     focused = true;
    bool     wantCaptureKeyboard = false;
    bool     wantCaptureGamepad = false;
    bool     wantTextInput = false;
    bool     gameTextInputActive = false;
    uint32_t keyMods = 0; // MhwOverlayKeyMods bitmask
};

// Snapshot pushed once per frame on RenderingThread so MhwOverlayInputApi queries
// stay lock-free and independent of ImGui/Win32 during offline unit tests.
struct FrameInputSnapshot {
    uint32_t     keyMods = 0; // MhwOverlayKeyMods bitmask
    uint8_t      keyDown[256] = {};
    uint8_t      keyPressed[256] = {};       // non-repeat press edge this frame
    uint8_t      keyPressedRepeat[256] = {}; // press edge or auto-repeat this frame
    GamepadState gamepad{};
    float        mouseClientX = 0.0f;        // Read-only passthrough (overlay never hijacks mouse)
    float        mouseClientY = 0.0f;
    uint32_t     mouseButtonsMask = 0;       // Bit 0=L, 1=R, 2=M, 3=X1, 4=X2
    bool         gameTextInputActive = false;
    float        mouseWheelX = 0.0f;
    float        mouseWheelY = 0.0f;
    bool         mousePointerActive = false;
};

struct ImeCaretState {
    bool  valid = false;
    float clientX = 0.0f;
    float clientY = 0.0f;
    float lineHeightPx = 18.0f;
};

// ---- DX11 / DX12 Rendering Backend Contract ----

struct RenderFrameParams {
    void*    d3dRender = nullptr; // cD3DRender*
    void*    hwnd = nullptr;      // HWND
    uint32_t backbufferWidth = 0;
    uint32_t backbufferHeight = 0;
    HdrInfo  hdr{};
    bool     fontAtlasDirty = false;
    uint32_t fontAtlasGen = 0;
};

class IOverlayBackend {
public:
    virtual ~IOverlayBackend() = default;

    virtual const char* Name() const = 0;
    virtual bool        IsDx12() const = 0;

    // Inspect cD3DRender to fill backbuffer dimensions, HWND, and HDR mode.
    // On DX12: if swap->GetFullscreenState() != fullscreenLatch (+0x26C), MUST call WaitForIdle()
    // and return false immediately so cD3DRender::present12 runs resizeBuffers12 cleanly.
    // Returns false if device/swapchain is not ready or occluded.
    virtual bool QueryFrameInfo(void* d3dRender,
                                float userHdrWhiteNits,
                                RenderFrameParams& outParams) = 0;

    // Upload/rebuild font atlas (if fontAtlasDirty) and commit pending dynamic RGBA texture ops.
    // MUST call SetTextureBackendId(op.handle, imTexId) for CreateOrUpdate and 0 for Destroy.
    // Called on RenderingThread before ImGui::NewFrame().
    virtual bool PrepareFrame(const RenderFrameParams& params,
                              const FontAtlasPixels& fontPixels,
                              const std::vector<TextureOp>& texOps) = 0;

    // Render ImDrawData directly onto backbuffer (SDR, HDR10 PQ, and scRGB via unified HDR pixel shader).
    // DX11 MUST lock PresentLock (+0x1620, outer) then ImmediateContextCs (+0x15F8, inner) and NEVER cache backbuffer/RTV.
    // DX12 MUST NEVER AddRef MHW's backBuffers[bbIdx] and MUST reuse MHW's RTV CPU handle.
    virtual bool RenderDrawData(const RenderFrameParams& params,
                                ImDrawData* drawData) = 0;

    // Drain GPU work (required on DX12 prior to font atlas rebuild or Shutdown).
    virtual void WaitForIdle() = 0;

    // Release all owned GPU resources cleanly.
    virtual void Shutdown() = 0;
};

// Implemented by @ovl-dx-dev in overlay_backend_dx11.cpp & overlay_backend_dx12.cpp
IOverlayBackend* GetDx11Backend();
IOverlayBackend* GetDx12Backend();

// ---- Helper: HDR White Nits Computation (shared across DX11/DX12/Panel) ----
inline float ComputeEffectiveHdrWhiteNits(float gameWhiteNits, float userOverrideNits) {
    if (userOverrideNits >= 80.0f && userOverrideNits <= 1000.0f) {
        return userOverrideNits;
    }
    float g = gameWhiteNits;
    if (!(g >= 50.0f && g <= 2000.0f)) {
        g = 200.0f;
    }
    float autoNits = g * 0.85f;
    if (autoNits < 120.0f) autoNits = 120.0f;
    if (autoNits > 320.0f) autoNits = 320.0f;
    return autoNits;
}

// ---- Sub-Table Accessors (wired into root MhwOverlayApi in dllmain.cpp) ----
const MhwOverlayLayerApi* GetLayerApiTable(); // overlay_state.cpp
const MhwOverlayInputApi* GetInputApiTable(); // overlay_state.cpp
const MhwOverlayTexApi*   GetTexApiTable();   // overlay_api_tex.cpp
const MhwOverlayUiApi*    GetUiApiTable();    // overlay_api_ui.cpp
const MhwOverlayDrawApi*  GetDrawApiTable();  // overlay_api_draw.cpp

// RenderingThread-local scope setter so MhwOverlayUiApi::BeginHudWidget inherits
// the active 2D layer's effectiveOpacity (or falls back to global HUD opacity).
void SetCurrentHudLayerOpacity(float opacity, bool active) noexcept;

} // namespace mhw_overlay
