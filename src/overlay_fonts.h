#pragma once
// ============================================================================
//  Shared CJK + Latin Font Atlas & DPI/UI-Scale Manager for mhw_overlay.dll.
//  Strictly CRT heap only; rebuilds strictly between frames after WaitForIdle().
// ============================================================================

#include "overlay_backend.h"

namespace mhw_overlay {

// Computes effective UI scale from FontConfig (auto from backbufferHeight / 1080,
// or clamped user override when userUiScale > 0).
float ComputeEffectiveUiScale(const FontConfig& cfg) noexcept;

// Initializes the default unscaled dark overlay style after ImGui::CreateContext().
void InitOverlayBaseStyle() noexcept;

// Captures the current (unscaled) ImGui::GetStyle() as the baseline used when
// rescaling across DPI / UI-scale changes (e.g. right after ApplyOverlayHubStyle()).
void CaptureOverlayBaseStyle() noexcept;

// Ensures the shared CJK font atlas matches `cfg`.
// Must be called strictly BETWEEN frames (before ImGui::NewFrame()).
// If a rebuild is required and `backendForWaitIdle != nullptr`, calls
// `backendForWaitIdle->WaitForIdle()` prior to tearing down the old atlas.
bool EnsureFontAtlas(const FontConfig& cfg,
                     IOverlayBackend* backendForWaitIdle,
                     FontAtlasPixels& outPixels,
                     bool& outRebuilt,
                     float& outEffectiveScale) noexcept;

// Returns the currently built font atlas pixel view (valid until next rebuild/reset).
FontAtlasPixels GetCurrentFontAtlasPixels() noexcept;

// Resets internal font manager tracking state on context teardown.
void ResetFontManager() noexcept;

} // namespace mhw_overlay
