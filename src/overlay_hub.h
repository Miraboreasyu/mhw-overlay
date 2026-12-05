#pragma once

/*
 * overlay_hub.h -- Unified Overlay Edge-Docked Drawer (Left / Right / Bottom)
 *                  with Interactive Focus Mode & Pinned Read-Only HUD Mode
 *
 * Keyboard + Gamepad navigation ONLY (ImGuiConfigFlags_NoMouse):
 *  - Slim vertical tab rail: mod-registered tabs sorted by (sortOrder, regOrder),
 *    plus the built-in "Overlay" tab pinned at the bottom.
 *  - Scrollable content pane: invokes active tab's onDrawTab or renders built-in
 *    Overlay settings (Dock Side, Panel Size %, Panel Opacity, Pin Read-Only HUD,
 *    HDR white nits, UI scale, global opacity, Clean Screenshot, always-on 2D layer
 *    toggles, Hotkeys + conflict badge, Save INI).
 *  - Pinned Read-Only Mode: when panelOpen == false && panelPinned == true && !cleanShot,
 *    renders at reduced alpha with NoInputs | NoNav so gameplay stays 100% unobstructed
 *    and controllable with zero keyboard/gamepad capture.
 *
 * Strictly CRT heap only (zero MtAllocator).
 */

#include "../include/mhw_overlay_api.h"

namespace mhw_overlay {

// Apply clean high-contrast dark theme with strong keyboard/gamepad NavCursor highlight.
// Call once after ImGui::CreateContext().
void ApplyOverlayHubStyle();

// Render the docked overlay drawer when interactive (panelOpen) or pinned read-only (panelPinned),
// hidden when CleanScreenshotMode is active.
// Call on RenderingThread inside ImGui::NewFrame() .. ImGui::Render().
void RenderOverlayHub(const MhwOverlayApi* rootApi);

} // namespace mhw_overlay
