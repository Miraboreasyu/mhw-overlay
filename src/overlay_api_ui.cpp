// ============================================================================
//  overlay_api_ui.cpp -- Pure-C MhwOverlayUiApi bridge to Dear ImGui v1.91.9b
//  Keyboard + Gamepad tab-internal UI (zero floating window / mouse bloat).
//  Strict null-safety, zero C++ exceptions across C ABI, zero MtAllocator.
// ============================================================================
#include "overlay_backend.h"
#include "overlay_state.h"

#include "imgui.h"
#include "imgui_internal.h"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdint>

namespace mhw_overlay {
namespace {

inline bool HasContext() noexcept {
    return ImGui::GetCurrentContext() != nullptr;
}

inline ImVec2 ToImVec2(MhwOvlVec2 v) noexcept {
    return ImVec2(v.x, v.y);
}

inline MhwOvlVec2 FromImVec2(ImVec2 v) noexcept {
    MhwOvlVec2 r;
    r.x = v.x;
    r.y = v.y;
    return r;
}

inline ImVec4 ToImVec4(MhwOvlCol32 col) noexcept {
    return ImGui::ColorConvertU32ToFloat4(col);
}

inline const char* SafeStr(const char* s, const char* fallback = "") noexcept {
    return s ? s : fallback;
}

inline ImGuiWindowFlags MapWinFlags(uint32_t f) noexcept {
    ImGuiWindowFlags out = ImGuiWindowFlags_None;
    if (f & kMhwOvlWinFlagNoScrollbar)         out |= ImGuiWindowFlags_NoScrollbar;
    if (f & kMhwOvlWinFlagAlwaysAutoResize)    out |= ImGuiWindowFlags_AlwaysAutoResize;
    if (f & kMhwOvlWinFlagNoBackground)        out |= ImGuiWindowFlags_NoBackground;
    if (f & kMhwOvlWinFlagHorizontalScrollbar) out |= ImGuiWindowFlags_HorizontalScrollbar;
    if (f & kMhwOvlWinFlagNoNavInputs)         out |= ImGuiWindowFlags_NoNav;
    return out;
}

inline ImGuiChildFlags MapChildFlags(uint32_t f) noexcept {
    ImGuiChildFlags out = ImGuiChildFlags_None;
    if (f & kMhwOvlChildFlagBorders)                out |= ImGuiChildFlags_Borders;
    if (f & kMhwOvlChildFlagAlwaysUseWindowPadding) out |= ImGuiChildFlags_AlwaysUseWindowPadding;
    if (f & kMhwOvlChildFlagAutoResizeX)            out |= ImGuiChildFlags_AutoResizeX;
    if (f & kMhwOvlChildFlagAutoResizeY)            out |= ImGuiChildFlags_AutoResizeY;
    return out;
}

inline ImGuiInputTextFlags MapInputTextFlags(uint32_t f) noexcept {
    ImGuiInputTextFlags out = ImGuiInputTextFlags_None;
    if (f & kMhwOvlInputTextCharsDecimal)     out |= ImGuiInputTextFlags_CharsDecimal;
    if (f & kMhwOvlInputTextCharsHexadecimal) out |= ImGuiInputTextFlags_CharsHexadecimal;
    if (f & kMhwOvlInputTextCharsNoBlank)     out |= ImGuiInputTextFlags_CharsNoBlank;
    if (f & kMhwOvlInputTextAutoSelectAll)    out |= ImGuiInputTextFlags_AutoSelectAll;
    if (f & kMhwOvlInputTextEnterReturnsTrue) out |= ImGuiInputTextFlags_EnterReturnsTrue;
    if (f & kMhwOvlInputTextReadOnly)         out |= ImGuiInputTextFlags_ReadOnly;
    if (f & kMhwOvlInputTextPassword)         out |= ImGuiInputTextFlags_Password;
    return out;
}

inline ImGuiSelectableFlags MapSelectableFlags(uint32_t f) noexcept {
    ImGuiSelectableFlags out = ImGuiSelectableFlags_None;
    if (f & kMhwOvlSelectableNoAutoClosePopups) out |= ImGuiSelectableFlags_NoAutoClosePopups;
    if (f & kMhwOvlSelectableSpanAllColumns)    out |= ImGuiSelectableFlags_SpanAllColumns;
    if (f & kMhwOvlSelectableDisabled)          out |= ImGuiSelectableFlags_Disabled;
    return out;
}

inline ImGuiTreeNodeFlags MapTreeNodeFlags(uint32_t f) noexcept {
    ImGuiTreeNodeFlags out = ImGuiTreeNodeFlags_None;
    if (f & kMhwOvlTreeNodeSelected)       out |= ImGuiTreeNodeFlags_Selected;
    if (f & kMhwOvlTreeNodeFramed)         out |= ImGuiTreeNodeFlags_Framed;
    if (f & kMhwOvlTreeNodeDefaultOpen)    out |= ImGuiTreeNodeFlags_DefaultOpen;
    if (f & kMhwOvlTreeNodeLeaf)           out |= ImGuiTreeNodeFlags_Leaf;
    if (f & kMhwOvlTreeNodeBullet)         out |= ImGuiTreeNodeFlags_Bullet;
    if (f & kMhwOvlTreeNodeSpanAvailWidth) out |= ImGuiTreeNodeFlags_SpanAvailWidth;
    return out;
}

inline ImGuiTableFlags MapTableFlags(uint32_t f) noexcept {
    ImGuiTableFlags out = ImGuiTableFlags_None;
    if (f & kMhwOvlTableRowBg)              out |= ImGuiTableFlags_RowBg;
    if (f & kMhwOvlTableBordersInnerH)      out |= ImGuiTableFlags_BordersInnerH;
    if (f & kMhwOvlTableBordersOuterH)      out |= ImGuiTableFlags_BordersOuterH;
    if (f & kMhwOvlTableBordersInnerV)      out |= ImGuiTableFlags_BordersInnerV;
    if (f & kMhwOvlTableBordersOuterV)      out |= ImGuiTableFlags_BordersOuterV;
    if (f & kMhwOvlTableSizingFixedFit)     out |= ImGuiTableFlags_SizingFixedFit;
    if (f & kMhwOvlTableSizingStretchProp)  out |= ImGuiTableFlags_SizingStretchProp;
    if (f & kMhwOvlTableSizingStretchSame)  out |= ImGuiTableFlags_SizingStretchSame;
    if (f & kMhwOvlTableScrollX)            out |= ImGuiTableFlags_ScrollX;
    if (f & kMhwOvlTableScrollY)            out |= ImGuiTableFlags_ScrollY;
    if (f & kMhwOvlTableNoHostExtendX)      out |= ImGuiTableFlags_NoHostExtendX;
    if (f & kMhwOvlTablePadOuterX)          out |= ImGuiTableFlags_PadOuterX;
    return out;
}

inline ImGuiTableColumnFlags MapTableColFlags(uint32_t f) noexcept {
    ImGuiTableColumnFlags out = ImGuiTableColumnFlags_None;
    if (f & kMhwOvlTableColWidthStretch) out |= ImGuiTableColumnFlags_WidthStretch;
    if (f & kMhwOvlTableColWidthFixed)   out |= ImGuiTableColumnFlags_WidthFixed;
    if (f & kMhwOvlTableColNoHide)       out |= ImGuiTableColumnFlags_NoHide;
    return out;
}

inline ImGuiTableBgTarget MapTableBgTarget(uint32_t t) noexcept {
    switch (t) {
        case kMhwOvlTableBgRowBg0: return ImGuiTableBgTarget_RowBg0;
        case kMhwOvlTableBgRowBg1: return ImGuiTableBgTarget_RowBg1;
        case kMhwOvlTableBgCellBg: return ImGuiTableBgTarget_CellBg;
        default:                   return ImGuiTableBgTarget_None;
    }
}

inline int MapStyleCol(uint32_t c) noexcept {
    switch (c) {
        case kMhwOvlColText:            return ImGuiCol_Text;
        case kMhwOvlColTextDisabled:    return ImGuiCol_TextDisabled;
        case kMhwOvlColWindowBg:        return ImGuiCol_WindowBg;
        case kMhwOvlColChildBg:         return ImGuiCol_ChildBg;
        case kMhwOvlColPopupBg:         return ImGuiCol_PopupBg;
        case kMhwOvlColBorder:          return ImGuiCol_Border;
        case kMhwOvlColFrameBg:         return ImGuiCol_FrameBg;
        case kMhwOvlColFrameBgHovered:  return ImGuiCol_FrameBgHovered;
        case kMhwOvlColFrameBgActive:   return ImGuiCol_FrameBgActive;
        case kMhwOvlColTitleBg:         return ImGuiCol_TitleBg;
        case kMhwOvlColTitleBgActive:   return ImGuiCol_TitleBgActive;
        case kMhwOvlColButton:          return ImGuiCol_Button;
        case kMhwOvlColButtonHovered:   return ImGuiCol_ButtonHovered;
        case kMhwOvlColButtonActive:    return ImGuiCol_ButtonActive;
        case kMhwOvlColHeader:          return ImGuiCol_Header;
        case kMhwOvlColHeaderHovered:   return ImGuiCol_HeaderHovered;
        case kMhwOvlColHeaderActive:    return ImGuiCol_HeaderActive;
        case kMhwOvlColSeparator:       return ImGuiCol_Separator;
        case kMhwOvlColSliderGrab:      return ImGuiCol_SliderGrab;
        case kMhwOvlColSliderGrabActive:return ImGuiCol_SliderGrabActive;
        case kMhwOvlColCheckMark:       return ImGuiCol_CheckMark;
        case kMhwOvlColTab:             return ImGuiCol_Tab;
        case kMhwOvlColTabHovered:      return ImGuiCol_TabHovered;
        case kMhwOvlColTabActive:       return ImGuiCol_TabSelected;
        case kMhwOvlColPlotHistogram:   return ImGuiCol_PlotHistogram;
        case kMhwOvlColTableRowBg:      return ImGuiCol_TableRowBg;
        case kMhwOvlColTableRowBgAlt:   return ImGuiCol_TableRowBgAlt;
        case kMhwOvlColNavHighlight:    return ImGuiCol_NavCursor;
        default:                        return -1;
    }
}

inline int MapStyleVarFloat(uint32_t v) noexcept {
    switch (v) {
        case kMhwOvlVarAlpha:            return ImGuiStyleVar_Alpha;
        case kMhwOvlVarWindowRounding:   return ImGuiStyleVar_WindowRounding;
        case kMhwOvlVarWindowBorderSize: return ImGuiStyleVar_WindowBorderSize;
        case kMhwOvlVarChildRounding:    return ImGuiStyleVar_ChildRounding;
        case kMhwOvlVarPopupRounding:    return ImGuiStyleVar_PopupRounding;
        case kMhwOvlVarFrameRounding:    return ImGuiStyleVar_FrameRounding;
        case kMhwOvlVarFrameBorderSize:  return ImGuiStyleVar_FrameBorderSize;
        case kMhwOvlVarIndentSpacing:    return ImGuiStyleVar_IndentSpacing;
        case kMhwOvlVarScrollbarSize:    return ImGuiStyleVar_ScrollbarSize;
        case kMhwOvlVarGrabRounding:     return ImGuiStyleVar_GrabRounding;
        case kMhwOvlVarTabRounding:      return ImGuiStyleVar_TabRounding;
        default:                         return -1;
    }
}

inline int MapStyleVarVec2(uint32_t v) noexcept {
    switch (v) {
        case kMhwOvlVarWindowPadding:    return ImGuiStyleVar_WindowPadding;
        case kMhwOvlVarFramePadding:     return ImGuiStyleVar_FramePadding;
        case kMhwOvlVarItemSpacing:      return ImGuiStyleVar_ItemSpacing;
        case kMhwOvlVarItemInnerSpacing: return ImGuiStyleVar_ItemInnerSpacing;
        case kMhwOvlVarCellPadding:      return ImGuiStyleVar_CellPadding;
        default:                         return -1;
    }
}

// Nestable font scale stack per thread (RenderingThread)
constexpr int kMaxFontScaleStack = 32;
thread_local float tls_fontScaleStack[kMaxFontScaleStack] = {};
thread_local int   tls_fontScaleDepth = 0;

// Nestable direct HUD widget style stack + active layer opacity scope (RenderingThread)
constexpr int kMaxHudWidgetStack = 16;
thread_local int   tls_hudWidgetStyleVarStack[kMaxHudWidgetStack] = {};
thread_local int   tls_hudWidgetDepth = 0;
thread_local float tls_currentLayerOpacity = 1.0f;
thread_local bool  tls_inLayerCallback = false;

// ---- Child Regions & Scrolling ----

bool MHW_OVERLAY_CALL Ui_BeginChild(const char* strId, MhwOvlVec2 size, uint32_t childFlags, uint32_t winFlags) {
    if (!HasContext()) return false;
    try {
        return ImGui::BeginChild(SafeStr(strId, "##child"), ToImVec2(size), MapChildFlags(childFlags), MapWinFlags(winFlags));
    } catch (...) {
        return false;
    }
}

void MHW_OVERLAY_CALL Ui_EndChild() {
    if (!HasContext()) return;
    try { ImGui::EndChild(); } catch (...) {}
}

MhwOvlVec2 MHW_OVERLAY_CALL Ui_GetContentRegionAvail() {
    if (!HasContext()) return MhwOvlVec2{0.0f, 0.0f};
    try { return FromImVec2(ImGui::GetContentRegionAvail()); } catch (...) { return MhwOvlVec2{0.0f, 0.0f}; }
}

float MHW_OVERLAY_CALL Ui_GetScrollY() {
    if (!HasContext()) return 0.0f;
    try { return ImGui::GetScrollY(); } catch (...) { return 0.0f; }
}

void MHW_OVERLAY_CALL Ui_SetScrollY(float scrollY) {
    if (!HasContext()) return;
    try { ImGui::SetScrollY(scrollY); } catch (...) {}
}

// ---- Layout, Focus, ID & State ----

void MHW_OVERLAY_CALL Ui_SameLine(float offsetFromStartX, float spacing) {
    if (!HasContext()) return;
    try { ImGui::SameLine(offsetFromStartX, spacing); } catch (...) {}
}

void MHW_OVERLAY_CALL Ui_SameLineOrWrap(float neededWidth, bool drawSep) {
    if (!HasContext()) return;
    try {
        ImGuiWindow* win = ImGui::GetCurrentWindowRead();
        if (!win) return;
        const float spacing = ImGui::GetStyle().ItemSpacing.x;
        const float lastRight = ImGui::GetItemRectMax().x;
        const float maxRight = win->Pos.x + ImGui::GetWindowContentRegionMax().x;
        const float sepW = drawSep ? (ImGui::CalcTextSize("|").x + spacing * 2.0f) : spacing;
        if (lastRight + sepW + (neededWidth > 0.0f ? neededWidth : 0.0f) <= maxRight) {
            ImGui::SameLine(0.0f, spacing);
            if (drawSep) {
                ImGui::TextDisabled("%s", "|");
                ImGui::SameLine(0.0f, spacing);
            }
        }
    } catch (...) {}
}

void MHW_OVERLAY_CALL Ui_NewLine() {
    if (!HasContext()) return;
    try { ImGui::NewLine(); } catch (...) {}
}

void MHW_OVERLAY_CALL Ui_Spacing() {
    if (!HasContext()) return;
    try { ImGui::Spacing(); } catch (...) {}
}

void MHW_OVERLAY_CALL Ui_Separator() {
    if (!HasContext()) return;
    try { ImGui::Separator(); } catch (...) {}
}

void MHW_OVERLAY_CALL Ui_SeparatorText(const char* label) {
    if (!HasContext()) return;
    try { ImGui::SeparatorText(SafeStr(label)); } catch (...) {}
}

void MHW_OVERLAY_CALL Ui_Indent(float indentW) {
    if (!HasContext()) return;
    try { ImGui::Indent(indentW); } catch (...) {}
}

void MHW_OVERLAY_CALL Ui_Unindent(float indentW) {
    if (!HasContext()) return;
    try { ImGui::Unindent(indentW); } catch (...) {}
}

void MHW_OVERLAY_CALL Ui_BeginGroup() {
    if (!HasContext()) return;
    try { ImGui::BeginGroup(); } catch (...) {}
}

void MHW_OVERLAY_CALL Ui_EndGroup() {
    if (!HasContext()) return;
    try { ImGui::EndGroup(); } catch (...) {}
}

void MHW_OVERLAY_CALL Ui_SetNextItemWidth(float itemWidth) {
    if (!HasContext()) return;
    try { ImGui::SetNextItemWidth(itemWidth); } catch (...) {}
}

void MHW_OVERLAY_CALL Ui_AlignTextToFramePadding() {
    if (!HasContext()) return;
    try { ImGui::AlignTextToFramePadding(); } catch (...) {}
}

void MHW_OVERLAY_CALL Ui_SetKeyboardFocusHere(int32_t offset) {
    if (!HasContext()) return;
    try { ImGui::SetKeyboardFocusHere(static_cast<int>(offset)); } catch (...) {}
}

MhwOvlVec2 MHW_OVERLAY_CALL Ui_GetCursorScreenPos() {
    if (!HasContext()) return MhwOvlVec2{0.0f, 0.0f};
    try { return FromImVec2(ImGui::GetCursorScreenPos()); } catch (...) { return MhwOvlVec2{0.0f, 0.0f}; }
}

void MHW_OVERLAY_CALL Ui_SetCursorScreenPos(MhwOvlVec2 pos) {
    if (!HasContext()) return;
    try { ImGui::SetCursorScreenPos(ToImVec2(pos)); } catch (...) {}
}

MhwOvlVec2 MHW_OVERLAY_CALL Ui_CalcTextSize(const char* text, float wrapWidth) {
    if (!HasContext() || !text) return MhwOvlVec2{0.0f, 0.0f};
    try { return FromImVec2(ImGui::CalcTextSize(text, nullptr, false, wrapWidth)); } catch (...) { return MhwOvlVec2{0.0f, 0.0f}; }
}

float MHW_OVERLAY_CALL Ui_GetFrameHeight() {
    if (!HasContext()) return 0.0f;
    try { return ImGui::GetFrameHeight(); } catch (...) { return 0.0f; }
}

float MHW_OVERLAY_CALL Ui_GetTextLineHeightWithSpacing() {
    if (!HasContext()) return 0.0f;
    try { return ImGui::GetTextLineHeightWithSpacing(); } catch (...) { return 0.0f; }
}

float MHW_OVERLAY_CALL Ui_GetFontSize() {
    if (!HasContext()) return 0.0f;
    try { return ImGui::GetFontSize(); } catch (...) { return 0.0f; }
}

void MHW_OVERLAY_CALL Ui_PushIdStr(const char* strId) {
    if (!HasContext()) return;
    try { ImGui::PushID(SafeStr(strId)); } catch (...) {}
}

void MHW_OVERLAY_CALL Ui_PushIdInt(int32_t intId) {
    if (!HasContext()) return;
    try { ImGui::PushID(static_cast<int>(intId)); } catch (...) {}
}

void MHW_OVERLAY_CALL Ui_PushIdPtr(const void* ptrId) {
    if (!HasContext()) return;
    try { ImGui::PushID(ptrId); } catch (...) {}
}

void MHW_OVERLAY_CALL Ui_PopId() {
    if (!HasContext()) return;
    try { ImGui::PopID(); } catch (...) {}
}

void MHW_OVERLAY_CALL Ui_BeginDisabled(bool disabled) {
    if (!HasContext()) return;
    try { ImGui::BeginDisabled(disabled); } catch (...) {}
}

void MHW_OVERLAY_CALL Ui_EndDisabled() {
    if (!HasContext()) return;
    try { ImGui::EndDisabled(); } catch (...) {}
}

// ---- Text, Badges & Progress ----

void MHW_OVERLAY_CALL Ui_Text(const char* text) {
    if (!HasContext() || !text) return;
    try { ImGui::TextUnformatted(text); } catch (...) {}
}

void MHW_OVERLAY_CALL Ui_TextColored(MhwOvlCol32 col, const char* text) {
    if (!HasContext() || !text) return;
    try { ImGui::TextColored(ToImVec4(col), "%s", text); } catch (...) {}
}

void MHW_OVERLAY_CALL Ui_TextDisabled(const char* text) {
    if (!HasContext() || !text) return;
    try { ImGui::TextDisabled("%s", text); } catch (...) {}
}

void MHW_OVERLAY_CALL Ui_TextWrapped(const char* text) {
    if (!HasContext() || !text) return;
    try { ImGui::TextWrapped("%s", text); } catch (...) {}
}

void MHW_OVERLAY_CALL Ui_BulletText(const char* text) {
    if (!HasContext() || !text) return;
    try { ImGui::BulletText("%s", text); } catch (...) {}
}

void MHW_OVERLAY_CALL Ui_StatusPill(const char* label,
                                    MhwOvlCol32 fillCol,
                                    MhwOvlCol32 borderCol,
                                    MhwOvlCol32 textCol) {
    if (!HasContext()) return;
    try {
        const char* txt = SafeStr(label);
        const ImVec2 textSz = ImGui::CalcTextSize(txt);
        const float padX = 7.0f;
        const float padY = 2.0f;
        const ImVec2 pillSz(textSz.x + padX * 2.0f, textSz.y + padY * 2.0f);
        const ImVec2 pMin = ImGui::GetCursorScreenPos();
        const ImVec2 pMax(pMin.x + pillSz.x, pMin.y + pillSz.y);
        const float rounding = pillSz.y * 0.5f;

        ImDrawList* dl = ImGui::GetWindowDrawList();
        if (dl) {
            if (fillCol != 0U) {
                dl->AddRectFilled(pMin, pMax, fillCol, rounding);
            }
            if (borderCol != 0U) {
                dl->AddRect(pMin, pMax, borderCol, rounding, 0, 1.0f);
            }
            dl->AddText(ImVec2(pMin.x + padX, pMin.y + padY),
                        textCol != 0U ? textCol : IM_COL32_WHITE,
                        txt);
        }
        ImGui::Dummy(pillSz);
    } catch (...) {}
}

void MHW_OVERLAY_CALL Ui_ProgressBar(float fraction,
                                     MhwOvlVec2 size,
                                     const char* overlayText,
                                     MhwOvlCol32 fillColOverride) {
    if (!HasContext()) return;
    try {
        if (fillColOverride != 0U) {
            ImGui::PushStyleColor(ImGuiCol_PlotHistogram, fillColOverride);
        }
        ImGui::ProgressBar(fraction, ToImVec2(size), overlayText);
        if (fillColOverride != 0U) {
            ImGui::PopStyleColor();
        }
    } catch (...) {}
}

// ---- Buttons & Images ----

bool MHW_OVERLAY_CALL Ui_Button(const char* label, MhwOvlVec2 size) {
    if (!HasContext()) return false;
    try { return ImGui::Button(SafeStr(label, "##btn"), ToImVec2(size)); } catch (...) { return false; }
}

bool MHW_OVERLAY_CALL Ui_SmallButton(const char* label) {
    if (!HasContext()) return false;
    try { return ImGui::SmallButton(SafeStr(label, "##sbtn")); } catch (...) { return false; }
}

bool MHW_OVERLAY_CALL Ui_Selectable(const char* label, bool selected, uint32_t flags, MhwOvlVec2 size) {
    if (!HasContext()) return false;
    try {
        return ImGui::Selectable(SafeStr(label, "##sel"), selected, MapSelectableFlags(flags), ToImVec2(size));
    } catch (...) {
        return false;
    }
}

void MHW_OVERLAY_CALL Ui_Image(MhwOverlayTexHandle tex,
                               MhwOvlVec2 size,
                               MhwOvlVec2 uv0,
                               MhwOvlVec2 uv1,
                               MhwOvlCol32 tintCol,
                               MhwOvlCol32 borderCol) {
    if (!HasContext()) return;
    try {
        const ImVec2 sz = ToImVec2(size);
        const uint64_t tid = ResolveImTextureId(tex);
        if (tid == 0U) {
            const ImVec2 pMin = ImGui::GetCursorScreenPos();
            const ImVec2 pMax(pMin.x + sz.x, pMin.y + sz.y);
            ImDrawList* dl = ImGui::GetWindowDrawList();
            if (dl) {
                dl->AddRectFilled(pMin, pMax, IM_COL32(28, 30, 36, 180));
                if (borderCol != 0U) {
                    dl->AddRect(pMin, pMax, borderCol);
                }
            }
            ImGui::Dummy(sz);
            return;
        }
        const bool hasBorder = (borderCol != 0U);
        if (hasBorder) {
            ImGui::PushStyleVar(ImGuiStyleVar_ImageBorderSize, 1.0f);
            ImGui::PushStyleColor(ImGuiCol_Border, borderCol);
        }
        const ImVec4 tint = (tintCol != 0U) ? ToImVec4(tintCol) : ImVec4(1.0f, 1.0f, 1.0f, 1.0f);
        ImGui::ImageWithBg(static_cast<ImTextureID>(tid), sz, ToImVec2(uv0), ToImVec2(uv1), ImVec4(0, 0, 0, 0), tint);
        if (hasBorder) {
            ImGui::PopStyleColor();
            ImGui::PopStyleVar();
        }
    } catch (...) {}
}

bool MHW_OVERLAY_CALL Ui_ImageButton(const char* strId,
                                     MhwOverlayTexHandle tex,
                                     MhwOvlVec2 size,
                                     MhwOvlVec2 uv0,
                                     MhwOvlVec2 uv1,
                                     MhwOvlCol32 bgCol,
                                     MhwOvlCol32 tintCol) {
    if (!HasContext()) return false;
    try {
        const char* safeId = SafeStr(strId, "##imgbtn");
        const ImVec2 sz = ToImVec2(size);
        const uint64_t tid = ResolveImTextureId(tex);
        if (tid == 0U) {
            const ImVec2 pad = ImGui::GetStyle().FramePadding;
            const ImVec2 total(std::max(1.0f, sz.x + pad.x * 2.0f), std::max(1.0f, sz.y + pad.y * 2.0f));
            const ImVec2 pMin = ImGui::GetCursorScreenPos();
            const bool clicked = ImGui::Button(safeId, total);
            ImDrawList* dl = ImGui::GetWindowDrawList();
            if (dl && bgCol != 0U) {
                dl->AddRectFilled(pMin, ImVec2(pMin.x + total.x, pMin.y + total.y), bgCol, ImGui::GetStyle().FrameRounding);
            }
            return clicked;
        }
        const ImVec4 bg = (bgCol != 0U) ? ToImVec4(bgCol) : ImVec4(0.0f, 0.0f, 0.0f, 0.0f);
        const ImVec4 tint = (tintCol != 0U) ? ToImVec4(tintCol) : ImVec4(1.0f, 1.0f, 1.0f, 1.0f);
        return ImGui::ImageButton(safeId, static_cast<ImTextureID>(tid), sz, ToImVec2(uv0), ToImVec2(uv1), bg, tint);
    } catch (...) {
        return false;
    }
}

// ---- Inputs & Pickers ----

bool MHW_OVERLAY_CALL Ui_Checkbox(const char* label, bool* value) {
    if (!HasContext() || !value) return false;
    try { return ImGui::Checkbox(SafeStr(label, "##chk"), value); } catch (...) { return false; }
}

bool MHW_OVERLAY_CALL Ui_CheckboxFlags(const char* label, uint32_t* flags, uint32_t flagsValue) {
    if (!HasContext() || !flags) return false;
    try {
        unsigned int tmp = static_cast<unsigned int>(*flags);
        const bool changed = ImGui::CheckboxFlags(SafeStr(label, "##chkf"), &tmp, static_cast<unsigned int>(flagsValue));
        if (changed) *flags = static_cast<uint32_t>(tmp);
        return changed;
    } catch (...) {
        return false;
    }
}

bool MHW_OVERLAY_CALL Ui_RadioButton(const char* label, bool active) {
    if (!HasContext()) return false;
    try { return ImGui::RadioButton(SafeStr(label, "##rad"), active); } catch (...) { return false; }
}

bool MHW_OVERLAY_CALL Ui_SliderFloat(const char* label, float* value, float vMin, float vMax, const char* format) {
    if (!HasContext() || !value) return false;
    try {
        return ImGui::SliderFloat(SafeStr(label, "##slf"), value, vMin, vMax, format ? format : "%.3f");
    } catch (...) {
        return false;
    }
}

bool MHW_OVERLAY_CALL Ui_SliderInt(const char* label, int32_t* value, int32_t vMin, int32_t vMax, const char* format) {
    if (!HasContext() || !value) return false;
    try {
        int tmp = static_cast<int>(*value);
        const bool changed = ImGui::SliderInt(SafeStr(label, "##sli"), &tmp, static_cast<int>(vMin), static_cast<int>(vMax), format ? format : "%d");
        if (changed) *value = static_cast<int32_t>(tmp);
        return changed;
    } catch (...) {
        return false;
    }
}

bool MHW_OVERLAY_CALL Ui_DragFloat(const char* label, float* value, float speed, float vMin, float vMax, const char* format) {
    if (!HasContext() || !value) return false;
    try {
        return ImGui::DragFloat(SafeStr(label, "##drgf"), value, speed, vMin, vMax, format ? format : "%.3f");
    } catch (...) {
        return false;
    }
}

bool MHW_OVERLAY_CALL Ui_DragInt(const char* label, int32_t* value, float speed, int32_t vMin, int32_t vMax, const char* format) {
    if (!HasContext() || !value) return false;
    try {
        int tmp = static_cast<int>(*value);
        const bool changed = ImGui::DragInt(SafeStr(label, "##drgi"), &tmp, speed, static_cast<int>(vMin), static_cast<int>(vMax), format ? format : "%d");
        if (changed) *value = static_cast<int32_t>(tmp);
        return changed;
    } catch (...) {
        return false;
    }
}

bool MHW_OVERLAY_CALL Ui_InputInt(const char* label, int32_t* value, int32_t step, int32_t stepFast) {
    if (!HasContext() || !value) return false;
    try {
        int tmp = static_cast<int>(*value);
        const bool changed = ImGui::InputInt(SafeStr(label, "##inpi"), &tmp, static_cast<int>(step), static_cast<int>(stepFast));
        if (changed) *value = static_cast<int32_t>(tmp);
        return changed;
    } catch (...) {
        return false;
    }
}

bool MHW_OVERLAY_CALL Ui_InputFloat(const char* label, float* value, float step, float stepFast, const char* format) {
    if (!HasContext() || !value) return false;
    try {
        return ImGui::InputFloat(SafeStr(label, "##inpf"), value, step, stepFast, format ? format : "%.3f");
    } catch (...) {
        return false;
    }
}

bool MHW_OVERLAY_CALL Ui_InputText(const char* label, char* buf, size_t bufCap, const char* hintOrNull, uint32_t flags) {
    if (!HasContext() || !buf || bufCap == 0U) return false;
    try {
        const ImGuiInputTextFlags imFlags = MapInputTextFlags(flags);
        if (hintOrNull && hintOrNull[0] != '\0') {
            return ImGui::InputTextWithHint(SafeStr(label, "##inpt"), hintOrNull, buf, bufCap, imFlags);
        }
        return ImGui::InputText(SafeStr(label, "##inpt"), buf, bufCap, imFlags);
    } catch (...) {
        return false;
    }
}

bool MHW_OVERLAY_CALL Ui_Combo(const char* label, int32_t* currentItem, const char* const* items, int32_t itemsCount) {
    if (!HasContext() || !currentItem || !items || itemsCount <= 0) return false;
    try {
        int tmp = static_cast<int>(*currentItem);
        const bool changed = ImGui::Combo(SafeStr(label, "##cmb"), &tmp, items, static_cast<int>(itemsCount));
        if (changed) *currentItem = static_cast<int32_t>(tmp);
        return changed;
    } catch (...) {
        return false;
    }
}

bool MHW_OVERLAY_CALL Ui_BeginCombo(const char* label, const char* previewValue) {
    if (!HasContext()) return false;
    try { return ImGui::BeginCombo(SafeStr(label, "##bcmb"), SafeStr(previewValue)); } catch (...) { return false; }
}

void MHW_OVERLAY_CALL Ui_EndCombo() {
    if (!HasContext()) return;
    try { ImGui::EndCombo(); } catch (...) {}
}

bool MHW_OVERLAY_CALL Ui_ColorEdit4(const char* label, float rgba[4], bool alphaBar) {
    if (!HasContext() || !rgba) return false;
    try {
        ImGuiColorEditFlags flags = ImGuiColorEditFlags_None;
        if (alphaBar) flags |= ImGuiColorEditFlags_AlphaBar;
        return ImGui::ColorEdit4(SafeStr(label, "##col4"), rgba, flags);
    } catch (...) {
        return false;
    }
}

// ---- Hierarchy, Sub-Tabs & Popups ----

bool MHW_OVERLAY_CALL Ui_CollapsingHeader(const char* label, uint32_t treeNodeFlags) {
    if (!HasContext()) return false;
    try { return ImGui::CollapsingHeader(SafeStr(label, "##chdr"), MapTreeNodeFlags(treeNodeFlags)); } catch (...) { return false; }
}

bool MHW_OVERLAY_CALL Ui_TreeNode(const char* label, uint32_t treeNodeFlags) {
    if (!HasContext()) return false;
    try { return ImGui::TreeNodeEx(SafeStr(label, "##tn"), MapTreeNodeFlags(treeNodeFlags)); } catch (...) { return false; }
}

void MHW_OVERLAY_CALL Ui_TreePop() {
    if (!HasContext()) return;
    try { ImGui::TreePop(); } catch (...) {}
}

bool MHW_OVERLAY_CALL Ui_BeginTabBar(const char* strId) {
    if (!HasContext()) return false;
    try { return ImGui::BeginTabBar(SafeStr(strId, "##tabs")); } catch (...) { return false; }
}

void MHW_OVERLAY_CALL Ui_EndTabBar() {
    if (!HasContext()) return;
    try { ImGui::EndTabBar(); } catch (...) {}
}

bool MHW_OVERLAY_CALL Ui_BeginTabItem(const char* label, bool* pOpen) {
    if (!HasContext()) return false;
    try { return ImGui::BeginTabItem(SafeStr(label, "##tab"), pOpen); } catch (...) { return false; }
}

void MHW_OVERLAY_CALL Ui_EndTabItem() {
    if (!HasContext()) return;
    try { ImGui::EndTabItem(); } catch (...) {}
}

void MHW_OVERLAY_CALL Ui_OpenPopup(const char* strId) {
    if (!HasContext() || !strId) return;
    try { ImGui::OpenPopup(strId); } catch (...) {}
}

bool MHW_OVERLAY_CALL Ui_BeginPopup(const char* strId, uint32_t winFlags) {
    if (!HasContext() || !strId) return false;
    try { return ImGui::BeginPopup(strId, MapWinFlags(winFlags)); } catch (...) { return false; }
}

bool MHW_OVERLAY_CALL Ui_BeginPopupModal(const char* name, bool* pOpen, uint32_t winFlags) {
    if (!HasContext() || !name) return false;
    try { return ImGui::BeginPopupModal(name, pOpen, MapWinFlags(winFlags)); } catch (...) { return false; }
}

void MHW_OVERLAY_CALL Ui_EndPopup() {
    if (!HasContext()) return;
    try { ImGui::EndPopup(); } catch (...) {}
}

void MHW_OVERLAY_CALL Ui_CloseCurrentPopup() {
    if (!HasContext()) return;
    try { ImGui::CloseCurrentPopup(); } catch (...) {}
}

bool MHW_OVERLAY_CALL Ui_IsPopupOpen(const char* strId) {
    if (!HasContext() || !strId) return false;
    try { return ImGui::IsPopupOpen(strId); } catch (...) { return false; }
}

// ---- Tables ----

bool MHW_OVERLAY_CALL Ui_BeginTable(const char* strId, int32_t columns, uint32_t tableFlags, MhwOvlVec2 outerSize) {
    if (!HasContext() || columns <= 0) return false;
    try {
        return ImGui::BeginTable(SafeStr(strId, "##tbl"), static_cast<int>(columns), MapTableFlags(tableFlags), ToImVec2(outerSize));
    } catch (...) {
        return false;
    }
}

void MHW_OVERLAY_CALL Ui_EndTable() {
    if (!HasContext()) return;
    try { ImGui::EndTable(); } catch (...) {}
}

void MHW_OVERLAY_CALL Ui_TableSetupColumn(const char* label, uint32_t colFlags, float initWidthOrWeight) {
    if (!HasContext()) return;
    try { ImGui::TableSetupColumn(SafeStr(label), MapTableColFlags(colFlags), initWidthOrWeight); } catch (...) {}
}

void MHW_OVERLAY_CALL Ui_TableSetupScrollFreeze(int32_t cols, int32_t rows) {
    if (!HasContext()) return;
    try { ImGui::TableSetupScrollFreeze(static_cast<int>(cols), static_cast<int>(rows)); } catch (...) {}
}

void MHW_OVERLAY_CALL Ui_TableHeadersRow() {
    if (!HasContext()) return;
    try { ImGui::TableHeadersRow(); } catch (...) {}
}

void MHW_OVERLAY_CALL Ui_TableNextRow(float minRowHeight) {
    if (!HasContext()) return;
    try { ImGui::TableNextRow(ImGuiTableRowFlags_None, minRowHeight); } catch (...) {}
}

bool MHW_OVERLAY_CALL Ui_TableNextColumn() {
    if (!HasContext()) return false;
    try { return ImGui::TableNextColumn(); } catch (...) { return false; }
}

bool MHW_OVERLAY_CALL Ui_TableSetColumnIndex(int32_t columnN) {
    if (!HasContext()) return false;
    try { return ImGui::TableSetColumnIndex(static_cast<int>(columnN)); } catch (...) { return false; }
}

void MHW_OVERLAY_CALL Ui_TableSetBgColor(uint32_t bgTarget, MhwOvlCol32 col, int32_t columnN) {
    if (!HasContext()) return;
    try {
        const ImGuiTableBgTarget target = MapTableBgTarget(bgTarget);
        if (target != ImGuiTableBgTarget_None) {
            ImGui::TableSetBgColor(target, col, static_cast<int>(columnN));
        }
    } catch (...) {}
}

// ---- Focus Queries & Style ----

bool MHW_OVERLAY_CALL Ui_IsItemFocused() {
    if (!HasContext()) return false;
    try { return ImGui::IsItemFocused(); } catch (...) { return false; }
}

bool MHW_OVERLAY_CALL Ui_IsItemActive() {
    if (!HasContext()) return false;
    try { return ImGui::IsItemActive(); } catch (...) { return false; }
}

bool MHW_OVERLAY_CALL Ui_IsItemActivated() {
    if (!HasContext()) return false;
    try { return ImGui::IsItemActivated(); } catch (...) { return false; }
}

bool MHW_OVERLAY_CALL Ui_IsItemDeactivatedAfterEdit() {
    if (!HasContext()) return false;
    try { return ImGui::IsItemDeactivatedAfterEdit(); } catch (...) { return false; }
}

MhwOvlVec2 MHW_OVERLAY_CALL Ui_GetItemRectMin() {
    if (!HasContext()) return MhwOvlVec2{0.0f, 0.0f};
    try { return FromImVec2(ImGui::GetItemRectMin()); } catch (...) { return MhwOvlVec2{0.0f, 0.0f}; }
}

MhwOvlVec2 MHW_OVERLAY_CALL Ui_GetItemRectMax() {
    if (!HasContext()) return MhwOvlVec2{0.0f, 0.0f};
    try { return FromImVec2(ImGui::GetItemRectMax()); } catch (...) { return MhwOvlVec2{0.0f, 0.0f}; }
}

void MHW_OVERLAY_CALL Ui_PushStyleColor(uint32_t styleCol, MhwOvlCol32 col) {
    if (!HasContext()) return;
    try {
        const int idx = MapStyleCol(styleCol);
        if (idx >= 0) {
            ImGui::PushStyleColor(idx, col);
        } else {
            ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_Text));
        }
    } catch (...) {}
}

void MHW_OVERLAY_CALL Ui_PopStyleColor(int32_t count) {
    if (!HasContext() || count <= 0) return;
    try {
        const ImGuiContext* ctx = ImGui::GetCurrentContext();
        const int avail = ctx ? ctx->ColorStack.Size : 0;
        const int n = std::min(static_cast<int>(count), avail);
        if (n > 0) ImGui::PopStyleColor(n);
    } catch (...) {}
}

void MHW_OVERLAY_CALL Ui_PushStyleVarFloat(uint32_t styleVar, float val) {
    if (!HasContext()) return;
    try {
        const int idx = MapStyleVarFloat(styleVar);
        if (idx >= 0) {
            ImGui::PushStyleVar(idx, val);
        } else {
            ImGui::PushStyleVar(ImGuiStyleVar_Alpha, ImGui::GetStyle().Alpha);
        }
    } catch (...) {}
}

void MHW_OVERLAY_CALL Ui_PushStyleVarVec2(uint32_t styleVar, MhwOvlVec2 val) {
    if (!HasContext()) return;
    try {
        const int idx = MapStyleVarVec2(styleVar);
        if (idx >= 0) {
            ImGui::PushStyleVar(idx, ToImVec2(val));
        } else {
            ImGui::PushStyleVar(ImGuiStyleVar_Alpha, ImGui::GetStyle().Alpha);
        }
    } catch (...) {}
}

void MHW_OVERLAY_CALL Ui_PopStyleVar(int32_t count) {
    if (!HasContext() || count <= 0) return;
    try {
        const ImGuiContext* ctx = ImGui::GetCurrentContext();
        const int avail = ctx ? ctx->StyleVarStack.Size : 0;
        const int n = std::min(static_cast<int>(count), avail);
        if (n > 0) ImGui::PopStyleVar(n);
    } catch (...) {}
}

void MHW_OVERLAY_CALL Ui_PushFontScale(float scale) {
    if (!HasContext()) return;
    try {
        ImGuiWindow* win = ImGui::GetCurrentWindowRead();
        if (!win) return;
        const float prev = win->FontWindowScale;
        if (tls_fontScaleDepth < kMaxFontScaleStack) {
            tls_fontScaleStack[tls_fontScaleDepth++] = prev;
        }
        float clamped = scale;
        if (!(clamped > 0.0f)) clamped = 1.0f;
        if (clamped < 0.1f) clamped = 0.1f;
        if (clamped > 8.0f) clamped = 8.0f;
        const float target = std::clamp(prev * clamped, 0.1f, 8.0f);
        ImGui::SetWindowFontScale(target);
    } catch (...) {}
}

void MHW_OVERLAY_CALL Ui_PopFontScale() {
    if (!HasContext()) return;
    try {
        ImGuiWindow* win = ImGui::GetCurrentWindowRead();
        if (!win) {
            if (tls_fontScaleDepth > 0) --tls_fontScaleDepth;
            return;
        }
        if (tls_fontScaleDepth > 0) {
            const float prev = tls_fontScaleStack[--tls_fontScaleDepth];
            ImGui::SetWindowFontScale(prev > 0.0f ? prev : 1.0f);
        } else {
            ImGui::SetWindowFontScale(1.0f);
        }
    } catch (...) {}
}

// ---- Direct Non-Interactive HUD Widget Composition ----

bool MHW_OVERLAY_CALL Ui_BeginHudWidget(const char* id,
                                        MhwOvlVec2 pos,
                                        MhwOvlVec2 pivot,
                                        float bgAlpha,
                                        uint32_t extraFlags) {
    if (!HasContext()) return false;
    try {
        if (tls_hudWidgetDepth >= kMaxHudWidgetStack) {
            return false;
        }

        float layerOpacity = 1.0f;
        if (tls_inLayerCallback) {
            layerOpacity = tls_currentLayerOpacity;
        } else {
            OverlayState& state = GetOverlayState();
            if (state.IsCleanScreenshotMode()) {
                return false;
            }
            layerOpacity = std::clamp(state.GetConfig().globalOpacity, 0.0f, 1.0f);
        }

        if (layerOpacity <= 0.001f) {
            return false;
        }

        const float clampedBg  = std::isnan(bgAlpha) ? 0.0f : std::clamp(bgAlpha, 0.0f, 1.0f);
        const float effBgAlpha = clampedBg * layerOpacity;

        ImGuiWindowFlags flags =
            ImGuiWindowFlags_NoDecoration |
            ImGuiWindowFlags_AlwaysAutoResize |
            ImGuiWindowFlags_NoSavedSettings |
            ImGuiWindowFlags_NoFocusOnAppearing |
            ImGuiWindowFlags_NoNav |
            ImGuiWindowFlags_NoMove |
            ImGuiWindowFlags_NoInputs |
            ImGuiWindowFlags_NoBringToFrontOnFocus;
        if (extraFlags & MHW_OVL_HUD_NO_BACKGROUND) {
            flags |= ImGuiWindowFlags_NoBackground;
        }

        ImGui::SetNextWindowPos(ImVec2(pos.x, pos.y), ImGuiCond_Always, ImVec2(pivot.x, pivot.y));
        ImGui::SetNextWindowBgAlpha(effBgAlpha);

        int pushedVars = 0;
        if (layerOpacity < 0.999f) {
            ImGui::PushStyleVar(ImGuiStyleVar_Alpha, layerOpacity);
            ++pushedVars;
        }
        if (extraFlags & MHW_OVL_HUD_NO_BORDER) {
            ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
            ++pushedVars;
        }
        if (extraFlags & MHW_OVL_HUD_COMPACT_PADDING) {
            const float s = std::clamp(ImGui::GetFontSize() / 16.0f, 0.75f, 2.5f);
            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(std::round(6.0f * s), std::round(4.0f * s)));
            ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(std::round(5.0f * s), std::round(3.0f * s)));
            pushedVars += 2;
        }

        const char* safeId = (id && id[0] != '\0') ? id : "##ovl_hud_widget";
        const bool opened = ImGui::Begin(safeId, nullptr, flags);
        if (!opened) {
            ImGui::End();
            if (pushedVars > 0) {
                ImGui::PopStyleVar(pushedVars);
            }
            return false;
        }

        tls_hudWidgetStyleVarStack[tls_hudWidgetDepth++] = pushedVars;
        return true;
    } catch (...) {
        return false;
    }
}

void MHW_OVERLAY_CALL Ui_EndHudWidget() {
    if (!HasContext()) return;
    if (tls_hudWidgetDepth <= 0) return;
    try {
        const int pushedVars = tls_hudWidgetStyleVarStack[--tls_hudWidgetDepth];
        ImGui::End();
        if (pushedVars > 0) {
            ImGui::PopStyleVar(pushedVars);
        }
    } catch (...) {}
}

const MhwOverlayUiApi g_uiApiTable = {
    static_cast<uint32_t>(sizeof(MhwOverlayUiApi)),
    0U,
    &Ui_BeginChild,
    &Ui_EndChild,
    &Ui_GetContentRegionAvail,
    &Ui_GetScrollY,
    &Ui_SetScrollY,
    &Ui_SameLine,
    &Ui_SameLineOrWrap,
    &Ui_NewLine,
    &Ui_Spacing,
    &Ui_Separator,
    &Ui_SeparatorText,
    &Ui_Indent,
    &Ui_Unindent,
    &Ui_BeginGroup,
    &Ui_EndGroup,
    &Ui_SetNextItemWidth,
    &Ui_AlignTextToFramePadding,
    &Ui_SetKeyboardFocusHere,
    &Ui_GetCursorScreenPos,
    &Ui_SetCursorScreenPos,
    &Ui_CalcTextSize,
    &Ui_GetFrameHeight,
    &Ui_GetTextLineHeightWithSpacing,
    &Ui_GetFontSize,
    &Ui_PushIdStr,
    &Ui_PushIdInt,
    &Ui_PushIdPtr,
    &Ui_PopId,
    &Ui_BeginDisabled,
    &Ui_EndDisabled,
    &Ui_Text,
    &Ui_TextColored,
    &Ui_TextDisabled,
    &Ui_TextWrapped,
    &Ui_BulletText,
    &Ui_StatusPill,
    &Ui_ProgressBar,
    &Ui_Button,
    &Ui_SmallButton,
    &Ui_Selectable,
    &Ui_Image,
    &Ui_ImageButton,
    &Ui_Checkbox,
    &Ui_CheckboxFlags,
    &Ui_RadioButton,
    &Ui_SliderFloat,
    &Ui_SliderInt,
    &Ui_DragFloat,
    &Ui_DragInt,
    &Ui_InputInt,
    &Ui_InputFloat,
    &Ui_InputText,
    &Ui_Combo,
    &Ui_BeginCombo,
    &Ui_EndCombo,
    &Ui_ColorEdit4,
    &Ui_CollapsingHeader,
    &Ui_TreeNode,
    &Ui_TreePop,
    &Ui_BeginTabBar,
    &Ui_EndTabBar,
    &Ui_BeginTabItem,
    &Ui_EndTabItem,
    &Ui_OpenPopup,
    &Ui_BeginPopup,
    &Ui_BeginPopupModal,
    &Ui_EndPopup,
    &Ui_CloseCurrentPopup,
    &Ui_IsPopupOpen,
    &Ui_BeginTable,
    &Ui_EndTable,
    &Ui_TableSetupColumn,
    &Ui_TableSetupScrollFreeze,
    &Ui_TableHeadersRow,
    &Ui_TableNextRow,
    &Ui_TableNextColumn,
    &Ui_TableSetColumnIndex,
    &Ui_TableSetBgColor,
    &Ui_IsItemFocused,
    &Ui_IsItemActive,
    &Ui_IsItemActivated,
    &Ui_IsItemDeactivatedAfterEdit,
    &Ui_GetItemRectMin,
    &Ui_GetItemRectMax,
    &Ui_PushStyleColor,
    &Ui_PopStyleColor,
    &Ui_PushStyleVarFloat,
    &Ui_PushStyleVarVec2,
    &Ui_PopStyleVar,
    &Ui_PushFontScale,
    &Ui_PopFontScale,
    &Ui_BeginHudWidget,
    &Ui_EndHudWidget
};

} // namespace

const MhwOverlayUiApi* GetUiApiTable() {
    return &g_uiApiTable;
}

void SetCurrentHudLayerOpacity(float opacity, bool active) noexcept {
    tls_inLayerCallback = active;
    if (active) {
        tls_currentLayerOpacity = std::isnan(opacity) ? 1.0f : std::clamp(opacity, 0.0f, 1.0f);
    } else {
        tls_currentLayerOpacity = 1.0f;
    }
}

} // namespace mhw_overlay
