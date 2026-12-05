#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#include "overlay_fonts.h"

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>

#include "imgui.h"

namespace mhw_overlay {
namespace {

bool            g_hasBaseStyle   = false;
ImGuiStyle      g_baseStyle{};
bool            g_atlasBuilt     = false;
float           g_builtFontPx    = 0.0f;
float           g_builtUiScale   = 1.0f;
FontAtlasPixels g_currentPixels{};

bool FileExistsA(const char* path) noexcept {
    if (!path || !path[0]) return false;
    const DWORD attrs = ::GetFileAttributesA(path);
    return (attrs != INVALID_FILE_ATTRIBUTES) && ((attrs & FILE_ATTRIBUTE_DIRECTORY) == 0U);
}

std::string GetWindowsFontsDir() {
    char winDir[MAX_PATH]{};
    const UINT len = ::GetWindowsDirectoryA(winDir, static_cast<UINT>(sizeof(winDir)));
    std::string dir = (len > 0U && len < sizeof(winDir)) ? std::string(winDir, len) : std::string("C:\\Windows");
    if (!dir.empty() && dir.back() != '\\' && dir.back() != '/') {
        dir.push_back('\\');
    }
    dir += "Fonts\\";
    return dir;
}

std::string FindFirstExistingFont(const std::string& fontsDir,
                                  const char* const* candidates,
                                  std::size_t count) {
    for (std::size_t i = 0U; i < count; ++i) {
        std::string full = fontsDir + candidates[i];
        if (FileExistsA(full.c_str())) {
            return full;
        }
    }
    return {};
}

void SetupDefaultOverlayStyle(ImGuiStyle& st) noexcept {
    ImGui::StyleColorsDark(&st);
    st.WindowRounding    = 6.0f;
    st.ChildRounding     = 4.0f;
    st.FrameRounding     = 4.0f;
    st.PopupRounding     = 5.0f;
    st.ScrollbarRounding = 4.0f;
    st.GrabRounding      = 4.0f;
    st.TabRounding       = 4.0f;
    st.WindowBorderSize  = 1.0f;
    st.FrameBorderSize   = 0.0f;
    st.WindowPadding     = ImVec2(10.0f, 8.0f);
    st.FramePadding      = ImVec2(7.0f, 4.0f);
    st.ItemSpacing       = ImVec2(8.0f, 5.0f);
    st.ItemInnerSpacing  = ImVec2(5.0f, 4.0f);

    ImVec4* c = st.Colors;
    c[ImGuiCol_WindowBg]         = ImVec4(0.06f, 0.08f, 0.11f, 0.90f);
    c[ImGuiCol_ChildBg]          = ImVec4(0.08f, 0.10f, 0.14f, 0.72f);
    c[ImGuiCol_PopupBg]          = ImVec4(0.07f, 0.09f, 0.13f, 0.96f);
    c[ImGuiCol_Border]           = ImVec4(0.24f, 0.34f, 0.46f, 0.55f);
    c[ImGuiCol_TitleBg]          = ImVec4(0.08f, 0.12f, 0.18f, 0.95f);
    c[ImGuiCol_TitleBgActive]    = ImVec4(0.11f, 0.20f, 0.31f, 0.98f);
    c[ImGuiCol_FrameBg]          = ImVec4(0.12f, 0.16f, 0.22f, 0.85f);
    c[ImGuiCol_FrameBgHovered]   = ImVec4(0.18f, 0.26f, 0.36f, 0.92f);
    c[ImGuiCol_FrameBgActive]    = ImVec4(0.22f, 0.34f, 0.48f, 1.00f);
    c[ImGuiCol_Button]           = ImVec4(0.16f, 0.25f, 0.36f, 0.90f);
    c[ImGuiCol_ButtonHovered]    = ImVec4(0.22f, 0.36f, 0.52f, 1.00f);
    c[ImGuiCol_ButtonActive]     = ImVec4(0.18f, 0.42f, 0.64f, 1.00f);
    c[ImGuiCol_Header]           = ImVec4(0.16f, 0.27f, 0.39f, 0.78f);
    c[ImGuiCol_HeaderHovered]    = ImVec4(0.22f, 0.38f, 0.54f, 0.92f);
    c[ImGuiCol_HeaderActive]     = ImVec4(0.25f, 0.45f, 0.66f, 1.00f);
    c[ImGuiCol_Tab]              = ImVec4(0.10f, 0.16f, 0.23f, 0.90f);
    c[ImGuiCol_TabHovered]       = ImVec4(0.22f, 0.38f, 0.54f, 0.95f);
    c[ImGuiCol_TabSelected]      = ImVec4(0.18f, 0.34f, 0.50f, 1.00f);
    c[ImGuiCol_CheckMark]        = ImVec4(0.42f, 0.78f, 1.00f, 1.00f);
    c[ImGuiCol_SliderGrab]       = ImVec4(0.32f, 0.64f, 0.92f, 0.95f);
    c[ImGuiCol_SliderGrabActive] = ImVec4(0.48f, 0.80f, 1.00f, 1.00f);
}

} // namespace

float ComputeEffectiveUiScale(const FontConfig& cfg) noexcept {
    if (cfg.userUiScale > 0.0f) {
        return std::clamp(cfg.userUiScale, 0.50f, 3.00f);
    }
    const float bbH = (cfg.backbufferHeight > 0U) ? static_cast<float>(cfg.backbufferHeight) : 1080.0f;
    const float autoScale = std::clamp(bbH / 1080.0f, 0.85f, 2.50f);
    return autoScale;
}

void InitOverlayBaseStyle() noexcept {
    if (!ImGui::GetCurrentContext()) return;
    SetupDefaultOverlayStyle(ImGui::GetStyle());
    g_hasBaseStyle = false; // Capture after caller finishes theme customization (e.g. ApplyOverlayHubStyle)
}

void CaptureOverlayBaseStyle() noexcept {
    if (!ImGui::GetCurrentContext()) return;
    g_baseStyle    = ImGui::GetStyle();
    g_hasBaseStyle = true;
}

bool EnsureFontAtlas(const FontConfig& cfg,
                     IOverlayBackend* backendForWaitIdle,
                     FontAtlasPixels& outPixels,
                     bool& outRebuilt,
                     float& outEffectiveScale) noexcept {
    outRebuilt = false;
    outEffectiveScale = ComputeEffectiveUiScale(cfg);

    if (!ImGui::GetCurrentContext()) {
        outPixels = FontAtlasPixels{};
        return false;
    }

    const float basePx = (cfg.baseSizePx >= 10.0f && cfg.baseSizePx <= 48.0f) ? cfg.baseSizePx : 16.0f;
    const float targetPx = std::clamp(std::round(basePx * outEffectiveScale), 12.0f, 48.0f);

    if (g_atlasBuilt && g_currentPixels.rgba32 != nullptr &&
        std::fabs(targetPx - g_builtFontPx) < 0.5f &&
        std::fabs(outEffectiveScale - g_builtUiScale) < 0.02f) {
        outPixels = g_currentPixels;
        return true;
    }

    // Strictly wait for GPU idle before rebuilding the font atlas (essential on DX12!).
    if (backendForWaitIdle != nullptr) {
        backendForWaitIdle->WaitForIdle();
    }

    ImGuiIO& io = ImGui::GetIO();
    if (!g_hasBaseStyle) {
        CaptureOverlayBaseStyle();
    }

    // Re-apply unscaled base style (preserving colors), then scale cleanly to avoid compounding.
    ImGuiStyle& curStyle = ImGui::GetStyle();
    curStyle = g_baseStyle;
    curStyle.ScaleAllSizes(outEffectiveScale);

    io.Fonts->Clear();

    const std::string fontsDir = GetWindowsFontsDir();
    static constexpr const char* kLatinCandidates[] = {
        "segoeui.ttf",
        "arial.ttf",
        "tahoma.ttf",
    };
    static constexpr const char* kCjkCandidates[] = {
        "msyh.ttc",
        "msyh.ttf",
        "simhei.ttf",
        "msyhl.ttc",
        "simsun.ttc",
    };

    const std::string latinPath = FindFirstExistingFont(fontsDir, kLatinCandidates, 3U);
    const std::string cjkPath   = FindFirstExistingFont(fontsDir, kCjkCandidates, 5U);

    ImFont* primaryFont = nullptr;

    if (!latinPath.empty()) {
        ImFontConfig baseCfg{};
        baseCfg.OversampleH = 2;
        baseCfg.OversampleV = 1;
        baseCfg.PixelSnapH  = true;
        primaryFont = io.Fonts->AddFontFromFileTTF(
            latinPath.c_str(), targetPx, &baseCfg, io.Fonts->GetGlyphRangesDefault());
    }

    if (!cjkPath.empty()) {
        ImFontConfig cjkCfg{};
        cjkCfg.OversampleH = 2;
        cjkCfg.OversampleV = 1;
        cjkCfg.PixelSnapH  = true;
        if (primaryFont != nullptr) {
            cjkCfg.MergeMode = true;
            io.Fonts->AddFontFromFileTTF(
                cjkPath.c_str(), targetPx, &cjkCfg, io.Fonts->GetGlyphRangesChineseSimplifiedCommon());
        } else {
            primaryFont = io.Fonts->AddFontFromFileTTF(
                cjkPath.c_str(), targetPx, &cjkCfg, io.Fonts->GetGlyphRangesChineseSimplifiedCommon());
        }
    }

    if (primaryFont == nullptr) {
        ImFontConfig defCfg{};
        defCfg.SizePixels = targetPx;
        primaryFont = io.Fonts->AddFontDefault(&defCfg);
    }

    io.FontDefault = primaryFont;
    io.FontGlobalScale = 1.0f;

    unsigned char* pixels = nullptr;
    int width = 0;
    int height = 0;
    io.Fonts->GetTexDataAsRGBA32(&pixels, &width, &height);
    if (!pixels || width <= 0 || height <= 0) {
        g_atlasBuilt = false;
        g_currentPixels = FontAtlasPixels{};
        outPixels = g_currentPixels;
        return false;
    }

    g_atlasBuilt   = true;
    g_builtFontPx  = targetPx;
    g_builtUiScale = outEffectiveScale;
    g_currentPixels.rgba32     = pixels;
    g_currentPixels.width      = width;
    g_currentPixels.height     = height;
    g_currentPixels.generation = g_currentPixels.generation + 1U;

    outPixels  = g_currentPixels;
    outRebuilt = true;
    return true;
}

FontAtlasPixels GetCurrentFontAtlasPixels() noexcept {
    return g_currentPixels;
}

void ResetFontManager() noexcept {
    g_atlasBuilt    = false;
    g_builtFontPx   = 0.0f;
    g_builtUiScale  = 1.0f;
    g_currentPixels = FontAtlasPixels{};
    g_hasBaseStyle  = false;
}

} // namespace mhw_overlay
