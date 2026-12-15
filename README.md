# MHW Overlay (`mhw_overlay.dll`) — v1.0.0

**English** | [简体中文](README_ZH.md)

Unified pure-2D overlay middleware for **Monster Hunter: World — Iceborne** (Steam 15.23 / Build `15539686`).

`mhw_overlay.dll` provides a single shared rendering, font, input, and configuration host so multiple native plugins can expose settings tabs and always-on 2D HUD layers without duplicating DirectX/ImGui hooks, breaking DX12 or 4K HDR, or hijacking the mouse cursor.

---

## Features

- **Edge-Docked Drawer + Two-Pane Navigation + Pinned Read-Only HUD + Per-Widget 2D Layers**:
  - One sleek edge-docked drawer (`Left`, `Right`, or `Bottom`) built from two flat sibling panes (`Sidebar` + scrollable `Content` with transparent `ChildBg` for minimal 4K overdraw) and a pinned built-in `Overlay` settings tab; auto-selects the lowest-`sortOrder` tab on first open.
  - Explicit **Two-Pane Focus State Machine** (`Sidebar` <-> `Content`) with live tab preview while moving in `Sidebar`, gold/slate active-pane border highlighting, and mode-specific footer hints.
  - Optional **Pinned Read-Only Mode** keeps live tab widgets visible at reduced alpha with zero input/nav capture so gameplay stays 100% unobstructed and controllable.
  - Non-interactive 2D `Background` and `Hud` layer buckets (plus direct `BeginHudWidget` / `EndHudWidget` composition) with deterministic `(bucket, zOrder, regOrder)` sorting, per-widget `[Layers]` INI persistence (`<layerId>.visible` / `<layerId>.opacity`), `[Hide All HUD]` / `[Show Defaults]` controls in the `Overlay` tab, and one-key Clean Screenshot hiding.
- **Native DX11 + DX12 + Zero-Overhead 4K HDR Pipeline**:
  - **Zero `ResizeBuffers` hook**: transient per-frame backbuffer/RTV on DX11; non-`AddRef` backbuffer borrow, MHW RTV reuse, and `fullscreenLatch` mirroring on DX12.
  - **Direct-to-backbuffer unified HDR pixel shader**: single-pass rendering directly onto the backbuffer RTV for SDR (`0`), HDR10 PQ (`1`, BT.2087 + ST.2084), and scRGB (`2`) in both DX11 and DX12 with configurable paper-white nits — eliminating the 4K offscreen render target, 8.3M-pixel clear, and fullscreen composite pass.
  - **Minimal frame cost**: lock-free steady-state DX11 `PrepareFrame`, slim `D3D11PipelineBackup` (no 256-slot `ClassInstance` stack arrays), and zero-draw early-out (`0.00 ms` GPU overhead when 0 vertices are emitted).
  - **CJK-ready scaling**: Segoe UI + merged CJK system font fallback (`msyh`/`simhei`) with automatic resolution scaling.
- **Minimal 2-Hook Surface & Broad Coexistence**:
  - Hooks only `cD3DRender::present` (`RVA 0x023AA290`) and `sKeyboard::move` (`RVA 0x022E74F0`) using atomic chained 5-byte `E9` detours.
  - Bespoke Win32/XInput/IME bridge with zero `SetPropA("IMGUI_CONTEXT")` collisions (SPL-safe), WndProc cycle guard, `WM_KEYDOWN` + `WM_SYSKEYDOWN` (`Alt+key`) global hotkey routing (with 256-bit lock-free `sKeyboard::move` suppression for closed-panel `ConsumeKey` hotkeys, trailing gamepad release-swallow on panel close, and idle-to-active input queue flush), and zero `MtAllocator` usage (strict CRT heap).
- **Keyboard + Gamepad Navigation + Panel-Scoped Mouse Scrolling & Clicks (Zero Cursor Hijack)**:
  - Native keyboard and XInput gamepad navigation plus **panel-scoped mouse wheel, 14 px scrollbar thumb drag, and click interaction** strictly while the interactive drawer is open (and game text input is inactive).
  - Keeps `ImGuiConfigFlags_NoMouseCursorChange` permanently active and never touches `sAppExt+0x2C26` (`ForceShowCursor`), `sMouse+0xE0`, or Win32 cursor visibility. Hidden center-pinned mouse-look coordinates are ignored unless actively dragging inside the drawer.
  - `RenderOverlayHub` publishes the open drawer (and active popup) bounds in backbuffer pixel space via `UpdateInteractivePanelRect()`; only clicks inside that rectangle are captured, while clicks outside — and all mouse events when closed, Pinned Read-Only, or in Clean Screenshot mode — pass straight through to the game and other mods untouched.
  - Multi-path `Content` scrolling: mouse scrollbar drag (even from `Sidebar` focus), mouse wheel (native ImGui wheel plus a zero-double-scroll fallback when hovered over `Sidebar` or hidden-cursor), Gamepad Right Stick vertical scroll, and keyboard/D-Pad `Up`/`Down`/`PageUp`/`PageDown` edge-scroll past trailing read-only text.
  - Exposes optional read-only `GetMouseState` so consumer mods can still implement their own mouse UI if desired.
- **Pure-C11 ABI v1 (`include/mhw_overlay_api.h`, `abiVersion = 1`, `runtimeBuild = 3`)**:
  - Single C export `MhwOverlay_GetApi` with base-offset `structSize` append-only forward/backward compatibility, Win32 macro-safe identifiers, and zero `<windows.h>` / DirectX / ImGui header dependencies.

---

## Controls (Two-Pane Focus State Machine)

| Action | Keyboard / Mouse | Gamepad (XInput) |
| :--- | :--- | :--- |
| Toggle Unified Panel *(auto-selects lowest-`sortOrder` tab)* | `F10` *(configurable)* | `LB + Back` *(configurable)* |
| Preview Tabs *(in `Sidebar`)* | `Up` / `Down` | D-Pad / Left Stick `Up` / `Down` |
| Enter Active Tab *(from `Sidebar` -> `Content`)* | `Right` / `Enter` / `Space` / Click tab or `Content` pane | `D-Pad Right` / `A` |
| Navigate Widgets *(in `Content`)* | Arrow keys / `Tab` / Left-Click | D-Pad / Left Stick / `A` |
| Scroll `Content` Pane | Mouse Wheel / Scrollbar Thumb Drag / `Up`·`Down`·`PageUp`·`PageDown` edge-scroll | Right Stick `Up` / `Down`, D-Pad edge-scroll |
| Activate / Confirm Widget *(in `Content`)* | `Enter` / `Space` / Left-Click | `A` |
| Back to `Sidebar` *(in `Content`)* / Close *(in `Sidebar`)* | `Esc` | `B` |
| Switch Tab Directly into `Content` | `Ctrl + Tab` / `Ctrl + Shift + Tab` / Click `Sidebar` tab | `LB` / `RB` |
| Clean Screenshot (Hide All) | `ScrollLock` *(configurable)* | — |

---

## Installation & Configuration (`mhw_overlay.ini`)

Place `mhw_overlay.dll` (and optional `mhw_overlay.ini`) into `<MHW_GAME_DIR>\nativePC\plugins\` (loaded via Stracker's Loader). Runtime diagnostics are written to `nativePC\plugins\mhw_overlay.log`.

Default `mhw_overlay.ini`:

```ini
[General]
; Toggle unified overlay panel (default: F10 = 0x79; supports key names or hex VK)
PanelHotkeyVk=0x79
PanelHotkeyMods=0

; Toggle Clean Screenshot / Hide All (default: ScrollLock = 0x91)
CleanShotHotkeyVk=0x91
CleanShotHotkeyMods=0

; Gamepad button combo bitmask to toggle unified panel (default: 0x120 = LB + Back; 0 = disabled)
GamepadToggleMask=0x120

; HDR paper-white nits (0 = Auto from game HDR brightness, or manual 80..1000)
HdrWhiteNits=0.0

; UI scale multiplier (0 = Auto from resolution height, or manual 0.50..2.50)
UiScale=0.00

; Global opacity multiplier for always-on 2D HUD layers (0.20..1.00)
GlobalOpacity=1.00

; Edge-docked drawer side: 0 = Left (default), 1 = Right, 2 = Bottom
PanelDockSide=0

; Drawer size fraction (0.25..0.65; width for Left/Right, height for Bottom)
PanelWidthPct=0.38

; Drawer background opacity (0.25..0.95; pinned read-only uses 75% of this value)
PanelBgAlpha=0.72

; Pin drawer as non-interactive read-only HUD when panel focus is closed (0/1)
PanelPinned=0

[Layers]
; Per-widget direct-draw visibility & opacity overrides (auto-saved by Overlay tab -> Save INI)
; Example:
; dynres.hud.visible=1
; dynres.hud.opacity=1.00
```

| Key | Type / Range | Description |
| :--- | :--- | :--- |
| `PanelHotkeyVk` / `PanelHotkeyMods` | Key name or hex VK / bitmask (`1=Ctrl, 2=Shift, 4=Alt`) | Global shortcut to open/focus or close the docked panel (default `0x79` = `F10`). |
| `CleanShotHotkeyVk` / `CleanShotHotkeyMods` | Key name or hex VK / bitmask | Toggles Clean Screenshot mode to hide open & pinned panels plus opt-in 2D layers (default `0x91` = `ScrollLock`). |
| `GamepadToggleMask` | Hex bitmask (`MhwOverlayGamepadBtn`) | Gamepad button chord to toggle the panel (`0x120` = `LB + Back`; `0` disables). |
| `HdrWhiteNits` | `0.0` (Auto) or `80.0..1000.0` | Target SDR-white luminance on HDR10 PQ / scRGB displays (`Auto` clamps `gameWhiteNits * 0.85` to `[120, 320]`). |
| `UiScale` | `0.00` (Auto) or `0.50..2.50` | Global UI scale multiplier (`Auto` scales from backbuffer height relative to 1080p). |
| `GlobalOpacity` | `0.20..1.00` | Global alpha multiplier applied to 2D layers flagged with `kMhwOverlayLayerFlagAllowOpacity`. |
| `PanelDockSide` | `0` (Left), `1` (Right), `2` (Bottom) | Screen edge where the unified drawer docks (default `0` = `Left`). |
| `PanelWidthPct` | `0.25..0.65` | Fraction of screen width (Left/Right) or height (Bottom) occupied by the drawer (default `0.38`). |
| `PanelBgAlpha` | `0.25..0.95` | Background opacity of the focused drawer (default `0.72`; pinned read-only mode renders at `75%` of this alpha). |
| `PanelPinned` | `0` / `1` | Keeps the docked drawer visible in non-interactive read-only mode when closed (default `0`). |

Per-widget direct-draw visibility and opacity overrides are persisted automatically under `[Layers]` as `<layerId>.visible=0|1` and `<layerId>.opacity=0.10..1.00` (legacy `[Layer.<id>]` sections remain accepted on load). Use the built-in `Overlay` tab (`HUD Widgets (Direct Draw)`) to toggle individual widgets, adjust opacity, or trigger `[Hide All HUD]` / `[Show Defaults]`.

---

## Building & Testing

Requires Visual Studio 2022 MSVC x64 toolchain (`cl.exe` / `link.exe`).

```bat
:: Build build\mhw_overlay.dll (C++17, /O2 /MT /W4 /WX)
build.bat

:: Build and deploy to Steam nativePC\plugins\ (preserves existing mhw_overlay.ini)
build.bat --deploy

:: Run 3 strict C11 ABI compilation modes + 7 offline unit test groups (test_overlay_offline.cpp)
:: + 6 headless Dear ImGui scroll regression tests (test_overlay_scroll.cpp)
run_tests.bat

:: Package clean game-loadable release zip (dist\mhw-overlay-v1.0.0-15.23.zip)
python tools\package_release.py --version 1.0.0
```

To enable byte-exact 15.23 `.text` prologue/tail and hook-collision verification during offline tests, set `MHW_TEXT_BIN` to the path of your unpacked `text_1523.bin` before running `run_tests.bat`.

Test coverage in `run_tests.bat`:
- **`test_overlay_abi_c.c`** (3 modes): zero OS headers, `mhw_overlay_api.h` before `<windows.h>`, and after `<windows.h>` (`/TC /std:c11 /W4 /WX`, verifying `abiVersion = 1`, `runtimeBuild = 3`, struct offsets, and Win32 macro safety).
- **`test_overlay_offline.cpp`** (7 groups): ABI validation, tab/layer registry & sorting, keyboard/gamepad/external capture + `FocusTabContent()`, hotkeys & conflict detection, INI round-trip, RGBA8 texture staging & stride unpacking, and 15.23 prologue/hook collision checks.
- **`test_overlay_scroll.cpp`** (6 headless Dear ImGui tests): mouse scrollbar thumb drag (including from `Sidebar` focus), mouse wheel + hidden/sidebar fallback without double-scroll, keyboard `Up`/`Down` arrow edge-scroll, keyboard `PageDown`/`PageUp` edge-scroll without `ScrollToRectEx` snap-back, gamepad Right Stick scroll, and Pinned Read-Only scroll lock.

---

## Consumer Quickstart (C / C++)

Copy `include/mhw_overlay_api.h` into your plugin project — no `.lib` linkage, DirectX headers, or ImGui headers are required.

```c
#define MHW_OVERLAY_STANDALONE_LOADER
#include "mhw_overlay_api.h"

static MhwOverlayTabHandle   g_tab   = MHW_OVERLAY_INVALID_HANDLE;
static MhwOverlayLayerHandle g_layer = MHW_OVERLAY_INVALID_HANDLE;
static bool                  g_showHud = true;
static float                 g_scale   = 1.0f;

static void MHW_OVERLAY_CALL OnDrawTab(const MhwOverlayTabCtx* ctx, void* userData) {
    (void)userData;
    const MhwOverlayUiApi* ui = ctx->api->ui;

    ui->SeparatorText("Sample Plugin");
    ui->Checkbox("Enable 2D HUD", &g_showHud);
    ui->SliderFloat("Label Scale", &g_scale, 0.75f, 2.0f, "%.2fx");
    ui->TextDisabled(ctx->display.isHdr ? "HDR Active" : "SDR Active");
}

static void MHW_OVERLAY_CALL OnRenderHud(const MhwOverlayFrameCtx* ctx, void* userData) {
    (void)userData;
    if (!g_showHud) {
        return;
    }

    MhwOvlVec2 pos = { 32.0f, 32.0f };
    uint8_t alpha = (uint8_t)(ctx->layerOpacity * 255.0f);
    ctx->api->draw->AddTextOutlined(
        kMhwOverlayDrawTargetBackground,
        pos,
        20.0f * g_scale,
        MHW_OVL_COL32(255, 215, 96, alpha),
        MHW_OVL_COL32(0, 0, 0, alpha),
        1.0f,
        kMhwOverlayTextFlagOutline,
        "Sample 2D HUD Layer");
}

bool SamplePlugin_AttachOverlay(void) {
    const MhwOverlayApi* api = MhwOverlay_TryAcquire();
    if (!api) {
        return false; /* mhw_overlay.dll not loaded or incompatible ABI */
    }

    MhwOverlayTabDesc tab = {0};
    tab.structSize = (uint32_t)sizeof(tab);
    tab.id         = "sample.tab";
    tab.ownerMod   = "SamplePlugin";
    tab.label      = "Sample";
    tab.sortOrder  = 50;
    tab.onDrawTab  = OnDrawTab;
    g_tab = api->layers->RegisterTab(&tab);

    MhwOverlayLayerDesc layer = {0};
    layer.structSize  = (uint32_t)sizeof(layer);
    layer.id          = "sample.hud";
    layer.ownerMod    = "SamplePlugin";
    layer.displayName = "Sample 2D HUD";
    layer.bucket      = kMhwOverlayBucketHud;
    layer.zOrder      = 10;
    layer.flags       = kMhwOverlayLayerFlagVisibleByDefault |
                        kMhwOverlayLayerFlagHideInCleanShot |
                        kMhwOverlayLayerFlagAllowOpacity;
    layer.onRender    = OnRenderHud;
    g_layer = api->layers->RegisterLayer(&layer);

    return (g_tab != MHW_OVERLAY_INVALID_HANDLE);
}

void SamplePlugin_DetachOverlay(void) {
    const MhwOverlayApi* api = MhwOverlay_TryAcquire();
    if (!api) {
        return;
    }
    if (g_layer != MHW_OVERLAY_INVALID_HANDLE) {
        api->layers->UnregisterLayer(g_layer);
        g_layer = MHW_OVERLAY_INVALID_HANDLE;
    }
    if (g_tab != MHW_OVERLAY_INVALID_HANDLE) {
        api->layers->UnregisterTab(g_tab);
        g_tab = MHW_OVERLAY_INVALID_HANDLE;
    }
}
```

### Append-Only ABI v1 Extensions (`build=2` HUD Widgets & `build=3` Direct Content Focus)

- **`BeginHudWidget` / `EndHudWidget` (`runtimeBuild = 2`)**: Appended to `MhwOverlayUiApi` so 2D HUD layers can compose auto-resized, non-interactive widgets directly with `MhwOverlayUiApi` calls:

```c
static void MHW_OVERLAY_CALL OnRenderHudWidget(const MhwOverlayFrameCtx* ctx, void* userData) {
    (void)userData;
    const MhwOverlayUiApi* ui = ctx->api->ui;
    MhwOvlVec2 pos   = { (float)ctx->display.clientWidth - 16.0f, 16.0f };
    MhwOvlVec2 pivot = { 1.0f, 0.0f }; /* top-right anchor */
    if (ui->BeginHudWidget("sample_pill", pos, pivot, 0.72f, MHW_OVL_HUD_COMPACT_PADDING)) {
        ui->Text("Sample HUD Ready");
        ui->EndHudWidget();
    }
}
```

  - **Flags (`MhwOverlayHudFlags`)**: `MHW_OVL_HUD_NONE`, `MHW_OVL_HUD_NO_BACKGROUND`, `MHW_OVL_HUD_NO_BORDER`, `MHW_OVL_HUD_COMPACT_PADDING`.
  - **Automatic gating**: Applies active layer opacity (`bgAlpha * layerOpacity`), enforces `NoInputs | NoNav`, respects Clean Screenshot hiding automatically, and only requires `EndHudWidget()` when `BeginHudWidget()` returns `true`.

- **`FocusTabContent()` & `MhwOverlay_HasFocusTabContent()` (`runtimeBuild = 3`)**: Appended to `MhwOverlayLayerApi` so a consumer hotkey can open its tab and land keyboard/gamepad focus directly inside `Content` (skipping the `Sidebar` and `[Pin]` button) in one keypress:

```c
api->layers->SetActiveTab(g_tab);
api->layers->SetPanelOpen(true);
if (MhwOverlay_HasFocusTabContent(api)) {
    api->layers->FocusTabContent();
}
```

  - **Backward/forward compatibility**: `MhwOverlay_ValidateApi()` checks base v1 struct offsets so plugins built against `build=3` headers still load cleanly on `build=1/2` runtimes; guard `FocusTabContent()` calls with `MhwOverlay_HasFocusTabContent(api)`.
  - **`WM_SYSKEYDOWN` global hotkeys**: Registered hotkeys (including `Alt+key` bindings) run on both `WM_KEYDOWN` and `WM_SYSKEYDOWN` even while the drawer is closed and all HUD layers are hidden; `ConsumeKey` hotkeys suppress `sKeyboard::move` leakage while closed and flush stale queued keys on idle-to-active drawer open.

### Integration Notes

- **Thread safety**: Registration (`RegisterTab` / `RegisterLayer` / `RegisterHotkey`), `MhwOverlayTexApi`, `NotifyExternalCapture`, and `ConsumeHotkeyTriggers` are thread-safe. `onDrawTab`, `onRender`, and `onTrigger` always execute on `RenderingThread`.
- **Clean unload**: Always unregister tabs, layers, hotkeys, and textures before your DLL unloads.
- **No `windows.h` required**: If your translation unit does not include `<windows.h>`, omit `#define MHW_OVERLAY_STANDALONE_LOADER` and call `MhwOverlay_TryAcquireFromProc(fn)` with the resolved `MhwOverlay_GetApi` pointer.

---

## License

Released under the [MIT License](LICENSE). Bundles [Dear ImGui](third_party/imgui/LICENSE.txt) (MIT).
