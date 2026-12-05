// ============================================================================
//  test_overlay_offline.cpp -- Offline Unit Test Suite for mhw_overlay.dll
//
//  Covers all 7 test groups:
//    1. Pure-C API validation (MhwOverlay_ValidateApi / TryAcquireFromProc)
//    2. Unified panel tabs + 2D layer registry (2-bucket sort, generation handles,
//       CleanScreenshot filtering, opacity clamping, zero-idle fast path)
//    3. Keyboard + Gamepad + External capture coexistence & gamepad edge nav
//    4. Hotkey conflict detection, atomic ConsumeHotkeyTriggers drain, typing gate
//    5. INI persistence round-trip (string + temp file)
//    6. Thread-safe RGBA8 texture staging queue & custom row-stride unpacking
//    7. MHW_TEXT_BIN byte-exact prologue/tail verification for 0x023AA290 &
//       0x022E74F0 + 0 collisions against all 81 mhw_tas_boot + 31 rng_tas hooks
// ============================================================================

#include "../include/mhw_overlay_api.h"
#include "../src/overlay_addresses.h"
#include "../src/overlay_backend.h"
#include "../src/overlay_state.h"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

namespace {

int g_failed = 0;
int g_passed = 0;

#define CHECK(expr)                                                               \
    do {                                                                          \
        if (!(expr)) {                                                            \
            std::fprintf(stderr, "  [FAIL] %s:%d: %s\n", __FILE__, __LINE__, #expr); \
            ++g_failed;                                                           \
            return;                                                               \
        }                                                                         \
    } while (0)

#define RUN_TEST(fn)                                                              \
    do {                                                                          \
        const int before = g_failed;                                              \
        fn();                                                                     \
        if (g_failed == before) {                                                 \
            ++g_passed;                                                           \
            std::printf("  [PASS] %s\n", #fn);                                    \
        }                                                                         \
    } while (0)

void MHW_OVERLAY_CALL DummyRender(const MhwOverlayFrameCtx*, void*) {}
void MHW_OVERLAY_CALL DummyTabDraw(const MhwOverlayTabCtx*, void*) {}

bool MHW_OVERLAY_CALL StubReady() { return true; }
void MHW_OVERLAY_CALL StubDisplay(MhwOverlayDisplayInfo* out) {
    if (out) {
        std::memset(out, 0, sizeof(*out));
        out->structSize = static_cast<uint32_t>(sizeof(MhwOverlayDisplayInfo));
    }
}

// ---- Test Group 1: API Validation ----
void Test1_ApiValidation() {
    MhwOverlayLayerApi layers{};
    layers.structSize = static_cast<uint32_t>(sizeof(MhwOverlayLayerApi));
    MhwOverlayUiApi ui{};
    ui.structSize = static_cast<uint32_t>(sizeof(MhwOverlayUiApi));
    MhwOverlayDrawApi draw{};
    draw.structSize = static_cast<uint32_t>(sizeof(MhwOverlayDrawApi));
    MhwOverlayTexApi tex{};
    tex.structSize = static_cast<uint32_t>(sizeof(MhwOverlayTexApi));
    MhwOverlayInputApi input{};
    input.structSize = static_cast<uint32_t>(sizeof(MhwOverlayInputApi));

    MhwOverlayApi root{};
    root.magic        = MHW_OVERLAY_MAGIC;
    root.abiVersion   = MHW_OVERLAY_API_VERSION;
    root.structSize   = static_cast<uint32_t>(sizeof(MhwOverlayApi));
    root.runtimeBuild = MHW_OVERLAY_RUNTIME_BUILD;
    root.layers       = &layers;
    root.ui           = &ui;
    root.draw         = &draw;
    root.tex          = &tex;
    root.input        = &input;
    root.IsReady      = &StubReady;
    root.GetDisplayInfo = &StubDisplay;

    CHECK(MhwOverlay_ValidateApi(&root));
    CHECK(!MhwOverlay_ValidateApi(nullptr));

    MhwOverlayApi bad = root;
    bad.magic = 0x12345678U;
    CHECK(!MhwOverlay_ValidateApi(&bad));

    bad = root;
    bad.abiVersion = 2U;
    CHECK(!MhwOverlay_ValidateApi(&bad));

    bad = root;
    bad.structSize = static_cast<uint32_t>(sizeof(MhwOverlayApi) - 8U);
    CHECK(!MhwOverlay_ValidateApi(&bad));

    // Forward-compatible larger struct sizes must succeed.
    bad = root;
    bad.structSize = static_cast<uint32_t>(sizeof(MhwOverlayApi) + 32U);
    MhwOverlayUiApi biggerUi = ui;
    biggerUi.structSize = static_cast<uint32_t>(sizeof(MhwOverlayUiApi) + 16U);
    bad.ui = &biggerUi;
    CHECK(MhwOverlay_ValidateApi(&bad));

    // Truncated sub-table must fail.
    MhwOverlayDrawApi smallDraw = draw;
    smallDraw.structSize = static_cast<uint32_t>(sizeof(MhwOverlayDrawApi) - 8U);
    bad = root;
    bad.draw = &smallDraw;
    CHECK(!MhwOverlay_ValidateApi(&bad));

    // Missing function pointer must fail.
    bad = root;
    bad.IsReady = nullptr;
    CHECK(!MhwOverlay_ValidateApi(&bad));
    bad = root;
    bad.GetDisplayInfo = nullptr;
    CHECK(!MhwOverlay_ValidateApi(&bad));

    // Real tables wired from overlay_state & overlay_api_tex must have valid structSize.
    CHECK(mhw_overlay::GetLayerApiTable()->structSize == sizeof(MhwOverlayLayerApi));
    CHECK(mhw_overlay::GetLayerApiTable()->FocusTabContent != nullptr);
    CHECK(mhw_overlay::GetInputApiTable()->structSize == sizeof(MhwOverlayInputApi));
    CHECK(mhw_overlay::GetTexApiTable()->structSize == sizeof(MhwOverlayTexApi));

    // Append-only v1 extension layout & version compatibility checks (build 2 BeginHudWidget + build 3 FocusTabContent).
    static_assert(MHW_OVERLAY_API_VERSION == 1U, "ABI version must remain 1 for append-only extension");
    static_assert(MHW_OVERLAY_RUNTIME_BUILD == 3U, "Runtime build must be 3 for FocusTabContent");
    static_assert(offsetof(MhwOverlayLayerApi, FocusTabContent) ==
                      offsetof(MhwOverlayLayerApi, SaveConfigNow) + sizeof(void*),
                  "FocusTabContent must immediately follow SaveConfigNow");
    static_assert(offsetof(MhwOverlayLayerApi, FocusTabContent) + sizeof(void*) == sizeof(MhwOverlayLayerApi),
                  "FocusTabContent must be at the very end of MhwOverlayLayerApi");
    static_assert(offsetof(MhwOverlayUiApi, BeginHudWidget) ==
                      offsetof(MhwOverlayUiApi, PopFontScale) + sizeof(void*),
                  "BeginHudWidget must immediately follow PopFontScale");
    static_assert(offsetof(MhwOverlayUiApi, EndHudWidget) ==
                      offsetof(MhwOverlayUiApi, BeginHudWidget) + sizeof(void*),
                  "EndHudWidget must immediately follow BeginHudWidget");
    static_assert(offsetof(MhwOverlayUiApi, EndHudWidget) + sizeof(void*) == sizeof(MhwOverlayUiApi),
                  "EndHudWidget must be at the very end of MhwOverlayUiApi");
    static_assert((MHW_OVL_HUD_NONE | MHW_OVL_HUD_NO_BACKGROUND | MHW_OVL_HUD_NO_BORDER | MHW_OVL_HUD_COMPACT_PADDING) == 7U,
                  "MhwOverlayHudFlags bitmask values mismatch");

    // Backward-compatible build-1/2 tables validate cleanly while MhwOverlay_HasFocusTabContent reports false.
    MhwOverlayLayerApi oldLayers = layers;
    oldLayers.structSize = static_cast<uint32_t>(offsetof(MhwOverlayLayerApi, FocusTabContent));
    MhwOverlayUiApi oldUi = ui;
    oldUi.structSize = static_cast<uint32_t>(offsetof(MhwOverlayUiApi, BeginHudWidget));
    MhwOverlayApi oldRoot = root;
    oldRoot.runtimeBuild = 2U;
    oldRoot.layers = &oldLayers;
    oldRoot.ui = &oldUi;
    CHECK(MhwOverlay_ValidateApi(&oldRoot));
    CHECK(!MhwOverlay_HasFocusTabContent(&oldRoot));

    // Sub-base-v1 truncated LayerApi / UiApi must fail.
    oldLayers.structSize = static_cast<uint32_t>(offsetof(MhwOverlayLayerApi, FocusTabContent) - sizeof(void*));
    CHECK(!MhwOverlay_ValidateApi(&oldRoot));
    oldLayers.structSize = static_cast<uint32_t>(offsetof(MhwOverlayLayerApi, FocusTabContent));
    oldUi.structSize = static_cast<uint32_t>(offsetof(MhwOverlayUiApi, BeginHudWidget) - sizeof(void*));
    CHECK(!MhwOverlay_ValidateApi(&oldRoot));

    // Real build-3 LayerApi passes MhwOverlay_HasFocusTabContent.
    MhwOverlayApi realRoot = root;
    realRoot.layers = mhw_overlay::GetLayerApiTable();
    CHECK(MhwOverlay_ValidateApi(&realRoot));
    CHECK(MhwOverlay_HasFocusTabContent(&realRoot));
}

// ---- Test Group 2: Tabs & 2D Layer Registry ----
void Test2_TabsAndLayerRegistry() {
    auto& state = mhw_overlay::GetOverlayState();
    state.ResetForTests();

    CHECK(!state.HasActiveRenderWork());

    // Register 3 unified panel tabs out-of-order and verify deterministic (sortOrder, regOrder) sort.
    MhwOverlayTabDesc td1{};
    td1.structSize = sizeof(td1);
    td1.id = "mod.b"; td1.ownerMod = "modB"; td1.label = "TabB"; td1.sortOrder = 20; td1.onDrawTab = &DummyTabDraw;
    MhwOverlayTabDesc td2{};
    td2.structSize = sizeof(td2);
    td2.id = "mod.a1"; td2.ownerMod = "modA"; td2.label = "TabA1"; td2.sortOrder = 10; td2.onDrawTab = &DummyTabDraw;
    MhwOverlayTabDesc td3{};
    td3.structSize = sizeof(td3);
    td3.id = "mod.a2"; td3.ownerMod = "modA"; td3.label = "TabA2"; td3.sortOrder = 10; td3.onDrawTab = &DummyTabDraw;

    const auto hTabB  = state.RegisterTab(&td1); // sortOrder=20 (registered first)
    CHECK(state.GetActiveTab() == hTabB);        // Auto-selected while only tab
    const auto hTabA1 = state.RegisterTab(&td2); // sortOrder=10 (lower sortOrder!)
    CHECK(state.GetActiveTab() == hTabA1);       // Auto-selected lowest sortOrder!
    const auto hTabA2 = state.RegisterTab(&td3); // sortOrder=10 (higher regOrder)
    CHECK(state.GetActiveTab() == hTabA1);       // Tie-break keeps lower regOrder!
    CHECK(hTabB != MHW_OVERLAY_INVALID_HANDLE);
    CHECK(hTabA1 != MHW_OVERLAY_INVALID_HANDLE);
    CHECK(hTabA2 != MHW_OVERLAY_INVALID_HANDLE);

    auto tabs = state.CollectPanelTabs();
    CHECK(tabs.size() == 3U);
    CHECK(tabs[0].handle == hTabA1);
    CHECK(tabs[1].handle == hTabA2);
    CHECK(tabs[2].handle == hTabB);

    // Explicit SetActiveTab locks user choice so later lower-sortOrder registrations do NOT hijack it.
    state.SetActiveTab(hTabB);
    CHECK(state.GetActiveTab() == hTabB);
    MhwOverlayTabDesc tdLow{};
    tdLow.structSize = sizeof(tdLow);
    tdLow.id = "mod.first"; tdLow.ownerMod = "modFirst"; tdLow.label = "First"; tdLow.sortOrder = 1; tdLow.onDrawTab = &DummyTabDraw;
    const auto hTabLow = state.RegisterTab(&tdLow);
    CHECK(hTabLow != MHW_OVERLAY_INVALID_HANDLE);
    CHECK(state.GetActiveTab() == hTabB); // Preserved user pick!
    state.UnregisterTab(hTabLow);

    // Unregistering active tab resets active tab safely and bumps generation on slot reuse.
    state.SetActiveTab(hTabA1);
    CHECK(state.GetActiveTab() == hTabA1);
    state.UnregisterTab(hTabA1);
    CHECK(state.GetActiveTab() != hTabA1);
    const auto hTabNew = state.RegisterTab(&td2);
    CHECK(hTabNew != MHW_OVERLAY_INVALID_HANDLE);
    CHECK(hTabNew != hTabA1); // Generation bumped!
    // Stale handle must be ignored.
    state.SetActiveTab(hTabA1);
    CHECK(state.GetActiveTab() != hTabA1);

    // 2D layer deterministic (bucket, zOrder, regOrder) sorting across Background & Hud.
    MhwOverlayLayerDesc ld{};
    ld.structSize = sizeof(ld);
    ld.onRender = &DummyRender;
    ld.flags = kMhwOverlayLayerFlagVisibleByDefault | kMhwOverlayLayerFlagHideInCleanShot | kMhwOverlayLayerFlagAllowOpacity;

    ld.id = "hud.high"; ld.ownerMod = "m"; ld.displayName = "H1"; ld.bucket = kMhwOverlayBucketHud; ld.zOrder = 5;
    const auto hHudHigh = state.RegisterLayer(&ld);

    ld.id = "bg.low"; ld.displayName = "B0"; ld.bucket = kMhwOverlayBucketBackground; ld.zOrder = -2;
    const auto hBgLow = state.RegisterLayer(&ld);

    ld.id = "hud.zero1"; ld.displayName = "H0a"; ld.bucket = kMhwOverlayBucketHud; ld.zOrder = 0;
    const auto hHudZero1 = state.RegisterLayer(&ld);

    ld.id = "hud.zero2"; ld.displayName = "H0b"; ld.bucket = kMhwOverlayBucketHud; ld.zOrder = 0;
    ld.flags = kMhwOverlayLayerFlagVisibleByDefault | kMhwOverlayLayerFlagAllowOpacity; // NOT hidden in CleanShot
    const auto hHudKeep = state.RegisterLayer(&ld);

    CHECK(state.HasActiveRenderWork());

    auto sorted = state.CollectRenderLayers();
    CHECK(sorted.size() == 4U);
    CHECK(sorted[0].handle == hBgLow);
    CHECK(sorted[1].handle == hHudZero1);
    CHECK(sorted[2].handle == hHudKeep);
    CHECK(sorted[3].handle == hHudHigh);

    // CleanScreenshot hides layers with HideInCleanShot while keeping opt-out layers.
    state.SetCleanScreenshotMode(true);
    auto clean = state.CollectRenderLayers();
    CHECK(clean.size() == 1U);
    CHECK(clean[0].handle == hHudKeep);
    state.SetCleanScreenshotMode(false);

    // Opacity clamping & global opacity multiplication.
    state.SetLayerOpacity(hHudHigh, 2.5f);
    CHECK(std::fabs(state.GetLayerOpacity(hHudHigh) - 1.0f) < 1e-4f);
    state.SetLayerOpacity(hHudHigh, -1.0f);
    CHECK(state.GetLayerOpacity(hHudHigh) >= 0.0f && state.GetLayerOpacity(hHudHigh) <= 0.25f);
    state.SetLayerOpacity(hHudHigh, 0.5f);
    state.SetGlobalOpacity(0.5f);
    sorted = state.CollectRenderLayers();
    CHECK(std::fabs(sorted[3].effectiveOpacity - 0.25f) < 1e-3f);

    // Generation-handle stale safety on layers.
    state.UnregisterLayer(hBgLow);
    CHECK(!state.IsLayerVisible(hBgLow));
    state.SetLayerVisible(hBgLow, true);
    CHECK(!state.IsLayerVisible(hBgLow));
    ld.id = "bg.reused"; ld.bucket = kMhwOverlayBucketBackground;
    const auto hBgReused = state.RegisterLayer(&ld);
    CHECK(hBgReused != hBgLow);
    CHECK(state.IsLayerVisible(hBgReused));
    CHECK(!state.IsLayerVisible(hBgLow));

    // Default-hidden (flags == 0) layer behavior + HideAllLayers / ResetLayersToDefaults.
    state.ResetForTests();
    MhwOverlayLayerDesc lDefVis{};
    lDefVis.structSize = sizeof(lDefVis);
    lDefVis.id = "hud.defvis"; lDefVis.ownerMod = "modA"; lDefVis.displayName = "DefVis";
    lDefVis.bucket = kMhwOverlayBucketHud;
    lDefVis.flags = kMhwOverlayLayerFlagVisibleByDefault | kMhwOverlayLayerFlagAllowOpacity;
    lDefVis.onRender = &DummyRender;

    MhwOverlayLayerDesc lDefHidden{};
    lDefHidden.structSize = sizeof(lDefHidden);
    lDefHidden.id = "hud.defhid"; lDefHidden.ownerMod = "modB"; lDefHidden.displayName = "DefHid";
    lDefHidden.bucket = kMhwOverlayBucketHud;
    lDefHidden.flags = kMhwOverlayLayerFlagNone; // flags == 0 -> hidden by default!
    lDefHidden.onRender = &DummyRender;

    const auto hDefHidden = state.RegisterLayer(&lDefHidden);
    CHECK(hDefHidden != MHW_OVERLAY_INVALID_HANDLE);
    CHECK(!state.IsLayerVisible(hDefHidden));
    CHECK(!state.HasActiveRenderWork()); // Hidden-by-default layer causes zero render work!

    const auto hDefVis = state.RegisterLayer(&lDefVis);
    CHECK(state.IsLayerVisible(hDefVis));
    CHECK(state.HasActiveRenderWork());

    // Show hidden layer & change opacity, then HideAllLayers() hides everything cleanly.
    state.SetLayerVisible(hDefHidden, true);
    state.SetLayerOpacity(hDefVis, 0.45f);
    CHECK(state.IsLayerVisible(hDefHidden));
    state.HideAllLayers();
    CHECK(!state.IsLayerVisible(hDefVis));
    CHECK(!state.IsLayerVisible(hDefHidden));
    CHECK(!state.HasActiveRenderWork());

    // ResetLayersToDefaults() restores VisibleByDefault state and 1.0 opacity.
    state.ResetLayersToDefaults();
    CHECK(state.IsLayerVisible(hDefVis));
    CHECK(!state.IsLayerVisible(hDefHidden));
    CHECK(std::fabs(state.GetLayerOpacity(hDefVis) - 1.0f) < 1e-4f);
    CHECK(state.HasActiveRenderWork());
}

// ---- Test Group 3: Keyboard + Gamepad + External Capture Coexistence ----
void Test3_CaptureAndGamepadNav() {
    auto& state = mhw_overlay::GetOverlayState();
    state.ResetForTests();

    CHECK(!state.IsCapturingKeyboard());
    CHECK(!state.IsCapturingGamepad());
    CHECK(!state.IsOverlayCapturingKeyboard());
    CHECK(!state.IsOverlayCapturingGamepad());

    // Opening unified panel captures keyboard & gamepad for navigation.
    state.SetPanelOpen(true);
    CHECK(state.IsOverlayCapturingKeyboard());
    CHECK(state.IsOverlayCapturingGamepad());
    CHECK(state.IsCapturingKeyboard());
    CHECK(state.IsCapturingGamepad());

    // CleanScreenshot releases overlay capture cleanly.
    state.SetCleanScreenshotMode(true);
    CHECK(!state.IsOverlayCapturingKeyboard());
    CHECK(!state.IsOverlayCapturingGamepad());
    state.SetCleanScreenshotMode(false);
    state.SetPanelOpen(false);
    CHECK(!state.IsCapturingKeyboard());

    // External capture (e.g. mhw_rng console) reports IsCapturingKeyboard() == true
    // while keeping IsOverlayCapturingKeyboard() == false and suppressing overlay hotkeys!
    state.NotifyExternalCapture("mhw_rng", true, false);
    CHECK(state.IsCapturingKeyboard());
    CHECK(!state.IsOverlayCapturingKeyboard());
    CHECK(state.HasExternalCapture());

    // Pressing F10 (default panel hotkey) while external console is active must NOT open overlay panel.
    CHECK(!state.ProcessKeyDown(mhw_overlay::kDefaultPanelHotkeyVk, kMhwOverlayModNone, false, false));
    CHECK(!state.IsPanelOpen());

    state.NotifyExternalCapture("mhw_rng", false, false);
    CHECK(!state.IsCapturingKeyboard());
    CHECK(!state.HasExternalCapture());

    // CRITICAL CAPTURE INVARIANT: Pinned Read-Only mode renders without EVER capturing keyboard/gamepad!
    state.SetPanelPinned(true);
    CHECK(state.IsPanelPinned());
    CHECK(!state.IsPanelOpen());
    CHECK(state.HasActiveRenderWork()); // Pinned drawer stays rendered even when panelOpen == false
    state.SetImGuiWantTextInput(true);
    CHECK(!state.IsOverlayCapturingKeyboard());
    CHECK(!state.IsOverlayCapturingGamepad());
    CHECK(!state.IsCapturingKeyboard());
    CHECK(!state.IsCapturingGamepad());
    CHECK(!state.IsImGuiWantTextInput());
    state.SetImGuiWantTextInput(false);

    // F10 opens/focuses pinned panel -> capture turns ON; F10 again closes focus -> returns to Pinned Read-Only with capture OFF.
    CHECK(state.ProcessKeyDown(0x79U, kMhwOverlayModNone, false, false));
    CHECK(state.IsPanelOpen());
    CHECK(state.IsOverlayCapturingKeyboard());
    CHECK(state.IsOverlayCapturingGamepad());
    CHECK(state.ProcessKeyDown(0x79U, kMhwOverlayModNone, false, false));
    CHECK(!state.IsPanelOpen());
    CHECK(state.IsPanelPinned());
    CHECK(state.HasActiveRenderWork());
    CHECK(!state.IsOverlayCapturingKeyboard());
    CHECK(!state.IsOverlayCapturingGamepad());
    CHECK(!state.IsCapturingKeyboard());
    CHECK(!state.IsCapturingGamepad());

    // CleanScreenshot (ScrollLock) hides BOTH open and pinned panels while preserving panelPinned setting.
    CHECK(state.ProcessKeyDown(0x91U, kMhwOverlayModNone, false, false));
    CHECK(state.IsCleanScreenshotMode());
    CHECK(!state.IsPanelOpen());
    CHECK(state.IsPanelPinned());
    CHECK(!state.HasActiveRenderWork());
    CHECK(!state.IsOverlayCapturingKeyboard());
    CHECK(!state.IsOverlayCapturingGamepad());
    CHECK(state.ProcessKeyDown(0x91U, kMhwOverlayModNone, false, false));
    CHECK(!state.IsCleanScreenshotMode());
    CHECK(state.HasActiveRenderWork());
    CHECK(!state.IsOverlayCapturingKeyboard());
    CHECK(!state.IsOverlayCapturingGamepad());

    // Register 2 mod tabs + verify LB/RB and Ctrl+Tab do NOT switch tabs while merely pinned,
    // while LB+Back toggles panel focus and LB/RB cycles tabs when focused (including Overlay tab 0).
    MhwOverlayTabDesc td{};
    td.structSize = sizeof(td);
    td.id = "t1"; td.label = "T1"; td.sortOrder = 1; td.onDrawTab = &DummyTabDraw;
    const auto h1 = state.RegisterTab(&td);
    td.id = "t2"; td.label = "T2"; td.sortOrder = 2;
    const auto h2 = state.RegisterTab(&td);

    state.SetActiveTab(h1);
    mhw_overlay::GamepadState pad{};
    pad.connected = true;
    pad.buttons = kMhwOvlPadRB;
    pad.buttonsPressed = kMhwOvlPadRB;
    CHECK(!state.ProcessGamepadEdges(pad, false));
    CHECK(state.GetActiveTab() == h1); // Ignored while pinned & unfocused!
    CHECK(!state.ProcessKeyDown(0x09U, kMhwOverlayModCtrl, false, false));
    CHECK(state.GetActiveTab() == h1); // Ctrl+Tab ignored while pinned & unfocused!

    pad.buttons = kMhwOvlPadLB | kMhwOvlPadBack;
    pad.buttonsPressed = kMhwOvlPadBack;
    CHECK(state.ProcessGamepadEdges(pad, false));
    CHECK(state.IsPanelOpen());
    CHECK(state.IsOverlayCapturingKeyboard());
    CHECK(state.IsOverlayCapturingGamepad());

    state.SetActiveTab(h1);
    pad.buttons = kMhwOvlPadRB;
    pad.buttonsPressed = kMhwOvlPadRB;
    state.ProcessGamepadEdges(pad, false);
    CHECK(state.GetActiveTab() == h2);

    // Next RB wraps to built-in Overlay tab (handle 0).
    state.ProcessGamepadEdges(pad, false);
    CHECK(state.GetActiveTab() == MHW_OVERLAY_INVALID_HANDLE);

    // LB goes back to h2.
    pad.buttons = kMhwOvlPadLB;
    pad.buttonsPressed = kMhwOvlPadLB;
    state.ProcessGamepadEdges(pad, false);
    CHECK(state.GetActiveTab() == h2);

    // Unpinning & closing panel returns to zero-idle fast path.
    state.SetPanelOpen(false);
    state.SetPanelPinned(false);
    CHECK(!state.HasActiveRenderWork());

    // Two-pane focus state machine transitions (Sidebar <-> Content, Esc/B, LB/RB, Ctrl+Tab, F10).
    CHECK(state.ProcessKeyDown(0x79U, kMhwOverlayModNone, false, false)); // F10 opens on Sidebar
    CHECK(state.IsPanelOpen());
    CHECK(state.GetFocusPane() == mhw_overlay::FocusPane::Sidebar);
    CHECK(state.ConsumeFocusTransfer() == mhw_overlay::FocusTransfer::ToSidebar);
    CHECK(state.ConsumeFocusTransfer() == mhw_overlay::FocusTransfer::None);

    // Entering Content pane transfers focus cleanly to Content.
    state.EnterContentPane();
    CHECK(state.GetFocusPane() == mhw_overlay::FocusPane::Content);
    CHECK(state.ConsumeFocusTransfer() == mhw_overlay::FocusTransfer::ToContent);

    // Esc / Gamepad B from Content returns cleanly to Sidebar without closing panel!
    CHECK(!state.HandleBackOrEscape());
    CHECK(state.IsPanelOpen());
    CHECK(state.GetFocusPane() == mhw_overlay::FocusPane::Sidebar);
    CHECK(state.ConsumeFocusTransfer() == mhw_overlay::FocusTransfer::ToSidebar);

    // LB / RB or Ctrl+Tab from Sidebar switches tab AND moves focus cleanly into Content!
    CHECK(state.ProcessKeyDown(0x09U, kMhwOverlayModCtrl, false, false));
    CHECK(state.GetFocusPane() == mhw_overlay::FocusPane::Content);
    CHECK(state.ConsumeFocusTransfer() == mhw_overlay::FocusTransfer::ToContent);

    // F10 closes panel immediately even from Content pane!
    CHECK(state.ProcessKeyDown(0x79U, kMhwOverlayModNone, false, false));
    CHECK(!state.IsPanelOpen());

    // Reopen on Sidebar -> Esc / Gamepad B on Sidebar closes panel focus!
    state.SetPanelOpen(true);
    CHECK(state.GetFocusPane() == mhw_overlay::FocusPane::Sidebar);
    CHECK(state.HandleBackOrEscape());
    CHECK(!state.IsPanelOpen());

    // C ABI FocusTabContent() sequence:
    //  1) While panel is closed, FocusTabContent() is a safe no-op.
    const MhwOverlayLayerApi* layerApi = mhw_overlay::GetLayerApiTable();
    CHECK(layerApi != nullptr && layerApi->FocusTabContent != nullptr);
    layerApi->FocusTabContent();
    CHECK(!state.IsPanelOpen());
    CHECK(state.GetFocusPane() == mhw_overlay::FocusPane::Sidebar);
    CHECK(state.ConsumeFocusTransfer() == mhw_overlay::FocusTransfer::None);

    //  2) SetActiveTab + SetPanelOpen(true) + FocusTabContent() opens panel directly inside Content pane!
    layerApi->SetActiveTab(h2);
    layerApi->SetPanelOpen(true);
    layerApi->FocusTabContent();
    CHECK(state.IsPanelOpen());
    CHECK(state.GetActiveTab() == h2);
    CHECK(state.GetFocusPane() == mhw_overlay::FocusPane::Content);
    CHECK(state.ConsumeFocusTransfer() == mhw_overlay::FocusTransfer::ToContent);
    CHECK(state.ConsumeFocusTransfer() == mhw_overlay::FocusTransfer::None);

    //  3) Repeating the sequence while already open on Sidebar/other tab also jumps directly to Content!
    CHECK(!state.HandleBackOrEscape()); // Content -> Sidebar
    CHECK(state.ConsumeFocusTransfer() == mhw_overlay::FocusTransfer::ToSidebar);
    layerApi->SetActiveTab(h1);
    layerApi->SetPanelOpen(true);
    layerApi->FocusTabContent();
    CHECK(state.IsPanelOpen());
    CHECK(state.GetActiveTab() == h1);
    CHECK(state.GetFocusPane() == mhw_overlay::FocusPane::Content);
    CHECK(state.ConsumeFocusTransfer() == mhw_overlay::FocusTransfer::ToContent);
}

// ---- Test Group 4: Hotkey Conflict Detection & Atomic Drain ----
static int g_hotkeyCallbackHits = 0;
void MHW_OVERLAY_CALL OnTestHotkey(MhwOverlayHotkeyHandle, void* ud) {
    if (ud) *static_cast<int*>(ud) += 1;
    ++g_hotkeyCallbackHits;
}

void Test4_HotkeysAndConflicts() {
    auto& state = mhw_overlay::GetOverlayState();
    state.ResetForTests();
    g_hotkeyCallbackHits = 0;

    int udHits = 0;
    MhwOverlayHotkeyDesc hk1{};
    hk1.structSize = sizeof(hk1);
    hk1.id = "mod.hk1"; hk1.ownerMod = "mod"; hk1.displayName = "Toggle A";
    hk1.vkCode = 0x78U; // VK_F9
    hk1.modifiers = kMhwOverlayModCtrl;
    hk1.flags = kMhwOverlayHotkeyFlagIgnoreWhenTyping | kMhwOverlayHotkeyFlagConsumeKey;
    hk1.onTrigger = &OnTestHotkey;
    hk1.userData = &udHits;

    MhwOverlayHotkeyDesc hk2 = hk1;
    hk2.id = "mod.hk2"; hk2.displayName = "Toggle B"; hk2.onTrigger = nullptr; hk2.userData = nullptr;

    const auto h1 = state.RegisterHotkey(&hk1);
    CHECK(h1 != MHW_OVERLAY_INVALID_HANDLE);
    CHECK(!state.HasHotkeyConflict(h1));
    CHECK(!state.HasAnyHotkeyConflict());

    // Duplicate (vk, mods) triggers conflict on both handles.
    const auto h2 = state.RegisterHotkey(&hk2);
    CHECK(h2 != MHW_OVERLAY_INVALID_HANDLE);
    CHECK(state.HasHotkeyConflict(h1));
    CHECK(state.HasHotkeyConflict(h2));
    CHECK(state.HasAnyHotkeyConflict());

    // Default panel hotkey must be F10 (0x79).
    static_assert(mhw_overlay::kDefaultPanelHotkeyVk == 0x79U, "Default panel hotkey must be VK_F10 (0x79)");
    CHECK(state.GetConfig().panelHotkeyVk == 0x79U);
    CHECK(mhw_overlay::FormatHotkeyText(state.GetConfig().panelHotkeyVk, 0U) == "F10");

    // Rebinding h2 to Ctrl+F10 clears conflicts with Ctrl+F9.
    CHECK(state.UpdateHotkeyBinding(h2, 0x79U, kMhwOverlayModCtrl));
    CHECK(!state.HasHotkeyConflict(h1));
    CHECK(!state.HasHotkeyConflict(h2));
    CHECK(!state.HasAnyHotkeyConflict());

    // Conflict with built-in Panel hotkey (VK_F10 = 0x79, no mods).
    CHECK(state.UpdateHotkeyBinding(h2, 0x79U, kMhwOverlayModNone));
    CHECK(state.HasHotkeyConflict(h2));
    CHECK(state.UpdateHotkeyBinding(h2, 0x7AU, kMhwOverlayModNone)); // F11 clears conflict
    CHECK(!state.HasHotkeyConflict(h2));

    // Typing suppression when IgnoreWhenTyping is set.
    CHECK(!state.ProcessKeyDown(0x78U, kMhwOverlayModCtrl, false, /*typingActive=*/true));
    CHECK(state.ConsumeHotkeyTriggers(h1) == 0U);
    CHECK(udHits == 0);

    // Repeat suppressed without AllowRepeat.
    CHECK(!state.ProcessKeyDown(0x78U, kMhwOverlayModCtrl, /*isRepeat=*/true, false));
    CHECK(state.ConsumeHotkeyTriggers(h1) == 0U);

    // Clean press fires callback, increments pending count, and consumes key.
    CHECK(state.ProcessKeyDown(0x78U, kMhwOverlayModCtrl, false, false));
    CHECK(state.ProcessKeyDown(0x78U, kMhwOverlayModCtrl, false, false));
    CHECK(udHits == 2);
    CHECK(g_hotkeyCallbackHits == 2);
    CHECK(state.ConsumeHotkeyTriggers(h1) == 2U);
    CHECK(state.ConsumeHotkeyTriggers(h1) == 0U); // Atomic drain!

    // Built-in panel (F10) & clean-shot (ScrollLock) hotkeys toggle state cleanly.
    CHECK(!state.IsPanelOpen());
    CHECK(state.ProcessKeyDown(0x79U, kMhwOverlayModNone, false, false));
    CHECK(state.IsPanelOpen());
    CHECK(state.ProcessKeyDown(0x91U, kMhwOverlayModNone, false, false));
    CHECK(state.IsCleanScreenshotMode());

    state.UnregisterHotkey(h1);
    CHECK(state.ConsumeHotkeyTriggers(h1) == 0U);

    // TAS hotkey routing & idle-path dispatch (F6, Alt+F6, Alt+F8, Shift+F5) with ConsumeKey | IgnoreWhenTyping.
    state.ResetForTests();
    CHECK(!state.IsPanelOpen());
    CHECK(!state.HasActiveRenderWork()); // Completely idle (no open panel, no visible HUD layers)

    MhwOverlayTabDesc tasTabDesc{};
    tasTabDesc.structSize = sizeof(tasTabDesc);
    tasTabDesc.id = "mhw_tas"; tasTabDesc.ownerMod = "mhw_tas"; tasTabDesc.label = "TAS";
    tasTabDesc.sortOrder = 5; tasTabDesc.onDrawTab = &DummyTabDraw;
    const auto hTasTab = state.RegisterTab(&tasTabDesc);
    CHECK(hTasTab != MHW_OVERLAY_INVALID_HANDLE);
    CHECK(!state.HasActiveRenderWork()); // Still completely idle!

    struct TasOpenCtx {
        MhwOverlayTabHandle tab;
        int hits;
    } tasCtx{ hTasTab, 0 };

    auto onOpenTasPanel = [](MhwOverlayHotkeyHandle, void* ud) {
        auto* ctx = static_cast<TasOpenCtx*>(ud);
        ++ctx->hits;
        const MhwOverlayLayerApi* layers = mhw_overlay::GetLayerApiTable();
        layers->SetActiveTab(ctx->tab);
        layers->SetPanelOpen(true);
        layers->FocusTabContent();
    };

    const uint32_t tasFlags = kMhwOverlayHotkeyFlagConsumeKey | kMhwOverlayHotkeyFlagIgnoreWhenTyping;
    MhwOverlayHotkeyDesc dF6{};
    dF6.structSize = sizeof(dF6);
    dF6.id = "tas.open"; dF6.ownerMod = "mhw_tas"; dF6.displayName = "Pause & Open TAS Panel";
    dF6.vkCode = 0x75U; /* VK_F6 */ dF6.modifiers = kMhwOverlayModNone; dF6.flags = tasFlags;
    dF6.onTrigger = +onOpenTasPanel; dF6.userData = &tasCtx;

    MhwOverlayHotkeyDesc dAltF6 = dF6;
    dAltF6.id = "tas.alt_f6"; dAltF6.displayName = "TAS Alt+F6";
    dAltF6.vkCode = 0x75U; dAltF6.modifiers = kMhwOverlayModAlt; dAltF6.onTrigger = nullptr; dAltF6.userData = nullptr;

    MhwOverlayHotkeyDesc dAltF8 = dAltF6;
    dAltF8.id = "tas.alt_f8"; dAltF8.displayName = "TAS Alt+F8";
    dAltF8.vkCode = 0x77U; /* VK_F8 */ dAltF8.modifiers = kMhwOverlayModAlt;

    MhwOverlayHotkeyDesc dShiftF5 = dAltF6;
    dShiftF5.id = "tas.shift_f5"; dShiftF5.displayName = "TAS Shift+F5";
    dShiftF5.vkCode = 0x74U; /* VK_F5 */ dShiftF5.modifiers = kMhwOverlayModShift;

    const auto hF6      = state.RegisterHotkey(&dF6);
    const auto hAltF6   = state.RegisterHotkey(&dAltF6);
    const auto hAltF8   = state.RegisterHotkey(&dAltF8);
    const auto hShiftF5 = state.RegisterHotkey(&dShiftF5);
    CHECK(hF6 != MHW_OVERLAY_INVALID_HANDLE);
    CHECK(hAltF6 != MHW_OVERLAY_INVALID_HANDLE);
    CHECK(hAltF8 != MHW_OVERLAY_INVALID_HANDLE);
    CHECK(hShiftF5 != MHW_OVERLAY_INVALID_HANDLE);
    CHECK(!state.HasAnyHotkeyConflict());

    // Alt+F6, Alt+F8, Shift+F5 all dispatch and consume key even while completely idle (HasActiveRenderWork == false).
    CHECK(state.ProcessKeyDown(0x75U, kMhwOverlayModAlt, false, false));
    CHECK(state.ConsumeHotkeyTriggers(hAltF6) == 1U);
    CHECK(state.ConsumeHotkeyTriggers(hF6) == 0U);
    CHECK(tasCtx.hits == 0);
    CHECK(!state.HasActiveRenderWork());

    CHECK(state.ProcessKeyDown(0x77U, kMhwOverlayModAlt, false, false));
    CHECK(state.ConsumeHotkeyTriggers(hAltF8) == 1U);

    CHECK(state.ProcessKeyDown(0x74U, kMhwOverlayModShift, false, false));
    CHECK(state.ConsumeHotkeyTriggers(hShiftF5) == 1U);

    // Typing active suppresses all 4 cleanly.
    CHECK(!state.ProcessKeyDown(0x75U, kMhwOverlayModNone, false, /*typingActive=*/true));
    CHECK(!state.ProcessKeyDown(0x75U, kMhwOverlayModAlt, false, /*typingActive=*/true));
    CHECK(!state.ProcessKeyDown(0x74U, kMhwOverlayModShift, false, /*typingActive=*/true));
    CHECK(tasCtx.hits == 0);

    // Repeat suppressed without AllowRepeat.
    CHECK(!state.ProcessKeyDown(0x75U, kMhwOverlayModNone, /*isRepeat=*/true, false));
    CHECK(!state.ProcessKeyDown(0x75U, kMhwOverlayModAlt, /*isRepeat=*/true, false));
    CHECK(tasCtx.hits == 0);

    // Pressing F6 while idle invokes callback (deadlock-free), wakes render work, opens panel directly in Content!
    CHECK(state.ProcessKeyDown(0x75U, kMhwOverlayModNone, false, false));
    CHECK(tasCtx.hits == 1);
    CHECK(state.ConsumeHotkeyTriggers(hF6) == 1U);
    CHECK(state.ConsumeHotkeyTriggers(hAltF6) == 0U);
    CHECK(state.IsPanelOpen());
    CHECK(state.HasActiveRenderWork());
    CHECK(state.GetActiveTab() == hTasTab);
    CHECK(state.GetFocusPane() == mhw_overlay::FocusPane::Content);
    CHECK(state.ConsumeFocusTransfer() == mhw_overlay::FocusTransfer::ToContent);
}

// ---- Test Group 5: INI Round-Trip ----
void Test5_IniRoundTrip() {
    auto& state = mhw_overlay::GetOverlayState();
    state.ResetForTests();

    // Verify default config values first.
    {
        const auto def = state.GetConfig();
        CHECK(def.panelHotkeyVk == 0x79U);
        CHECK(def.panelDockSide == mhw_overlay::kPanelDockLeft);
        CHECK(std::fabs(def.panelWidthPct - 0.38f) < 1e-4f);
        CHECK(std::fabs(def.panelBgAlpha - 0.72f) < 1e-4f);
        CHECK(!def.panelPinned);
    }

    // Verify setter clamping on new drawer fields.
    state.SetPanelDockSide(-3);
    CHECK(state.GetConfig().panelDockSide == mhw_overlay::kPanelDockLeft);
    state.SetPanelDockSide(99);
    CHECK(state.GetConfig().panelDockSide == mhw_overlay::kPanelDockBottom);
    state.SetPanelWidthPct(0.05f);
    CHECK(std::fabs(state.GetConfig().panelWidthPct - 0.25f) < 1e-4f);
    state.SetPanelWidthPct(0.95f);
    CHECK(std::fabs(state.GetConfig().panelWidthPct - 0.65f) < 1e-4f);
    state.SetPanelBgAlpha(0.05f);
    CHECK(std::fabs(state.GetConfig().panelBgAlpha - 0.25f) < 1e-4f);
    state.SetPanelBgAlpha(1.50f);
    CHECK(std::fabs(state.GetConfig().panelBgAlpha - 0.95f) < 1e-4f);

    state.SetPanelHotkey(0x7AU, kMhwOverlayModShift); // Shift+F11
    state.SetCleanShotHotkey(0x7BU, kMhwOverlayModAlt); // Alt+F12
    state.SetGamepadToggleMask(kMhwOvlPadLB | kMhwOvlPadRB);
    state.SetHdrWhiteNits(320.0f);
    state.SetUiScale(1.25f);
    state.SetGlobalOpacity(0.85f);
    state.SetPanelDockSide(mhw_overlay::kPanelDockRight);
    state.SetPanelWidthPct(0.36f);
    state.SetPanelBgAlpha(0.64f);
    state.SetPanelPinned(true);

    MhwOverlayLayerDesc ld{};
    ld.structSize = sizeof(ld);
    ld.id = "dynres.hud"; ld.ownerMod = "mhw_dynres"; ld.displayName = "DynRes HUD";
    ld.bucket = kMhwOverlayBucketHud;
    ld.flags = kMhwOverlayLayerFlagVisibleByDefault | kMhwOverlayLayerFlagAllowOpacity;
    ld.onRender = &DummyRender;
    const auto hLayer = state.RegisterLayer(&ld);
    state.SetLayerVisible(hLayer, false);
    state.SetLayerOpacity(hLayer, 0.65f);

    const std::string saved = state.SaveIniToString();
    CHECK(!saved.empty());
    CHECK(saved.find("[Layers]") != std::string::npos);
    CHECK(saved.find("dynres.hud.visible=0") != std::string::npos);
    CHECK(saved.find("dynres.hud.opacity=0.65") != std::string::npos);

    // Round-trip via string
    state.ResetForTests();
    CHECK(state.LoadIniFromString(saved));
    const auto cfg = state.GetConfig();
    CHECK(cfg.panelHotkeyVk == 0x7AU);
    CHECK(cfg.panelHotkeyMods == kMhwOverlayModShift);
    CHECK(cfg.cleanShotHotkeyVk == 0x7BU);
    CHECK(cfg.cleanShotHotkeyMods == kMhwOverlayModAlt);
    CHECK(cfg.gamepadToggleMask == (kMhwOvlPadLB | kMhwOvlPadRB));
    CHECK(std::fabs(cfg.hdrWhiteNits - 320.0f) < 1e-3f);
    CHECK(std::fabs(cfg.uiScale - 1.25f) < 1e-3f);
    CHECK(std::fabs(cfg.globalOpacity - 0.85f) < 1e-3f);
    CHECK(cfg.panelDockSide == mhw_overlay::kPanelDockRight);
    CHECK(std::fabs(cfg.panelWidthPct - 0.36f) < 1e-3f);
    CHECK(std::fabs(cfg.panelBgAlpha - 0.64f) < 1e-3f);
    CHECK(cfg.panelPinned);
    CHECK(state.HasActiveRenderWork()); // Pinned panel active after INI load!

    // Persisted [Layers] overrides must apply when layer re-registers!
    const auto hLayer2 = state.RegisterLayer(&ld);
    CHECK(!state.IsLayerVisible(hLayer2));
    CHECK(std::fabs(state.GetLayerOpacity(hLayer2) - 0.65f) < 1e-3f);

    // [Layers] override can also force a default-hidden (flags == 0) layer visible and clamp opacity.
    state.ResetForTests();
    const std::string layersIni =
        "[Layers]\n"
        "hidden.widget.visible=1\n"
        "hidden.widget.opacity=0.02\n"
        "vis.widget.visible=0\n"
        "vis.widget.opacity=1.80\n";
    CHECK(state.LoadIniFromString(layersIni));
    MhwOverlayLayerDesc lHid = ld;
    lHid.id = "hidden.widget"; lHid.flags = kMhwOverlayLayerFlagNone;
    const auto hHid = state.RegisterLayer(&lHid);
    CHECK(state.IsLayerVisible(hHid));
    CHECK(std::fabs(state.GetLayerOpacity(hHid) - 0.10f) < 1e-4f);
    MhwOverlayLayerDesc lVis = ld;
    lVis.id = "vis.widget"; lVis.flags = kMhwOverlayLayerFlagVisibleByDefault | kMhwOverlayLayerFlagAllowOpacity;
    const auto hVis = state.RegisterLayer(&lVis);
    CHECK(!state.IsLayerVisible(hVis));
    CHECK(std::fabs(state.GetLayerOpacity(hVis) - 1.00f) < 1e-4f);

    // INI clamping & named dock side parsing
    state.ResetForTests();
    const std::string clampIni =
        "[General]\n"
        "PanelHotkeyVk=F10\n"
        "PanelDockSide=Bottom\n"
        "PanelWidthPct=0.99\n"
        "PanelBgAlpha=0.10\n"
        "PanelPinned=true\n";
    CHECK(state.LoadIniFromString(clampIni));
    const auto clamped = state.GetConfig();
    CHECK(clamped.panelHotkeyVk == 0x79U);
    CHECK(clamped.panelDockSide == mhw_overlay::kPanelDockBottom);
    CHECK(std::fabs(clamped.panelWidthPct - 0.65f) < 1e-4f);
    CHECK(std::fabs(clamped.panelBgAlpha - 0.25f) < 1e-4f);
    CHECK(clamped.panelPinned);

    CHECK(state.LoadIniFromString("[General]\nPanelWidthPct=0.10\n"));
    CHECK(std::fabs(state.GetConfig().panelWidthPct - 0.25f) < 1e-4f);

    // Round-trip via actual file on disk
    state.SetPanelDockSide(mhw_overlay::kPanelDockRight);
    state.SetPanelWidthPct(0.32f);
    state.SetPanelBgAlpha(0.80f);
    state.SetPanelPinned(true);
    state.SetPanelHotkey(0x7AU, kMhwOverlayModShift);
    const std::string tmpPath = "build\\tests\\tmp_overlay_test.ini";
    CHECK(state.SaveIni(tmpPath));
    state.ResetForTests();
    CHECK(state.LoadIni(tmpPath));
    const auto loadedFile = state.GetConfig();
    CHECK(loadedFile.panelHotkeyVk == 0x7AU);
    CHECK(loadedFile.panelDockSide == mhw_overlay::kPanelDockRight);
    CHECK(std::fabs(loadedFile.panelWidthPct - 0.32f) < 1e-3f);
    CHECK(std::fabs(loadedFile.panelBgAlpha - 0.80f) < 1e-3f);
    CHECK(loadedFile.panelPinned);
    std::remove(tmpPath.c_str());
}

// ---- Test Group 6: RGBA8 Texture Staging Queue & Stride Unpacking ----
void Test6_TextureStagingAndStride() {
    mhw_overlay::ResetTextureStoreForTests();
    const MhwOverlayTexApi* tex = mhw_overlay::GetTexApiTable();
    CHECK(tex != nullptr);
    CHECK(!mhw_overlay::HasPendingTextureOps());

    uint8_t dummyPixel[4] = { 1, 2, 3, 4 };
    // Invalid dimensions / null / undersized pitch rejected
    CHECK(tex->CreateTextureRGBA(0, 10, dummyPixel, 0) == MHW_OVERLAY_INVALID_HANDLE);
    CHECK(tex->CreateTextureRGBA(10, 0, dummyPixel, 0) == MHW_OVERLAY_INVALID_HANDLE);
    CHECK(tex->CreateTextureRGBA(4097, 4, dummyPixel, 0) == MHW_OVERLAY_INVALID_HANDLE);
    CHECK(tex->CreateTextureRGBA(4, 4097, dummyPixel, 0) == MHW_OVERLAY_INVALID_HANDLE);
    CHECK(tex->CreateTextureRGBA(2, 2, nullptr, 0) == MHW_OVERLAY_INVALID_HANDLE);
    CHECK(tex->CreateTextureRGBA(2, 2, dummyPixel, 4) == MHW_OVERLAY_INVALID_HANDLE); // pitch < 2*4

    // Custom padded stride (width=2, height=2, rowPitch=16 bytes = 8 valid + 8 padding)
    std::vector<uint8_t> padded(32, 0xEEU);
    const uint8_t row0[8] = { 10, 20, 30, 255,  40, 50, 60, 255 };
    const uint8_t row1[8] = { 70, 80, 90, 255, 100, 110, 120, 255 };
    std::memcpy(padded.data() + 0, row0, 8);
    std::memcpy(padded.data() + 16, row1, 8);

    const auto h1 = tex->CreateTextureRGBA(2, 2, padded.data(), 16);
    CHECK(h1 != MHW_OVERLAY_INVALID_HANDLE);
    CHECK(mhw_overlay::HasPendingTextureOps());

    uint32_t w = 0, h = 0;
    CHECK(tex->GetTextureSize(h1, &w, &h) && w == 2 && h == 2);

    std::vector<mhw_overlay::TextureOp> ops;
    mhw_overlay::DrainTextureOps(ops);
    CHECK(!mhw_overlay::HasPendingTextureOps());
    CHECK(ops.size() == 1U);
    CHECK(ops[0].type == mhw_overlay::TextureOpType::CreateOrUpdate);
    CHECK(ops[0].handle == h1);
    CHECK(ops[0].width == 2 && ops[0].height == 2);
    CHECK(ops[0].rgbaPixels.size() == 16U);
    CHECK(std::memcmp(ops[0].rgbaPixels.data() + 0, row0, 8) == 0);
    CHECK(std::memcmp(ops[0].rgbaPixels.data() + 8, row1, 8) == 0);

    // Backend binds SRV ID and ResolveImTextureId returns it.
    mhw_overlay::SetTextureBackendId(h1, 0x12345678ULL);
    CHECK(mhw_overlay::ResolveImTextureId(h1) == 0x12345678ULL);

    // UpdateTextureRGBA resizes texture cleanly.
    std::vector<uint8_t> tight(4 * 3 * 4, 0x7FU);
    CHECK(tex->UpdateTextureRGBA(h1, 4, 3, tight.data(), 0));
    CHECK(tex->GetTextureSize(h1, &w, &h) && w == 4 && h == 3);
    ops.clear();
    mhw_overlay::DrainTextureOps(ops);
    CHECK(ops.size() == 1U && ops[0].width == 4 && ops[0].height == 3 && ops[0].rgbaPixels.size() == 48U);

    // Destroy invalidates handle immediately and queues Destroy; slot reuse bumps generation.
    tex->DestroyTexture(h1);
    CHECK(mhw_overlay::ResolveImTextureId(h1) == 0ULL);
    CHECK(!tex->GetTextureSize(h1, &w, &h));
    CHECK(!tex->UpdateTextureRGBA(h1, 2, 2, padded.data(), 16));
    ops.clear();
    mhw_overlay::DrainTextureOps(ops);
    CHECK(ops.size() == 1U && ops[0].type == mhw_overlay::TextureOpType::Destroy && ops[0].handle == h1);

    const auto h2 = tex->CreateTextureRGBA(2, 2, padded.data(), 16);
    CHECK(h2 != MHW_OVERLAY_INVALID_HANDLE);
    CHECK(h2 != h1); // Generation bumped!
    mhw_overlay::SetTextureBackendId(h1, 0x9999ULL); // Stale handle must NOT affect h2!
    CHECK(mhw_overlay::ResolveImTextureId(h2) == 0ULL);
}

// ---- Test Group 7: MHW_TEXT_BIN Byte-Exact Prologue Check & 0 Hook Collisions ----
void Test7_ProloguesAndZeroHookCollisions() {
    // 1. Verify ZERO collisions (exact or within 16B) with all 81 mhw_tas_boot hooks + 31 rng_tas hooks.
    static constexpr uint32_t kBootHookRvas[81] = {
        0x013A6BD0U, 0x021F21A0U, 0x02175490U, 0x02175500U, 0x02175570U,
        0x021F3150U, 0x02175210U, 0x021F2BB0U, 0x021F2E30U, 0x026D3710U,
        0x026D3A40U, 0x022994A0U, 0x00FBA420U, 0x00FBA3A0U, 0x023D39E0U,
        0x023D3670U, 0x023D3C90U, 0x023D7DE0U, 0x023D3510U, 0x023D5320U,
        0x01B17840U, 0x01B17500U, 0x01B17720U, 0x01AF7520U, 0x01AF5390U,
        0x00497490U, 0x00498E30U, 0x02651FA0U, 0x024FDC60U, 0x024FD9C0U,
        0x024FD800U, 0x024FDDA0U, 0x026D4870U, 0x026D5C50U, 0x026D5310U,
        0x026D3550U, 0x0248C910U, 0x026523D0U, 0x0229ABA0U, 0x02298560U,
        0x02224950U, 0x02226500U, 0x022213D0U, 0x022255F0U, 0x02220F40U,
        0x02225420U, 0x026F8B30U, 0x026F6560U, 0x026F7840U, 0x026F7240U,
        0x026F9410U, 0x026F9BB0U, 0x026F9A90U, 0x024DA490U, 0x024D8DA0U,
        0x024D9950U, 0x024D9360U, 0x024DB040U, 0x02689390U, 0x02689230U,
        0x024D8FD0U, 0x024D91B0U, 0x024DAE40U, 0x0229B020U, 0x02288790U,
        0x024717B0U, 0x024718E0U, 0x02471C50U, 0x0239DA00U, 0x02552660U,
        0x02553FE0U, 0x02554F90U, 0x02216D60U, 0x02222330U, 0x022228D0U,
        0x022225B0U, 0x02225C70U, 0x026F85B0U, 0x026F8FE0U, 0x024DA610U,
        0x024DAB70U
    };
    static constexpr uint32_t kTasHookRvas[31] = {
        0x0225F9F0U, 0x0221BF40U, 0x01B168C0U, 0x00485D90U, 0x01230BB0U,
        0x01FA37E0U, 0x00489800U, 0x012DEF10U, 0x0229CD20U, 0x0229A080U,
        0x026E4280U, 0x026E3D20U, 0x02283BA0U, 0x026D9090U, 0x00B964A0U,
        0x026E44C0U, 0x0222E630U, 0x022E2210U, 0x022ADAE0U, 0x0221ACE0U,
        0x022302B0U, 0x026DC690U, 0x0262DFE0U, 0x0262E8B0U, 0x02231130U,
        0x01B20030U, 0x02650C50U, 0x01AF2B60U, 0x02651620U, 0x01AC42F0U,
        0x0229ED30U
    };
    static_assert(sizeof(kBootHookRvas) / sizeof(kBootHookRvas[0]) == 81U, "81 boot hooks");
    static_assert(sizeof(kTasHookRvas) / sizeof(kTasHookRvas[0]) == 31U, "31 tas hooks");

    const uint32_t ourHooks[2] = {
        static_cast<uint32_t>(mhw_overlay::addr::kRvaD3DPresent),
        static_cast<uint32_t>(mhw_overlay::addr::kRvaSKeyboardMove)
    };
    CHECK((ourHooks[0] & 0xFU) == 0U);
    CHECK((ourHooks[1] & 0xFU) == 0U);
    CHECK(ourHooks[0] != ourHooks[1]);

    for (uint32_t h : ourHooks) {
        for (uint32_t b : kBootHookRvas) {
            const uint32_t diff = (h >= b) ? (h - b) : (b - h);
            CHECK(diff >= 16U);
        }
        for (uint32_t t : kTasHookRvas) {
            const uint32_t diff = (h >= t) ? (h - t) : (t - h);
            CHECK(diff >= 16U);
        }
    }

    // 2. Byte-exact prologue & tail check against unpacked 15.23 .text (MHW_TEXT_BIN).
    char envBuf[1024] = {};
    size_t envLen = 0;
    std::string textPath;
    if (::getenv_s(&envLen, envBuf, sizeof(envBuf), "MHW_TEXT_BIN") == 0 && envLen > 1) {
        textPath = envBuf;
    }
    if (textPath.empty()) {
        std::printf("  [INFO] MHW_TEXT_BIN not set; skipping binary prologue byte check (collision check passed)\n");
        return;
    }

    std::ifstream ifs(textPath, std::ios::binary);
    CHECK(ifs.good());

    constexpr uint32_t kTextBaseRva = 0x00001000U;
    auto verifyBytes = [&](uint32_t rva, const uint8_t* expected, size_t len) -> bool {
        if (rva < kTextBaseRva) return false;
        ifs.seekg(static_cast<std::streamoff>(rva - kTextBaseRva), std::ios::beg);
        std::vector<uint8_t> actual(len, 0U);
        ifs.read(reinterpret_cast<char*>(actual.data()), static_cast<std::streamsize>(len));
        return ifs.gcount() == static_cast<std::streamsize>(len) &&
               std::memcmp(actual.data(), expected, len) == 0;
    };

    CHECK(verifyBytes(static_cast<uint32_t>(mhw_overlay::addr::kRvaD3DPresent),
                      mhw_overlay::addr::kPrologueD3DPresent,
                      sizeof(mhw_overlay::addr::kPrologueD3DPresent)));
    CHECK(verifyBytes(static_cast<uint32_t>(mhw_overlay::addr::kRvaD3DPresent + mhw_overlay::addr::kTailOffD3DPresent),
                      mhw_overlay::addr::kTailD3DPresent,
                      sizeof(mhw_overlay::addr::kTailD3DPresent)));

    CHECK(verifyBytes(static_cast<uint32_t>(mhw_overlay::addr::kRvaSKeyboardMove),
                      mhw_overlay::addr::kPrologueSKeyboardMove,
                      sizeof(mhw_overlay::addr::kPrologueSKeyboardMove)));
    CHECK(verifyBytes(static_cast<uint32_t>(mhw_overlay::addr::kRvaSKeyboardMove + mhw_overlay::addr::kTailOffSKeyboardMove),
                      mhw_overlay::addr::kTailSKeyboardMove,
                      sizeof(mhw_overlay::addr::kTailSKeyboardMove)));
}

} // namespace

int main() {
    std::printf("Running mhw_overlay offline unit test suite...\n");
    RUN_TEST(Test1_ApiValidation);
    RUN_TEST(Test2_TabsAndLayerRegistry);
    RUN_TEST(Test3_CaptureAndGamepadNav);
    RUN_TEST(Test4_HotkeysAndConflicts);
    RUN_TEST(Test5_IniRoundTrip);
    RUN_TEST(Test6_TextureStagingAndStride);
    RUN_TEST(Test7_ProloguesAndZeroHookCollisions);

    std::printf("\nSummary: %d passed, %d failed\n", g_passed, g_failed);
    return g_failed == 0 ? 0 : 1;
}
