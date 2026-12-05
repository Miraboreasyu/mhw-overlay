// ============================================================================
//  overlay_api_draw.cpp -- Pure-2D MhwOverlayDrawApi bridge to ImDrawList
//  Strict null-safety, zero C++ exceptions across C ABI, zero 3D/camera logic.
// ============================================================================
#include "overlay_backend.h"

#include "imgui.h"
#include "imgui_internal.h"

#include <cfloat>
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace mhw_overlay {
namespace {

static_assert(sizeof(MhwOvlVec2) == sizeof(ImVec2), "MhwOvlVec2 size must match ImVec2");
static_assert(offsetof(MhwOvlVec2, x) == offsetof(ImVec2, x), "MhwOvlVec2::x offset mismatch");
static_assert(offsetof(MhwOvlVec2, y) == offsetof(ImVec2, y), "MhwOvlVec2::y offset mismatch");

inline ImVec2 ToImVec2(MhwOvlVec2 v) noexcept {
    return ImVec2(v.x, v.y);
}

inline ImDrawList* ResolveDrawList(uint32_t target) noexcept {
    if (ImGui::GetCurrentContext() == nullptr) {
        return nullptr;
    }
    switch (target) {
        case kMhwOverlayDrawTargetBackground:
            return ImGui::GetBackgroundDrawList();
        case kMhwOverlayDrawTargetForeground:
            return ImGui::GetForegroundDrawList();
        case kMhwOverlayDrawTargetWindow:
        default: {
            ImGuiWindow* win = ImGui::GetCurrentWindowRead();
            return win ? win->DrawList : nullptr;
        }
    }
}

void MHW_OVERLAY_CALL Draw_AddLine(uint32_t target,
                                   MhwOvlVec2 p1,
                                   MhwOvlVec2 p2,
                                   MhwOvlCol32 col,
                                   float thickness) {
    ImDrawList* dl = ResolveDrawList(target);
    if (!dl) return;
    try {
        dl->AddLine(ToImVec2(p1), ToImVec2(p2), col, thickness > 0.0f ? thickness : 1.0f);
    } catch (...) {}
}

void MHW_OVERLAY_CALL Draw_AddPolyline(uint32_t target,
                                       const MhwOvlVec2* pts,
                                       int32_t count,
                                       MhwOvlCol32 col,
                                       bool closed,
                                       float thickness) {
    if (!pts || count < 2) return;
    ImDrawList* dl = ResolveDrawList(target);
    if (!dl) return;
    try {
        const ImDrawFlags flags = closed ? ImDrawFlags_Closed : ImDrawFlags_None;
        dl->AddPolyline(reinterpret_cast<const ImVec2*>(pts),
                        static_cast<int>(count),
                        col,
                        flags,
                        thickness > 0.0f ? thickness : 1.0f);
    } catch (...) {}
}

void MHW_OVERLAY_CALL Draw_AddRect(uint32_t target,
                                   MhwOvlVec2 pMin,
                                   MhwOvlVec2 pMax,
                                   MhwOvlCol32 col,
                                   float rounding,
                                   float thickness) {
    ImDrawList* dl = ResolveDrawList(target);
    if (!dl) return;
    try {
        dl->AddRect(ToImVec2(pMin),
                    ToImVec2(pMax),
                    col,
                    rounding > 0.0f ? rounding : 0.0f,
                    ImDrawFlags_None,
                    thickness > 0.0f ? thickness : 1.0f);
    } catch (...) {}
}

void MHW_OVERLAY_CALL Draw_AddRectFilled(uint32_t target,
                                         MhwOvlVec2 pMin,
                                         MhwOvlVec2 pMax,
                                         MhwOvlCol32 col,
                                         float rounding) {
    ImDrawList* dl = ResolveDrawList(target);
    if (!dl) return;
    try {
        dl->AddRectFilled(ToImVec2(pMin),
                          ToImVec2(pMax),
                          col,
                          rounding > 0.0f ? rounding : 0.0f,
                          ImDrawFlags_None);
    } catch (...) {}
}

void MHW_OVERLAY_CALL Draw_AddRectFilledMultiColor(uint32_t target,
                                                   MhwOvlVec2 pMin,
                                                   MhwOvlVec2 pMax,
                                                   MhwOvlCol32 colUL,
                                                   MhwOvlCol32 colUR,
                                                   MhwOvlCol32 colBR,
                                                   MhwOvlCol32 colBL) {
    ImDrawList* dl = ResolveDrawList(target);
    if (!dl) return;
    try {
        dl->AddRectFilledMultiColor(ToImVec2(pMin), ToImVec2(pMax), colUL, colUR, colBR, colBL);
    } catch (...) {}
}

void MHW_OVERLAY_CALL Draw_AddCircle(uint32_t target,
                                     MhwOvlVec2 center,
                                     float radius,
                                     MhwOvlCol32 col,
                                     int32_t segments,
                                     float thickness) {
    if (!(radius > 0.0f)) return;
    ImDrawList* dl = ResolveDrawList(target);
    if (!dl) return;
    try {
        dl->AddCircle(ToImVec2(center),
                      radius,
                      col,
                      segments > 0 ? static_cast<int>(segments) : 0,
                      thickness > 0.0f ? thickness : 1.0f);
    } catch (...) {}
}

void MHW_OVERLAY_CALL Draw_AddCircleFilled(uint32_t target,
                                           MhwOvlVec2 center,
                                           float radius,
                                           MhwOvlCol32 col,
                                           int32_t segments) {
    if (!(radius > 0.0f)) return;
    ImDrawList* dl = ResolveDrawList(target);
    if (!dl) return;
    try {
        dl->AddCircleFilled(ToImVec2(center),
                            radius,
                            col,
                            segments > 0 ? static_cast<int>(segments) : 0);
    } catch (...) {}
}

void MHW_OVERLAY_CALL Draw_AddTriangleFilled(uint32_t target,
                                             MhwOvlVec2 p1,
                                             MhwOvlVec2 p2,
                                             MhwOvlVec2 p3,
                                             MhwOvlCol32 col) {
    ImDrawList* dl = ResolveDrawList(target);
    if (!dl) return;
    try {
        dl->AddTriangleFilled(ToImVec2(p1), ToImVec2(p2), ToImVec2(p3), col);
    } catch (...) {}
}

void MHW_OVERLAY_CALL Draw_AddConvexPolyFilled(uint32_t target,
                                               const MhwOvlVec2* pts,
                                               int32_t count,
                                               MhwOvlCol32 col) {
    if (!pts || count < 3) return;
    ImDrawList* dl = ResolveDrawList(target);
    if (!dl) return;
    try {
        dl->AddConvexPolyFilled(reinterpret_cast<const ImVec2*>(pts), static_cast<int>(count), col);
    } catch (...) {}
}

void MHW_OVERLAY_CALL Draw_AddText(uint32_t target,
                                   MhwOvlVec2 pos,
                                   float fontSizePx,
                                   MhwOvlCol32 col,
                                   const char* text) {
    if (!text || text[0] == '\0') return;
    ImDrawList* dl = ResolveDrawList(target);
    if (!dl) return;
    try {
        ImFont* font = ImGui::GetFont();
        const float sz = (fontSizePx > 0.0f) ? fontSizePx : ImGui::GetFontSize();
        dl->AddText(font, sz, ToImVec2(pos), col, text);
    } catch (...) {}
}

void MHW_OVERLAY_CALL Draw_AddTextOutlined(uint32_t target,
                                           MhwOvlVec2 pos,
                                           float fontSizePx,
                                           MhwOvlCol32 col,
                                           MhwOvlCol32 outlineCol,
                                           float shadowOffsetPx,
                                           uint32_t textFlags,
                                           const char* text) {
    if (!text || text[0] == '\0') return;
    ImDrawList* dl = ResolveDrawList(target);
    if (!dl) return;
    try {
        ImFont* font = ImGui::GetFont();
        const float sz = (fontSizePx > 0.0f) ? fontSizePx : ImGui::GetFontSize();

        ImVec2 drawPos = ToImVec2(pos);
        const bool needMeasure = (textFlags & (kMhwOverlayTextFlagCenterX |
                                               kMhwOverlayTextFlagRightAlign |
                                               kMhwOverlayTextFlagCenterY)) != 0U;
        if (needMeasure) {
            const ImVec2 textSz = font ? font->CalcTextSizeA(sz, FLT_MAX, 0.0f, text)
                                       : ImGui::CalcTextSize(text);
            if (textFlags & kMhwOverlayTextFlagCenterX) {
                drawPos.x -= textSz.x * 0.5f;
            } else if (textFlags & kMhwOverlayTextFlagRightAlign) {
                drawPos.x -= textSz.x;
            }
            if (textFlags & kMhwOverlayTextFlagCenterY) {
                drawPos.y -= textSz.y * 0.5f;
            }
        }
        drawPos.x = std::floor(drawPos.x + 0.5f);
        drawPos.y = std::floor(drawPos.y + 0.5f);

        const MhwOvlCol32 effOutline = (outlineCol != 0U) ? outlineCol : MHW_OVL_COL32(0, 0, 0, 224);
        const bool wantShadow  = (textFlags & kMhwOverlayTextFlagDropShadow) != 0U;
        const bool wantOutline = (textFlags & kMhwOverlayTextFlagOutline) != 0U || !wantShadow;

        if (wantShadow) {
            const float off = (shadowOffsetPx > 0.0f) ? shadowOffsetPx : 1.5f;
            dl->AddText(font, sz, ImVec2(drawPos.x + off, drawPos.y + off), effOutline, text);
        }
        if (wantOutline) {
            const float off = (shadowOffsetPx > 0.0f) ? shadowOffsetPx : 1.0f;
            // Crisp 4-direction dark outline for readability over bright HDR fire/snow.
            dl->AddText(font, sz, ImVec2(drawPos.x - off, drawPos.y),       effOutline, text);
            dl->AddText(font, sz, ImVec2(drawPos.x + off, drawPos.y),       effOutline, text);
            dl->AddText(font, sz, ImVec2(drawPos.x,       drawPos.y - off), effOutline, text);
            dl->AddText(font, sz, ImVec2(drawPos.x,       drawPos.y + off), effOutline, text);
        }
        dl->AddText(font, sz, drawPos, col, text);
    } catch (...) {}
}

void MHW_OVERLAY_CALL Draw_AddImage(uint32_t target,
                                    MhwOverlayTexHandle tex,
                                    MhwOvlVec2 pMin,
                                    MhwOvlVec2 pMax,
                                    MhwOvlVec2 uv0,
                                    MhwOvlVec2 uv1,
                                    MhwOvlCol32 tintCol,
                                    float rounding) {
    const uint64_t tid = ResolveImTextureId(tex);
    if (tid == 0U) return;
    ImDrawList* dl = ResolveDrawList(target);
    if (!dl) return;
    try {
        const MhwOvlCol32 tint = (tintCol != 0U) ? tintCol : IM_COL32_WHITE;
        if (rounding > 0.0f) {
            dl->AddImageRounded(static_cast<ImTextureID>(tid),
                                ToImVec2(pMin),
                                ToImVec2(pMax),
                                ToImVec2(uv0),
                                ToImVec2(uv1),
                                tint,
                                rounding,
                                ImDrawFlags_RoundCornersAll);
        } else {
            dl->AddImage(static_cast<ImTextureID>(tid),
                         ToImVec2(pMin),
                         ToImVec2(pMax),
                         ToImVec2(uv0),
                         ToImVec2(uv1),
                         tint);
        }
    } catch (...) {}
}

void MHW_OVERLAY_CALL Draw_PushClipRect(uint32_t target,
                                        MhwOvlVec2 pMin,
                                        MhwOvlVec2 pMax,
                                        bool intersectWithCurrent) {
    ImDrawList* dl = ResolveDrawList(target);
    if (!dl) return;
    try {
        dl->PushClipRect(ToImVec2(pMin), ToImVec2(pMax), intersectWithCurrent);
    } catch (...) {}
}

void MHW_OVERLAY_CALL Draw_PopClipRect(uint32_t target) {
    ImDrawList* dl = ResolveDrawList(target);
    if (!dl) return;
    try {
        if (dl->_ClipRectStack.Size > 1) {
            dl->PopClipRect();
        }
    } catch (...) {}
}

const MhwOverlayDrawApi g_drawApiTable = {
    static_cast<uint32_t>(sizeof(MhwOverlayDrawApi)),
    0U,
    &Draw_AddLine,
    &Draw_AddPolyline,
    &Draw_AddRect,
    &Draw_AddRectFilled,
    &Draw_AddRectFilledMultiColor,
    &Draw_AddCircle,
    &Draw_AddCircleFilled,
    &Draw_AddTriangleFilled,
    &Draw_AddConvexPolyFilled,
    &Draw_AddText,
    &Draw_AddTextOutlined,
    &Draw_AddImage,
    &Draw_PushClipRect,
    &Draw_PopClipRect
};

} // namespace

const MhwOverlayDrawApi* GetDrawApiTable() {
    return &g_drawApiTable;
}

} // namespace mhw_overlay
