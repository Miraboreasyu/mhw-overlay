#include "overlay_hub.h"
#include "overlay_state.h"
#include "overlay_wndproc.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

#include "imgui.h"
#include "imgui_internal.h"

namespace mhw_overlay {

namespace {

struct HubRuntimeUi {
    bool                wasOpenLastFrame   = false;
    bool                justSaved          = false;
    bool                lastSaveOk         = false;
    float               saveFeedbackTimer  = 0.0f;
    float               manualHdrNitsCache = 240.0f;
    float               manualUiScaleCache = 1.0f;
    MhwOverlayTabHandle lastRenderedTab    = MHW_OVERLAY_INVALID_HANDLE;
    ImRect              lastSidebarRect{};
    ImRect              lastContentRect{};
    bool                hasPaneRects       = false;
};

HubRuntimeUi& GetHubUi() {
    static HubRuntimeUi s_ui;
    return s_ui;
}

const char* HdrModeLabel(uint8_t mode) {
    switch (mode) {
        case kMhwOverlayHdrModeHdr10Pq: return "HDR10 PQ";
        case kMhwOverlayHdrModeScRgb:   return "scRGB HDR";
        default:                        return "SDR";
    }
}

// Render one fixed-width vertical tab button with a left accent bar when selected.
bool DrawSidebarTabButton(const char* label, const char* idSuffix,
                          bool selected, bool alertBadge, float width, float height) {
    ImGui::PushID(idSuffix);

    const ImVec2 cursor = ImGui::GetCursorScreenPos();
    const ImVec4 bgCol  = selected
                              ? ImVec4(0.24f, 0.34f, 0.48f, 0.95f)
                              : ImVec4(0.11f, 0.13f, 0.16f, 0.70f);
    const ImVec4 hovCol = ImVec4(0.20f, 0.28f, 0.38f, 0.95f);
    const ImVec4 actCol = ImVec4(0.28f, 0.40f, 0.56f, 1.00f);

    ImGui::PushStyleColor(ImGuiCol_Button, bgCol);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, hovCol);
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, actCol);
    ImGui::PushStyleVar(ImGuiStyleVar_ButtonTextAlign, ImVec2(0.08f, 0.5f));

    char btnText[128];
    if (alertBadge) {
        std::snprintf(btnText, sizeof(btnText), "%s  [!]##tab", label ? label : "Tab");
    } else {
        std::snprintf(btnText, sizeof(btnText), "%s##tab", label ? label : "Tab");
    }

    const bool clicked = ImGui::Button(btnText, ImVec2(width, height));

    ImGui::PopStyleVar();
    ImGui::PopStyleColor(3);

    ImDrawList* dl = ImGui::GetWindowDrawList();
    if (selected && dl) {
        dl->AddRectFilled(
            cursor,
            ImVec2(cursor.x + 4.0f, cursor.y + height),
            IM_COL32(255, 196, 64, 255),
            2.0f);
    }
    if (alertBadge && dl) {
        dl->AddCircleFilled(
            ImVec2(cursor.x + width - 10.0f, cursor.y + height * 0.5f),
            4.5f,
            IM_COL32(235, 72, 72, 255));
    }

    ImGui::PopID();
    return clicked;
}

void DrawBuiltinOverlayTab(OverlayState& state,
                           const MhwOverlayDisplayInfo& disp,
                           HubRuntimeUi& ui) {
    OverlayConfig cfg = state.GetConfig();
    const float uiScale = (disp.uiScale > 0.1f) ? disp.uiScale : 1.0f;
    const float availW  = ImGui::GetContentRegionAvail().x;
    const float sliderW = std::clamp(availW * 0.52f, 100.0f, 220.0f * uiScale);

    // ---- 1. Drawer Layout & Quick Actions ----
    ImGui::SeparatorText("Drawer & Quick Actions");

    bool pinned = cfg.panelPinned;
    if (ImGui::Checkbox("Pin Panel (Read-Only HUD)", &pinned)) {
        state.SetPanelPinned(pinned);
        cfg = state.GetConfig();
    }

    static constexpr const char* kDockSideItems[3] = { "Left", "Right", "Bottom" };
    int dockSide = std::clamp(cfg.panelDockSide, kPanelDockLeft, kPanelDockBottom);
    ImGui::SetNextItemWidth(sliderW);
    if (ImGui::Combo("Dock Side", &dockSide, kDockSideItems, 3)) {
        state.SetPanelDockSide(dockSide);
        cfg = state.GetConfig();
    }

    float sizePct = cfg.panelWidthPct * 100.0f;
    ImGui::SetNextItemWidth(sliderW);
    if (ImGui::SliderFloat("Panel Size %", &sizePct,
                           kMinPanelWidthPct * 100.0f,
                           kMaxPanelWidthPct * 100.0f,
                           "%.0f%%")) {
        state.SetPanelWidthPct(sizePct * 0.01f);
        cfg = state.GetConfig();
    }

    float panelAlpha = cfg.panelBgAlpha;
    ImGui::SetNextItemWidth(sliderW);
    if (ImGui::SliderFloat("Panel Opacity", &panelAlpha, kMinPanelBgAlpha, kMaxPanelBgAlpha, "%.2f")) {
        state.SetPanelBgAlpha(panelAlpha);
        cfg = state.GetConfig();
    }

    bool cleanShot = state.IsCleanScreenshotMode();
    if (ImGui::Checkbox("Clean Screenshot (Hide All)", &cleanShot)) {
        state.SetCleanScreenshotMode(cleanShot);
    }
    ImGui::SameLine();
    ImGui::TextDisabled("[%s]", FormatHotkeyText(cfg.cleanShotHotkeyVk, cfg.cleanShotHotkeyMods).c_str());

    if (ImGui::Button("Save INI", ImVec2(110.0f * uiScale, 0.0f))) {
        ui.lastSaveOk        = state.SaveConfigNow();
        ui.justSaved         = true;
        ui.saveFeedbackTimer = 2.5f;
    }
    if (ui.justSaved && ui.saveFeedbackTimer > 0.0f) {
        ImGui::SameLine();
        if (ui.lastSaveOk) {
            ImGui::TextColored(ImVec4(0.45f, 0.90f, 0.50f, 1.0f), "Saved");
        } else {
            ImGui::TextColored(ImVec4(0.95f, 0.35f, 0.35f, 1.0f), "Save failed!");
        }
    }

    // ---- 2. Display & HDR ----
    ImGui::Spacing();
    ImGui::SeparatorText("Display & HDR");

    ImGui::TextWrapped("%s | %s | %ux%u | %.0f nits",
                       disp.isDx12 ? "DX12" : "DX11",
                       HdrModeLabel(disp.hdrMode),
                       disp.width, disp.height,
                       disp.hdrWhiteNits);

    bool hdrAuto = (cfg.hdrWhiteNits <= 0.0f);
    if (!hdrAuto) {
        ui.manualHdrNitsCache = cfg.hdrWhiteNits;
    }
    if (ImGui::Checkbox("HDR White Level Auto", &hdrAuto)) {
        state.SetHdrWhiteNits(hdrAuto ? 0.0f : ui.manualHdrNitsCache);
        cfg = state.GetConfig();
    }
    if (!hdrAuto) {
        float nits = cfg.hdrWhiteNits;
        ImGui::SetNextItemWidth(sliderW);
        if (ImGui::SliderFloat("HDR White (nits)", &nits, 80.0f, 500.0f, "%.0f nits")) {
            ui.manualHdrNitsCache = nits;
            state.SetHdrWhiteNits(nits);
        }
    }

    bool scaleAuto = (cfg.uiScale <= 0.0f);
    if (!scaleAuto) {
        ui.manualUiScaleCache = cfg.uiScale;
    }
    if (ImGui::Checkbox("UI Scale Auto", &scaleAuto)) {
        state.SetUiScale(scaleAuto ? 0.0f : ui.manualUiScaleCache);
        cfg = state.GetConfig();
    }
    if (!scaleAuto) {
        float scale = cfg.uiScale;
        ImGui::SetNextItemWidth(sliderW);
        if (ImGui::SliderFloat("UI Scale", &scale, 0.50f, 2.50f, "%.2fx")) {
            ui.manualUiScaleCache = scale;
            state.SetUiScale(scale);
        }
    }

    float globalAlpha = cfg.globalOpacity;
    ImGui::SetNextItemWidth(sliderW);
    if (ImGui::SliderFloat("Global HUD Opacity", &globalAlpha, 0.20f, 1.00f, "%.2f")) {
        state.SetGlobalOpacity(globalAlpha);
    }

    // ---- 3. HUD Widgets (Direct Draw) ----
    ImGui::Spacing();
    ImGui::SeparatorText("HUD Widgets (Direct Draw)");

    std::vector<HubLayerSnapshot> layers = state.CollectHubLayers();
    if (layers.empty()) {
        ImGui::TextDisabled("No direct-draw HUD widgets registered.");
    } else {
        if (ImGui::Button("Hide All HUD##hud_hide_all")) {
            state.HideAllLayers();
            layers = state.CollectHubLayers();
        }
        ImGui::SameLine();
        if (ImGui::Button("Show Defaults##hud_show_def")) {
            state.ResetLayersToDefaults();
            layers = state.CollectHubLayers();
        }
        ImGui::Spacing();

        for (const auto& layer : layers) {
            ImGui::PushID(static_cast<int>(layer.handle & 0x7FFFFFFFU));
            bool vis = layer.visible;
            char lbl[160];
            std::snprintf(lbl, sizeof(lbl), "%s: %s",
                          layer.ownerMod.c_str(),
                          layer.displayName.c_str());
            if (ImGui::Checkbox(lbl, &vis)) {
                state.SetLayerVisible(layer.handle, vis);
            }
            if (vis && (layer.flags & kMhwOverlayLayerFlagAllowOpacity)) {
                float op = layer.opacity;
                ImGui::Indent(14.0f * uiScale);
                ImGui::SetNextItemWidth(sliderW);
                if (ImGui::SliderFloat("Opacity##op", &op, 0.10f, 1.00f, "%.2f")) {
                    state.SetLayerOpacity(layer.handle, op);
                }
                ImGui::Unindent(14.0f * uiScale);
            }
            ImGui::PopID();
        }
    }

    // ---- 4. Hotkeys & Conflict Detection ----
    ImGui::Spacing();
    const bool anyConflict = state.HasAnyHotkeyConflict();
    if (anyConflict) {
        ImGui::SeparatorText("Hotkeys  [CONFLICT]");
        ImGui::TextColored(ImVec4(1.0f, 0.35f, 0.35f, 1.0f),
                           "Warning: Duplicate hotkey binding detected.");
    } else {
        ImGui::SeparatorText("Hotkeys");
    }

    ImGui::TextWrapped("Toggle: %s / %s  |  Clean Shot: %s",
                       FormatHotkeyText(cfg.panelHotkeyVk, cfg.panelHotkeyMods).c_str(),
                       FormatGamepadMaskText(cfg.gamepadToggleMask).c_str(),
                       FormatHotkeyText(cfg.cleanShotHotkeyVk, cfg.cleanShotHotkeyMods).c_str());

    std::vector<HubHotkeySnapshot> hotkeys = state.CollectHubHotkeys();
    if (!hotkeys.empty()) {
        const ImGuiTableFlags tFlags =
            ImGuiTableFlags_BordersInnerH |
            ImGuiTableFlags_RowBg |
            ImGuiTableFlags_SizingStretchProp;
        if (ImGui::BeginTable("##ovl_hotkeys_tbl", 4, tFlags)) {
            ImGui::TableSetupColumn("Mod", ImGuiTableColumnFlags_WidthFixed, 68.0f * uiScale);
            ImGui::TableSetupColumn("Action", ImGuiTableColumnFlags_WidthStretch, 1.6f);
            ImGui::TableSetupColumn("Key", ImGuiTableColumnFlags_WidthStretch, 1.15f);
            ImGui::TableSetupColumn("State", ImGuiTableColumnFlags_WidthFixed, 48.0f * uiScale);
            ImGui::TableHeadersRow();

            for (size_t i = 0; i < hotkeys.size(); ++i) {
                const auto& hk = hotkeys[i];
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::PushID(static_cast<int>(i));
                ImGui::Selectable("##hk_row", false,
                                  ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowOverlap);
                ImGui::SameLine(0.0f, 0.0f);
                ImGui::TextUnformatted(hk.ownerMod.c_str());
                ImGui::PopID();
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(hk.displayName.c_str());
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(FormatHotkeyText(hk.vkCode, hk.modifiers).c_str());
                ImGui::TableNextColumn();
                if (hk.hasConflict) {
                    ImGui::TextColored(ImVec4(1.0f, 0.30f, 0.30f, 1.0f), "[!]");
                } else {
                    ImGui::TextDisabled("OK");
                }
            }
            ImGui::EndTable();
        }
    }
}

} // namespace

void ApplyOverlayHubStyle() {
    ImGui::StyleColorsDark();
    ImGuiStyle& style = ImGui::GetStyle();

    style.WindowRounding    = 6.0f;
    style.ChildRounding     = 4.0f;
    style.FrameRounding     = 4.0f;
    style.GrabRounding      = 4.0f;
    style.PopupRounding     = 4.0f;
    style.ScrollbarRounding = 4.0f;
    style.ScrollbarSize     = 14.0f;
    style.WindowBorderSize  = 1.0f;
    style.ChildBorderSize   = 1.0f;
    style.WindowPadding     = ImVec2(12.0f, 10.0f);
    style.FramePadding      = ImVec2(8.0f, 5.0f);
    style.ItemSpacing       = ImVec2(8.0f, 6.0f);

    ImGui::GetIO().ConfigNavCursorVisibleAlways = true;

    ImVec4* c = style.Colors;
    c[ImGuiCol_WindowBg]        = ImVec4(0.08f, 0.09f, 0.12f, 0.94f);
    // Keep ChildBg fully transparent so the 4K drawer background is alpha-blended ONCE.
    c[ImGuiCol_ChildBg]         = ImVec4(0.00f, 0.00f, 0.00f, 0.00f);
    c[ImGuiCol_PopupBg]         = ImVec4(0.10f, 0.11f, 0.15f, 0.96f);
    c[ImGuiCol_Border]          = ImVec4(0.28f, 0.33f, 0.42f, 0.85f);
    c[ImGuiCol_FrameBg]         = ImVec4(0.15f, 0.18f, 0.23f, 0.90f);
    c[ImGuiCol_FrameBgHovered]  = ImVec4(0.22f, 0.27f, 0.35f, 0.95f);
    c[ImGuiCol_FrameBgActive]   = ImVec4(0.28f, 0.36f, 0.48f, 1.00f);
    c[ImGuiCol_Button]          = ImVec4(0.18f, 0.24f, 0.33f, 0.92f);
    c[ImGuiCol_ButtonHovered]   = ImVec4(0.26f, 0.35f, 0.48f, 0.96f);
    c[ImGuiCol_ButtonActive]    = ImVec4(0.32f, 0.44f, 0.60f, 1.00f);
    c[ImGuiCol_Header]          = ImVec4(0.20f, 0.28f, 0.38f, 0.90f);
    c[ImGuiCol_HeaderHovered]   = ImVec4(0.26f, 0.36f, 0.48f, 0.95f);
    c[ImGuiCol_HeaderActive]    = ImVec4(0.30f, 0.42f, 0.56f, 1.00f);
    c[ImGuiCol_CheckMark]        = ImVec4(1.00f, 0.78f, 0.28f, 1.00f);
    c[ImGuiCol_SliderGrab]       = ImVec4(0.92f, 0.70f, 0.24f, 1.00f);
    c[ImGuiCol_SliderGrabActive] = ImVec4(1.00f, 0.84f, 0.40f, 1.00f);
    c[ImGuiCol_ScrollbarBg]      = ImVec4(0.06f, 0.07f, 0.10f, 0.65f);
    c[ImGuiCol_ScrollbarGrab]    = ImVec4(0.32f, 0.40f, 0.54f, 0.90f);
    c[ImGuiCol_ScrollbarGrabHovered] = ImVec4(0.45f, 0.56f, 0.74f, 0.96f);
    c[ImGuiCol_ScrollbarGrabActive]  = ImVec4(1.00f, 0.78f, 0.22f, 1.00f);
    // High-visibility golden focus outline for keyboard & gamepad navigation!
    c[ImGuiCol_NavCursor]        = ImVec4(1.00f, 0.78f, 0.22f, 1.00f);
}

void RenderOverlayHub(const MhwOverlayApi* rootApi) {
    OverlayState& state = GetOverlayState();
    HubRuntimeUi& ui    = GetHubUi();

    if (state.IsCleanScreenshotMode()) {
        ui.hasPaneRects = false;
        UpdateInteractivePanelRect(false, 0.0f, 0.0f, 0.0f, 0.0f, 0U, 0U);
        if (ui.wasOpenLastFrame) {
            ImGui::SetWindowFocus(nullptr);
            ui.wasOpenLastFrame = false;
        }
        return;
    }

    OverlayConfig cfg    = state.GetConfig();
    bool          open   = state.IsPanelOpen();
    const bool    pinned = cfg.panelPinned;

    if (!open && !pinned) {
        ui.hasPaneRects = false;
        UpdateInteractivePanelRect(false, 0.0f, 0.0f, 0.0f, 0.0f, 0U, 0U);
        if (ui.wasOpenLastFrame) {
            ImGui::SetWindowFocus(nullptr);
            ui.wasOpenLastFrame = false;
        }
        return;
    }

    MhwOverlayDisplayInfo disp{};
    state.GetDisplayInfo(&disp);

    if (ui.saveFeedbackTimer > 0.0f) {
        ui.saveFeedbackTimer -= (disp.deltaSec > 0.0f && disp.deltaSec < 0.5f) ? disp.deltaSec : (1.0f / 60.0f);
        if (ui.saveFeedbackTimer <= 0.0f) {
            ui.justSaved = false;
        }
    }

    FocusTransfer pendingTransfer = state.ConsumeFocusTransfer();

    // Two-pane Escape / Gamepad B handling (when no widget is actively editing and no popup is open):
    //  - From Content pane: returns focus cleanly to Sidebar (panel stays open).
    //  - From Sidebar pane: closes interactive panel focus (or transitions to Pinned Read-Only if pinned).
    if (open &&
        ui.wasOpenLastFrame &&
        !ImGui::IsAnyItemActive() &&
        !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopup) &&
        (ImGui::IsKeyPressed(ImGuiKey_Escape, false) ||
         ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight, false))) {
        const bool closedPanel = state.HandleBackOrEscape();
        const FocusTransfer backTransfer = state.ConsumeFocusTransfer();
        if (backTransfer != FocusTransfer::None) {
            pendingTransfer = backTransfer;
        }
        if (closedPanel) {
            open = false;
            disp.panelOpen = 0U;
            ImGui::SetWindowFocus(nullptr);
            ui.wasOpenLastFrame = false;
            if (!pinned) {
                ui.hasPaneRects = false;
                UpdateInteractivePanelRect(false, 0.0f, 0.0f, 0.0f, 0.0f, 0U, 0U);
                return;
            }
        }
    }

    // Clear lingering focus highlight when transitioning interactive -> pinned read-only via F10 / LB+Back.
    if (!open && ui.wasOpenLastFrame) {
        ImGui::SetWindowFocus(nullptr);
        ui.wasOpenLastFrame = false;
    }

    const bool pinnedReadOnly = !open;
    FocusPane  focusPane      = state.GetFocusPane();

    // Opening the panel starts focus cleanly on the active FocusPane (default Sidebar).
    if (!pinnedReadOnly && !ui.wasOpenLastFrame && pendingTransfer == FocusTransfer::None) {
        pendingTransfer = (focusPane == FocusPane::Content)
                              ? FocusTransfer::ToContent
                              : FocusTransfer::ToSidebar;
    }

    bool requestFocusSidebar    = (!pinnedReadOnly && pendingTransfer == FocusTransfer::ToSidebar);
    bool requestFocusContent    = (!pinnedReadOnly && pendingTransfer == FocusTransfer::ToContent);
    const bool enteredSidebarThisFrame = requestFocusSidebar;

    const float screenW = (disp.width > 0) ? static_cast<float>(disp.width) : 1920.0f;
    const float screenH = (disp.height > 0) ? static_cast<float>(disp.height) : 1080.0f;
    const float uiScale = (disp.uiScale > 0.1f) ? disp.uiScale : 1.0f;
    const float margin  = std::clamp(12.0f * uiScale, 8.0f, 28.0f);
    const float sizePct = std::clamp(cfg.panelWidthPct, kMinPanelWidthPct, kMaxPanelWidthPct);

    float posX   = margin;
    float posY   = margin;
    float panelW = 480.0f;
    float panelH = std::max(240.0f, screenH - 2.0f * margin);

    if (cfg.panelDockSide == kPanelDockBottom) {
        const float maxH = std::max(180.0f, screenH * kMaxPanelWidthPct);
        const float minH = std::min(maxH, 200.0f * std::min(uiScale, 1.35f));
        panelW = std::max(360.0f, screenW - 2.0f * margin);
        panelH = std::clamp(screenH * sizePct, minH, maxH);
        posX   = margin;
        posY   = std::max(margin, screenH - panelH - margin);
    } else {
        const float maxW = std::max(320.0f, screenW * kMaxPanelWidthPct);
        const float minW = std::min(maxW, 340.0f * std::min(uiScale, 1.35f));
        panelW = std::clamp(screenW * sizePct, minW, maxW);
        panelH = std::max(240.0f, screenH - 2.0f * margin);
        posX   = (cfg.panelDockSide == kPanelDockRight)
                     ? std::max(margin, screenW - panelW - margin)
                     : margin;
        posY   = margin;
    }

    const float baseBgAlpha = std::clamp(cfg.panelBgAlpha, kMinPanelBgAlpha, kMaxPanelBgAlpha);
    const float effBgAlpha  = pinnedReadOnly
                                  ? std::clamp(baseBgAlpha * 0.75f, 0.15f, 0.85f)
                                  : baseBgAlpha;

    ImGui::SetNextWindowPos(ImVec2(posX, posY), ImGuiCond_Always, ImVec2(0.0f, 0.0f));
    ImGui::SetNextWindowSize(ImVec2(panelW, panelH), ImGuiCond_Always);
    ImGui::SetNextWindowBgAlpha(effBgAlpha);

    ImGuiWindowFlags panelFlags =
        ImGuiWindowFlags_NoTitleBar |
        ImGuiWindowFlags_NoResize |
        ImGuiWindowFlags_NoMove |
        ImGuiWindowFlags_NoCollapse |
        ImGuiWindowFlags_NoSavedSettings |
        ImGuiWindowFlags_NoScrollbar |
        ImGuiWindowFlags_NoScrollWithMouse;
    if (pinnedReadOnly) {
        panelFlags |=
            ImGuiWindowFlags_NoInputs |
            ImGuiWindowFlags_NoNav |
            ImGuiWindowFlags_NoFocusOnAppearing |
            ImGuiWindowFlags_NoBringToFrontOnFocus;
        ui.hasPaneRects = false;
        UpdateInteractivePanelRect(false, 0.0f, 0.0f, 0.0f, 0.0f, 0U, 0U);
    } else {
        float rMinX = posX;
        float rMinY = posY;
        float rMaxX = posX + panelW;
        float rMaxY = posY + panelH;
        if (GImGui) {
            for (int i = 0; i < GImGui->OpenPopupStack.Size; ++i) {
                ImGuiWindow* popWin = GImGui->OpenPopupStack[i].Window;
                if (popWin && popWin->Active) {
                    const ImRect pr = popWin->Rect();
                    rMinX = std::min(rMinX, pr.Min.x);
                    rMinY = std::min(rMinY, pr.Min.y);
                    rMaxX = std::max(rMaxX, pr.Max.x);
                    rMaxY = std::max(rMaxY, pr.Max.y);
                }
            }
        }
        UpdateInteractivePanelRect(true, rMinX, rMinY, rMaxX, rMaxY, disp.width, disp.height);
    }

    const ImVec4 kGoldBorder   = ImVec4(1.00f, 0.78f, 0.22f, 1.00f);
    const ImVec4 kSlateBorder  = ImVec4(0.28f, 0.33f, 0.42f, 0.72f);
    const ImVec4 kPinnedBorder = ImVec4(0.24f, 0.28f, 0.36f, 0.45f);

    int pushedStyleCols = 0;
    // Zero-overdraw: ChildBg stays transparent so only the outer drawer WindowBg blends pixels.
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.0f, 0.0f, 0.0f, 0.0f));
    ++pushedStyleCols;
    if (pinnedReadOnly) {
        ImGui::PushStyleColor(ImGuiCol_Border, kPinnedBorder);
        ++pushedStyleCols;
    }

    if (!ImGui::Begin("##MhwOverlayUnifiedPanel", nullptr, panelFlags)) {
        ImGui::End();
        ImGui::PopStyleColor(pushedStyleCols);
        ui.wasOpenLastFrame = !pinnedReadOnly;
        return;
    }

    const std::vector<PanelTabItem> tabs        = state.CollectPanelTabs();
    MhwOverlayTabHandle             activeTab   = state.GetActiveTab();
    const bool                      anyConflict = state.HasAnyHotkeyConflict();

    // Find active tab entry (if any; nullptr means built-in Overlay tab).
    const PanelTabItem* activeTabPtr = nullptr;
    for (const auto& t : tabs) {
        if (t.handle == activeTab) {
            activeTabPtr = &t;
            break;
        }
    }

    const float railMin  = 92.0f * uiScale;
    const float railMax  = 112.0f * uiScale;
    const float railHi   = std::min(railMax, panelW * 0.26f);
    const float railLo   = std::min(railMin, railHi);
    const float sidebarW = std::clamp(panelW * 0.16f, railLo, railHi);
    const float tabBtnH  = ImGui::GetFrameHeight() * 1.35f;
    const float availH   = ImGui::GetContentRegionAvail().y;

    if (!pinnedReadOnly &&
        ui.hasPaneRects &&
        ImGui::IsMouseClicked(ImGuiMouseButton_Left) &&
        ui.lastContentRect.Contains(ImGui::GetIO().MousePos) &&
        focusPane == FocusPane::Sidebar) {
        state.SetFocusPane(FocusPane::Content, /*requestImGuiFocus=*/false);
        focusPane           = FocusPane::Content;
        requestFocusSidebar = false;
        requestFocusContent = false;
    }

    // Two flat sibling normal child panes (NO NavFlattened, NO nested child overdraw!).
    const ImGuiChildFlags  paneChildFlags = ImGuiChildFlags_Borders;
    const ImGuiWindowFlags childWinFlags  = pinnedReadOnly
                                                ? (ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoNav)
                                                : ImGuiWindowFlags_None;

    // ---- PANE 1: SLIM VERTICAL SIDEBAR (##ovl_sidebar) ----
    const ImVec4 sidebarBorder = pinnedReadOnly
                                     ? kPinnedBorder
                                     : ((focusPane == FocusPane::Sidebar) ? kGoldBorder : kSlateBorder);
    ImGui::PushStyleColor(ImGuiCol_Border, sidebarBorder);
    if (ImGui::BeginChild("##ovl_sidebar", ImVec2(sidebarW, availH), paneChildFlags, childWinFlags)) {
        ImGui::PushStyleColor(ImGuiCol_Border, kSlateBorder);
        ImGuiWindow* sidebarWin = ImGui::GetCurrentWindow();
        ui.lastSidebarRect = sidebarWin->Rect();

        if (!pinnedReadOnly && focusPane == FocusPane::Sidebar) {
            if (requestFocusSidebar) {
                ImGui::FocusWindow(sidebarWin);
                ImGui::NavMoveRequestCancel();
                ImGui::SetNavCursorVisible(true);
            } else if (!ImGui::IsWindowFocused(ImGuiFocusedFlags_ChildWindows) &&
                       !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopup) &&
                       !ImGui::IsAnyItemActive() &&
                       !ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
                ImGui::FocusWindow(sidebarWin);
                ImGui::SetNavCursorVisible(true);
                requestFocusSidebar = true;
            }
        }

        ImGui::TextColored(ImVec4(1.0f, 0.80f, 0.30f, pinnedReadOnly ? 0.82f : 1.0f), "OVERLAY");
        ImGui::Separator();

        const float btnW = ImGui::GetContentRegionAvail().x;
        bool enterContentTriggered = false;

        for (const auto& t : tabs) {
            const bool isSel   = (activeTabPtr && activeTabPtr->handle == t.handle);
            const bool clicked = DrawSidebarTabButton(t.label.c_str(), t.id.c_str(), isSel, false, btnW, tabBtnH);
            if (!pinnedReadOnly) {
                if (requestFocusSidebar && isSel) {
                    ImGui::SetFocusID(ImGui::GetItemID(), sidebarWin);
                    ImGui::SetItemDefaultFocus();
                    ImGui::SetNavCursorVisible(true);
                } else if (focusPane == FocusPane::Sidebar && !enteredSidebarThisFrame &&
                           ImGui::IsItemFocused() && !isSel) {
                    state.SetActiveTab(t.handle);
                    activeTab    = t.handle;
                    activeTabPtr = &t;
                }
                if (clicked) {
                    state.SetActiveTab(t.handle);
                    activeTab             = t.handle;
                    activeTabPtr          = &t;
                    enterContentTriggered = true;
                }
            }
        }
        if (tabs.empty()) {
            ImGui::TextDisabled("(No tabs)");
        }

        ImGui::Separator();
        const bool overlaySelected = (activeTabPtr == nullptr);
        const bool clickedOvl = DrawSidebarTabButton("Overlay", "__builtin_overlay",
                                                     overlaySelected, anyConflict, btnW, tabBtnH);
        if (!pinnedReadOnly) {
            if (requestFocusSidebar && overlaySelected) {
                ImGui::SetFocusID(ImGui::GetItemID(), sidebarWin);
                ImGui::SetItemDefaultFocus();
                ImGui::SetNavCursorVisible(true);
            } else if (focusPane == FocusPane::Sidebar && !enteredSidebarThisFrame &&
                       ImGui::IsItemFocused() && !overlaySelected) {
                state.SetActiveTab(MHW_OVERLAY_INVALID_HANDLE);
                activeTab    = MHW_OVERLAY_INVALID_HANDLE;
                activeTabPtr = nullptr;
            }
            if (clickedOvl) {
                state.SetActiveTab(MHW_OVERLAY_INVALID_HANDLE);
                activeTab             = MHW_OVERLAY_INVALID_HANDLE;
                activeTabPtr          = nullptr;
                enterContentTriggered = true;
            }
        }

        if (!pinnedReadOnly &&
            focusPane == FocusPane::Sidebar &&
            !enteredSidebarThisFrame &&
            !ImGui::IsAnyItemActive() &&
            !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopup) &&
            (enterContentTriggered ||
             ImGui::IsKeyPressed(ImGuiKey_RightArrow, false) ||
             ImGui::IsKeyPressed(ImGuiKey_GamepadDpadRight, false) ||
             ImGui::IsKeyPressed(ImGuiKey_Enter, false) ||
             ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false) ||
             ImGui::IsKeyPressed(ImGuiKey_Space, false) ||
             ImGui::IsKeyPressed(ImGuiKey_GamepadFaceDown, false))) {
            state.EnterContentPane();
            state.ConsumeFocusTransfer();
            focusPane           = FocusPane::Content;
            requestFocusContent = true;
        }

        ImGui::PopStyleColor();
    }
    ImGui::EndChild();
    ImGui::PopStyleColor();

    ImGui::SameLine();

    // ---- PANE 2: SCROLLABLE TAB CONTENT BODY (##ovl_tab_body) ----
    const ImVec4 contentBorder = pinnedReadOnly
                                     ? kPinnedBorder
                                     : ((focusPane == FocusPane::Content) ? kGoldBorder : kSlateBorder);
    ImGui::PushStyleColor(ImGuiCol_Border, contentBorder);
    if (ImGui::BeginChild("##ovl_tab_body", ImVec2(0.0f, availH), paneChildFlags, childWinFlags)) {
        ImGui::PushStyleColor(ImGuiCol_Border, kSlateBorder);
        ImGuiWindow* contentWin = ImGui::GetCurrentWindow();
        ui.lastContentRect = contentWin->Rect();
        ui.hasPaneRects    = true;

        if (activeTab != ui.lastRenderedTab) {
            ImGui::SetScrollY(0.0f);
        }

        if (!pinnedReadOnly && focusPane == FocusPane::Content) {
            if (requestFocusContent) {
                ImGui::FocusWindow(contentWin);
                ImGui::NavMoveRequestCancel();
                ImGui::NavInitWindow(contentWin, true);
                ImGui::SetNavCursorVisible(true);
            } else if (!ImGui::IsWindowFocused(ImGuiFocusedFlags_ChildWindows) &&
                       !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopup) &&
                       !ImGui::IsAnyItemActive() &&
                       !ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
                ImGui::FocusWindow(contentWin);
                ImGui::NavInitWindow(contentWin, false);
                ImGui::SetNavCursorVisible(true);
            }
        }

        const char* title = activeTabPtr ? activeTabPtr->label.c_str() : "Overlay Settings";
        const std::string keyText = FormatHotkeyText(cfg.panelHotkeyVk, cfg.panelHotkeyMods);
        const std::string padText = FormatGamepadMaskText(cfg.gamepadToggleMask);

        ImGui::TextColored(ImVec4(1.0f, 0.82f, 0.35f, pinnedReadOnly ? 0.85f : 1.0f), "%s", title);
        if (pinnedReadOnly) {
            ImGui::SameLine();
            ImGui::TextColored(ImVec4(0.62f, 0.80f, 0.95f, 0.90f), "[PINNED]");
            ImGui::TextDisabled("[%s/%s: Focus]", keyText.c_str(), padText.c_str());
        } else {
            ImGui::SameLine();
            // Skip [Pin] for default landing focus so entering a tab lands directly on the mod's first widget
            // (still reachable with Up / D-Pad Up inside ##ovl_tab_body).
            ImGui::PushItemFlag(ImGuiItemFlags_NoNavDefaultFocus, true);
            if (ImGui::SmallButton(cfg.panelPinned ? "[Unpin]##hdr_pin" : "[Pin]##hdr_pin")) {
                state.SetPanelPinned(!cfg.panelPinned);
                cfg = state.GetConfig();
            }
            ImGui::PopItemFlag();
            if (cfg.panelPinned) {
                ImGui::SameLine();
                ImGui::TextColored(ImVec4(0.62f, 0.80f, 0.95f, 0.95f), "[PINNED]");
            }
            if (focusPane == FocusPane::Sidebar) {
                ImGui::TextDisabled("[Up/Down: Tab] [Right/Enter/A: Enter Tab] [Wheel/RStick: Scroll] [Esc/%s: Close]",
                                    keyText.c_str());
            } else {
                ImGui::TextDisabled("[Arrows/D-Pad: Nav] [Wheel/RStick: Scroll] [Esc/B: Sidebar] [%s: Close]",
                                    keyText.c_str());
            }
        }
        ImGui::Separator();

        if (activeTabPtr && activeTabPtr->onDrawTab) {
            MhwOverlayTabCtx tabCtx{};
            tabCtx.structSize = static_cast<uint32_t>(sizeof(MhwOverlayTabCtx));
            tabCtx.reserved0  = 0;
            tabCtx.api        = rootApi;
            tabCtx.tab        = activeTabPtr->handle;
            tabCtx.display    = disp;
            activeTabPtr->onDrawTab(&tabCtx, activeTabPtr->userData);
        } else {
            DrawBuiltinOverlayTab(state, disp, ui);
        }

        if (!pinnedReadOnly && contentWin->ScrollMax.y > 0.0f) {
            const FrameInputSnapshot inputSnap = state.GetFrameInput();
            const bool anyPopupOpen = ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopup);

            // 1. Mouse wheel fallback when ImGui didn't wheel-scroll any window this frame
            //    (e.g. cursor hidden or hovered over ##ovl_sidebar). Zero double-scroll!
            if (inputSnap.mouseWheelY != 0.0f &&
                !anyPopupOpen &&
                GImGui &&
                GImGui->WheelingWindowScrolledFrame != GImGui->FrameCount) {
                const float maxStep = contentWin->InnerRect.GetHeight() * 0.67f;
                const float step    = std::trunc(std::min(5.0f * contentWin->FontRefSize, maxStep));
                ImGui::SetScrollY(contentWin, std::clamp(contentWin->Scroll.y - inputSnap.mouseWheelY * step,
                                                         0.0f, contentWin->ScrollMax.y));
            }

            // 2. Gamepad Right Stick vertical scrolling (works from both Sidebar and Content panes).
            if (!ImGui::IsAnyItemActive() &&
                !anyPopupOpen &&
                inputSnap.gamepad.connected &&
                std::fabs(inputSnap.gamepad.rightStickY) > 0.05f) {
                const float dt    = (disp.deltaSec > 0.0f && disp.deltaSec < 0.25f) ? disp.deltaSec : (1.0f / 60.0f);
                const float speed = std::max(140.0f, contentWin->FontRefSize * 28.0f);
                ImGui::SetScrollY(contentWin, std::clamp(contentWin->Scroll.y - inputSnap.gamepad.rightStickY * speed * dt,
                                                         0.0f, contentWin->ScrollMax.y));
            }

            // 3. Keyboard / D-Pad edge-scroll past trailing/leading non-focusable content.
            if (GImGui) {
                ImGuiContext& g = *GImGui;
                if (g.NavWindow == contentWin && g.NavMoveSubmitted && g.ActiveId == 0 && !anyPopupOpen) {
                    const bool isEdgeDirMove =
                        ((g.NavMoveFlags & (ImGuiNavMoveFlags_IsPageMove | ImGuiNavMoveFlags_IsTabbing)) == 0) &&
                        g.NavMoveResultLocal.ID == 0 &&
                        g.NavMoveResultOther.ID == 0;
                    if (isEdgeDirMove) {
                        const float edgeStep = std::max(contentWin->FontRefSize * 3.5f,
                                                        contentWin->InnerRect.GetHeight() * 0.14f);
                        if (g.NavMoveDir == ImGuiDir_Down && contentWin->Scroll.y < contentWin->ScrollMax.y) {
                            ImGui::SetScrollY(contentWin, std::min(contentWin->ScrollMax.y, contentWin->Scroll.y + edgeStep));
                        } else if (g.NavMoveDir == ImGuiDir_Up && contentWin->Scroll.y > 0.0f) {
                            ImGui::SetScrollY(contentWin, std::max(0.0f, contentWin->Scroll.y - edgeStep));
                        }
                    } else if ((g.NavMoveFlags & ImGuiNavMoveFlags_IsPageMove) != 0 &&
                               (g.NavMoveResultLocal.ID == 0 || g.NavMoveResultLocal.ID == g.NavId) &&
                               (g.NavMoveResultLocalVisible.ID == 0 || g.NavMoveResultLocalVisible.ID == g.NavId) &&
                               g.NavMoveResultOther.ID == 0) {
                        const float pageStep = std::max(contentWin->FontRefSize * 6.0f,
                                                        contentWin->InnerRect.GetHeight() * 0.80f);
                        if (g.NavMoveClipDir == ImGuiDir_Down) {
                            ImGui::NavMoveRequestCancel();
                            if (contentWin->Scroll.y < contentWin->ScrollMax.y) {
                                ImGui::SetScrollY(contentWin, std::min(contentWin->ScrollMax.y, contentWin->Scroll.y + pageStep));
                            }
                        } else if (g.NavMoveClipDir == ImGuiDir_Up) {
                            ImGui::NavMoveRequestCancel();
                            if (contentWin->Scroll.y > 0.0f) {
                                ImGui::SetScrollY(contentWin, std::max(0.0f, contentWin->Scroll.y - pageStep));
                            }
                        }
                    }
                }
            }
        }

        ImGui::PopStyleColor();
    }
    ImGui::EndChild();
    ImGui::PopStyleColor();

    ui.lastRenderedTab = activeTab;

    ImGui::End();
    ImGui::PopStyleColor(pushedStyleCols);
    ui.wasOpenLastFrame = !pinnedReadOnly;
}

} // namespace mhw_overlay
