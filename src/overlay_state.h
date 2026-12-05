#pragma once

/*
 * overlay_state.h -- Core state engine for mhw_overlay.dll:
 *  - Unified panel vertical sidebar tab registry (generation-tagged 64-bit handles)
 *  - Always-on 2D Background / HUD layer registry with deterministic sorting
 *  - Keyboard + Gamepad input capture & external capture coexistence
 *  - Global hotkey registry with duplicate (vk, mods) conflict detection & atomic drain
 *  - INI configuration persistence (nativePC\plugins\mhw_overlay.ini)
 *
 * Strictly CRT heap only (zero MtAllocator). Zero Win32/DX/ImGui headers required.
 */

#include <atomic>
#include <cstdint>
#include <deque>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include "../include/mhw_overlay_api.h"
#include "overlay_backend.h"

namespace mhw_overlay {

inline constexpr uint32_t kDefaultPanelHotkeyVk     = 0x79U; // VK_F10
inline constexpr uint32_t kDefaultCleanShotHotkeyVk = 0x91U; // VK_SCROLL

inline constexpr int   kPanelDockLeft        = 0;
inline constexpr int   kPanelDockRight       = 1;
inline constexpr int   kPanelDockBottom      = 2;
inline constexpr float kMinPanelWidthPct     = 0.25f;
inline constexpr float kMaxPanelWidthPct     = 0.65f;
inline constexpr float kDefaultPanelWidthPct = 0.38f;
inline constexpr float kMinPanelBgAlpha      = 0.25f;
inline constexpr float kMaxPanelBgAlpha      = 0.95f;
inline constexpr float kDefaultPanelBgAlpha  = 0.72f;

struct OverlayConfig {
    uint32_t panelHotkeyVk       = kDefaultPanelHotkeyVk;     // VK_F10
    uint32_t panelHotkeyMods     = kMhwOverlayModNone;
    uint32_t cleanShotHotkeyVk   = kDefaultCleanShotHotkeyVk; // VK_SCROLL
    uint32_t cleanShotHotkeyMods = kMhwOverlayModNone;
    uint32_t gamepadToggleMask   = kMhwOvlPadLB | kMhwOvlPadBack; // LB + Back toggles panel (0 = disabled)
    float    hdrWhiteNits        = 0.0f; // 0 = Auto, else 80..1000
    float    uiScale             = 0.0f; // 0 = Auto, else 0.5..2.5
    float    globalOpacity       = 1.0f; // 0.2..1.0
    int      panelDockSide       = kPanelDockLeft;        // 0 = Left, 1 = Right, 2 = Bottom
    float    panelWidthPct       = kDefaultPanelWidthPct; // 0.25..0.65 (width for L/R, height for Bottom)
    float    panelBgAlpha        = kDefaultPanelBgAlpha;  // 0.25..0.95
    bool     panelPinned         = false;                 // Read-only HUD mode when panelOpen == false
};

struct LayerOverride {
    bool  hasVisible = false;
    bool  visible    = true;
    bool  hasOpacity = false;
    float opacity    = 1.0f;
};
using PersistedLayerConfig = LayerOverride;

enum class FocusPane : uint8_t {
    Sidebar = 0,
    Content = 1,
};

enum class FocusTransfer : uint8_t {
    None      = 0,
    ToSidebar = 1,
    ToContent = 2,
};

struct PanelTabItem {
    MhwOverlayTabHandle handle    = MHW_OVERLAY_INVALID_HANDLE;
    std::string         id;
    std::string         ownerMod;
    std::string         label;
    int32_t             sortOrder = 0;
    uint64_t            regOrder  = 0;
    MhwOverlayTabDrawFn onDrawTab = nullptr;
    void*               userData  = nullptr;
};

struct RenderLayerItem {
    MhwOverlayLayerHandle handle           = MHW_OVERLAY_INVALID_HANDLE;
    uint32_t              bucket           = kMhwOverlayBucketHud;
    int32_t               zOrder           = 0;
    uint64_t              regOrder         = 0;
    uint32_t              flags            = 0;
    float                 effectiveOpacity = 1.0f;
    MhwOverlayRenderFn    onRender         = nullptr;
    void*                 userData         = nullptr;
};

struct HubLayerSnapshot {
    MhwOverlayLayerHandle handle      = MHW_OVERLAY_INVALID_HANDLE;
    std::string           id;
    std::string           ownerMod;
    std::string           displayName;
    uint32_t              bucket      = kMhwOverlayBucketHud;
    int32_t               zOrder      = 0;
    uint64_t              regOrder    = 0;
    uint32_t              flags       = 0;
    bool                  visible     = true;
    float                 opacity     = 1.0f;
};

struct HubHotkeySnapshot {
    MhwOverlayHotkeyHandle handle      = MHW_OVERLAY_INVALID_HANDLE;
    std::string            id;
    std::string            ownerMod;
    std::string            displayName;
    uint32_t               vkCode      = 0;
    uint32_t               modifiers   = 0;
    uint32_t               flags       = 0;
    bool                   hasConflict = false;
};

// Format a Win32 VK + MhwOverlayKeyMods bitmask into a human-readable string (e.g. "Ctrl+Shift+F9").
std::string FormatHotkeyText(uint32_t vkCode, uint32_t modifiers);

// Format a MhwOverlayGamepadBtn bitmask into a human-readable string (e.g. "LB+Back").
std::string FormatGamepadMaskText(uint32_t padMask);

// Parse a Win32 VK token from INI (supports hex "0x2D", decimal "45", or names like "Insert"/"ScrollLock"/"F9").
bool ParseVkCodeToken(const std::string& token, uint32_t& outVk);

class OverlayState {
public:
    OverlayState();

    // ---- Readiness & Zero-Idle Fast Path ----
    void SetReady(bool ready);
    bool IsReady() const;
    bool HasActiveRenderWork() const;

    // ---- Unified Panel Vertical Sidebar Tabs ----
    MhwOverlayTabHandle       RegisterTab(const MhwOverlayTabDesc* desc);
    void                      UnregisterTab(MhwOverlayTabHandle tab);
    void                      SetActiveTab(MhwOverlayTabHandle tab); // 0 = built-in Overlay tab
    MhwOverlayTabHandle       GetActiveTab() const;
    void                      SelectNextTab();
    void                      SelectPrevTab();
    std::vector<PanelTabItem> CollectPanelTabs() const;

    // ---- Always-On 2D Layers (Background / Hud) ----
    MhwOverlayLayerHandle         RegisterLayer(const MhwOverlayLayerDesc* desc);
    void                          UnregisterLayer(MhwOverlayLayerHandle layer);
    void                          SetLayerVisible(MhwOverlayLayerHandle layer, bool visible);
    bool                          IsLayerVisible(MhwOverlayLayerHandle layer) const;
    void                          SetLayerOpacity(MhwOverlayLayerHandle layer, float opacity);
    float                         GetLayerOpacity(MhwOverlayLayerHandle layer) const;
    void                          HideAllLayers();
    void                          ResetLayersToDefaults();
    std::vector<RenderLayerItem>  CollectRenderLayers() const;
    std::vector<HubLayerSnapshot> CollectHubLayers() const;

    // ---- Panel, Two-Pane Focus & Clean Screenshot Modes ----
    void          SetPanelOpen(bool open);
    bool          IsPanelOpen() const;
    FocusPane     GetFocusPane() const;
    void          SetFocusPane(FocusPane pane, bool requestImGuiFocus = true);
    FocusTransfer ConsumeFocusTransfer();
    void          EnterContentPane();
    // Handle Esc / Gamepad B when no widget is active and no popup is open.
    // On Content: returns focus cleanly to Sidebar (returns false = panel stays open).
    // On Sidebar: closes interactive panel focus (returns true = panel closed).
    bool          HandleBackOrEscape();
    void          SetCleanScreenshotMode(bool enabled);
    bool          IsCleanScreenshotMode() const;

    // ---- Global Config & INI Persistence ----
    OverlayConfig GetConfig() const;
    void          SetConfig(const OverlayConfig& cfg);
    void          SetHdrWhiteNits(float nits);
    void          SetUiScale(float scale);
    void          SetGlobalOpacity(float opacity);
    void          SetPanelHotkey(uint32_t vkCode, uint32_t mods);
    void          SetCleanShotHotkey(uint32_t vkCode, uint32_t mods);
    void          SetGamepadToggleMask(uint32_t padMask);
    void          SetPanelDockSide(int dockSide);
    void          SetPanelWidthPct(float widthPct);
    void          SetPanelBgAlpha(float bgAlpha);
    void          SetPanelPinned(bool pinned);
    bool          IsPanelPinned() const;

    void        SetIniPath(const std::string& path);
    std::string GetIniPath() const;
    bool        LoadIni(const std::string& path);
    bool        SaveIni(const std::string& path);
    bool        SaveConfigNow();
    bool        LoadIniFromString(const std::string& content);
    std::string SaveIniToString();

    // ---- Capture Arbitration (Keyboard + Gamepad + External Coexistence) ----
    void SetImGuiWantTextInput(bool wantTextInput);
    void NotifyExternalCapture(const char* sourceTag, bool captureKeyboard, bool captureGamepad);

    bool IsCapturingKeyboard() const;
    bool IsCapturingGamepad() const;
    bool IsOverlayCapturingKeyboard() const;
    bool IsOverlayCapturingGamepad() const;
    bool HasExternalCapture() const;
    bool IsImGuiWantTextInput() const;

    // ---- Hotkey Registry ----
    MhwOverlayHotkeyHandle         RegisterHotkey(const MhwOverlayHotkeyDesc* desc);
    void                           UnregisterHotkey(MhwOverlayHotkeyHandle handle);
    bool                           UpdateHotkeyBinding(MhwOverlayHotkeyHandle handle, uint32_t vkCode, uint32_t modifiers);
    uint32_t                       ConsumeHotkeyTriggers(MhwOverlayHotkeyHandle handle);
    bool                           HasHotkeyConflict(MhwOverlayHotkeyHandle handle) const;
    bool                           HasAnyHotkeyConflict() const;
    std::vector<HubHotkeySnapshot> CollectHubHotkeys() const;

    // Process a key-down event (from RenderingThread after draining Win32 POD queue, or offline tests).
    // Returns true if the key should be consumed (not passed through to the game).
    bool ProcessKeyDown(uint32_t vkCode, uint32_t modifiers, bool isRepeat, bool typingActive);

    // Process gamepad edges for panel toggle (LB+Back) and tab switching (LB/RB when panel open).
    // Returns true if the toggle combo fired this frame.
    bool ProcessGamepadEdges(const GamepadState& pad, bool typingActive);

    // ---- Display Info, Frame Input & IME Caret ----
    void               UpdateDisplaySnapshot(const DisplaySnapshot& snap);
    void               GetDisplayInfo(MhwOverlayDisplayInfo* outInfo) const;
    DisplaySnapshot    GetDisplaySnapshot() const;

    void               UpdateFrameInput(const FrameInputSnapshot& snap);
    FrameInputSnapshot GetFrameInput() const;

    void SetImeCaretPos(float clientX, float clientY, float lineHeightPx);
    bool ConsumeImeCaretState(ImeCaretState& outState);

    // ---- Offline Testing Support ----
    void ResetForTests();

private:
    struct TabSlot {
        bool                alive      = false;
        uint32_t            generation = 1;
        uint64_t            regOrder   = 0;
        std::string         id;
        std::string         ownerMod;
        std::string         label;
        int32_t             sortOrder  = 0;
        MhwOverlayTabDrawFn onDrawTab  = nullptr;
        void*               userData   = nullptr;
    };

    struct LayerSlot {
        bool               alive       = false;
        uint32_t           generation  = 1;
        uint64_t           regOrder    = 0;
        std::string        id;
        std::string        ownerMod;
        std::string        displayName;
        uint32_t           bucket      = kMhwOverlayBucketHud;
        int32_t            zOrder      = 0;
        uint32_t           flags       = 0;
        bool               visible     = true;
        float              opacity     = 1.0f;
        MhwOverlayRenderFn onRender    = nullptr;
        void*              userData    = nullptr;
    };

    struct HotkeySlot {
        bool                  alive       = false;
        uint32_t              generation  = 1;
        std::string           id;
        std::string           ownerMod;
        std::string           displayName;
        uint32_t              vkCode      = 0;
        uint32_t              modifiers   = 0;
        uint32_t              flags       = 0;
        MhwOverlayHotkeyFn    onTrigger   = nullptr;
        void*                 userData    = nullptr;
        std::atomic<uint32_t> pendingCount{0};
    };

    struct ExternalCaptureEntry {
        bool captureKeyboard = false;
        bool captureGamepad  = false;
    };

    static uint64_t MakeHandle(uint32_t slotIndex, uint32_t generation);
    static uint32_t HandleSlot(uint64_t handle);
    static uint32_t HandleGen(uint64_t handle);

    void RecomputeActiveWorkLocked();
    bool HasHotkeyConflictLocked(uint32_t slotIdx, uint32_t vkCode, uint32_t mods) const;
    void SyncLiveLayersToPersistedLocked();
    bool HasExternalCaptureLocked() const;
    std::vector<MhwOverlayTabHandle> CollectOrderedTabHandlesLocked() const;
    void StepActiveTabLocked(int delta);

    mutable std::mutex mutex_;

    std::atomic<bool> ready_{false};
    std::atomic<bool> hasActiveRenderWork_{false};

    // Unified panel tabs (1-based indexing in handles; slot 0 unused sentinel; activeTab_ == 0 -> built-in Overlay)
    std::vector<TabSlot> tabs_;
    std::vector<uint32_t> freeTabSlots_;
    MhwOverlayTabHandle   activeTab_ = MHW_OVERLAY_INVALID_HANDLE;
    bool                  userPickedTab_ = false;
    uint64_t              nextTabRegOrder_ = 1;

    // 2D Layers (1-based indexing in handles; slot 0 unused sentinel)
    std::vector<LayerSlot> layers_;
    std::vector<uint32_t>  freeLayerSlots_;
    uint64_t               nextLayerRegOrder_ = 1;

    // Capture & external coexistence
    bool imguiWantText_ = false;
    std::unordered_map<std::string, ExternalCaptureEntry> externalCaptures_;

    // Hotkeys (1-based indexing; deque guarantees stable element addresses for atomic<uint32_t>)
    std::deque<HotkeySlot> hotkeys_;
    std::vector<uint32_t>  freeHotkeySlots_;

    // Modes & Config
    bool          panelOpen_            = false;
    FocusPane     focusPane_            = FocusPane::Sidebar;
    FocusTransfer pendingFocusTransfer_ = FocusTransfer::None;
    bool          cleanScreenshotMode_  = false;
    OverlayConfig config_{};
    std::string   iniPath_ = "nativePC\\plugins\\mhw_overlay.ini";
    std::unordered_map<std::string, LayerOverride> persistedLayers_;

    // Display, Input & IME
    DisplaySnapshot    display_{};
    FrameInputSnapshot frameInput_{};
    ImeCaretState      imeCaret_{};
};

OverlayState& GetOverlayState();

} // namespace mhw_overlay
