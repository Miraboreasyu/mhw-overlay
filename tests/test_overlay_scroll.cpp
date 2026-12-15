// ============================================================================
//  test_overlay_scroll.cpp -- Real Dear ImGui Headless Scroll Regression Tests
//
//  Verifies that ##ovl_tab_body scrolls cleanly across all 3 input paths:
//   1. Mouse scrollbar thumb drag (starting even from default Sidebar focus)
//   2. Mouse wheel (hovered ImGui path AND fallback path, zero double-scroll)
//   3. Keyboard DownArrow / UpArrow edge-scroll past trailing read-only content
//   4. Keyboard PageDown / PageUp edge-scroll with no ScrollToRectEx snap-back
//   5. Gamepad Right Stick vertical scroll from Sidebar or Content pane
//   6. Pinned Read-Only mode leaves scroll completely locked/non-interactive
// ============================================================================

#include "../include/mhw_overlay_api.h"
#include "../src/overlay_backend.h"
#include "../src/overlay_hub.h"
#include "../src/overlay_state.h"
#include "../src/overlay_wndproc.h"

#include "imgui.h"
#include "imgui_internal.h"

#include <cfloat>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace {

int g_failed = 0;
int g_passed = 0;

#define CHECK(expr)                                                                  \
    do {                                                                             \
        if (!(expr)) {                                                               \
            std::fprintf(stderr, "  [FAIL] %s:%d: %s\n", __FILE__, __LINE__, #expr); \
            ++g_failed;                                                              \
            return;                                                                  \
        }                                                                            \
    } while (0)

#define RUN_TEST(fn)                                                                 \
    do {                                                                             \
        const int before = g_failed;                                                 \
        fn();                                                                        \
        if (g_failed == before) {                                                    \
            ++g_passed;                                                              \
            std::printf("  [PASS] %s\n", #fn);                                       \
        }                                                                            \
    } while (0)

void MHW_OVERLAY_CALL DrawTallTestTab(const MhwOverlayTabCtx*, void*) {
    for (int i = 0; i < 4; ++i) {
        char lbl[32];
        std::snprintf(lbl, sizeof(lbl), "Action Button %d", i);
        ImGui::Button(lbl, ImVec2(180.0f, 26.0f));
    }
    ImGui::SeparatorText("Live Telemetry (Read-Only)");
    for (int i = 0; i < 120; ++i) {
        ImGui::Text("Row %03d: non-focusable telemetry payload line", i);
    }
}

MhwOverlayApi MakeDummyRootApi() {
    MhwOverlayApi root{};
    root.magic        = MHW_OVERLAY_MAGIC;
    root.abiVersion   = MHW_OVERLAY_API_VERSION;
    root.structSize   = static_cast<uint32_t>(sizeof(MhwOverlayApi));
    root.runtimeBuild = MHW_OVERLAY_RUNTIME_BUILD;
    root.layers       = mhw_overlay::GetLayerApiTable();
    root.input        = mhw_overlay::GetInputApiTable();
    return root;
}

class ScopedImGuiHarness {
public:
    ScopedImGuiHarness() {
        ctx_ = ImGui::CreateContext();
        ImGui::SetCurrentContext(ctx_);
        ImGuiIO& io = ImGui::GetIO();
        io.IniFilename = nullptr;
        io.LogFilename = nullptr;
        io.DisplaySize = ImVec2(1920.0f, 1080.0f);
        io.DisplayFramebufferScale = ImVec2(1.0f, 1.0f);
        io.DeltaTime = 1.0f / 60.0f;

        io.Fonts->AddFontDefault();
        unsigned char* pixels = nullptr;
        int w = 0;
        int h = 0;
        io.Fonts->GetTexDataAsRGBA32(&pixels, &w, &h);
        io.Fonts->SetTexID(static_cast<ImTextureID>(1ULL));

        mhw_overlay::ApplyOverlayHubStyle();
        mhw_overlay::InstallImGuiPlatformHooks(io);
    }

    ~ScopedImGuiHarness() {
        if (ctx_) {
            ImGui::DestroyContext(ctx_);
            ctx_ = nullptr;
        }
    }

    ImGuiWindow* StepFrame(const MhwOverlayApi& rootApi) {
        ImGuiIO& io = ImGui::GetIO();
        io.DisplaySize = ImVec2(1920.0f, 1080.0f);
        io.DeltaTime = 1.0f / 60.0f;

        ImGui::NewFrame();
        mhw_overlay::RenderOverlayHub(&rootApi);
        ImGui::Render();

        return FindTabBodyWindow();
    }

    static ImGuiWindow* FindTabBodyWindow() {
        if (!GImGui) return nullptr;
        for (int i = 0; i < GImGui->Windows.Size; ++i) {
            ImGuiWindow* w = GImGui->Windows[i];
            if (w && std::strstr(w->Name, "##ovl_tab_body") != nullptr) {
                return w;
            }
        }
        return nullptr;
    }

private:
    ImGuiContext* ctx_ = nullptr;
};

void SetupTallTabState(mhw_overlay::OverlayState& state, bool openPanel) {
    state.ResetForTests();

    mhw_overlay::DisplaySnapshot disp{};
    disp.width        = 1920U;
    disp.height       = 1080U;
    disp.clientWidth  = 1920U;
    disp.clientHeight = 1080U;
    disp.dpiScale     = 1.0f;
    disp.uiScale      = 1.0f;
    disp.deltaSec     = 1.0f / 60.0f;
    state.UpdateDisplaySnapshot(disp);
    state.UpdateFrameInput(mhw_overlay::FrameInputSnapshot{});

    MhwOverlayTabDesc td{};
    td.structSize = static_cast<uint32_t>(sizeof(td));
    td.id         = "scroll.test";
    td.ownerMod   = "ScrollTest";
    td.label      = "ScrollTest";
    td.sortOrder  = 1;
    td.onDrawTab  = &DrawTallTestTab;
    const auto h = state.RegisterTab(&td);
    state.SetActiveTab(h);
    state.SetPanelOpen(openPanel);
}

void PressKeyPulse(ScopedImGuiHarness& h,
                   const MhwOverlayApi& rootApi,
                   ImGuiKey key,
                   int repeatCount) {
    ImGuiIO& io = ImGui::GetIO();
    for (int i = 0; i < repeatCount; ++i) {
        io.AddKeyEvent(key, true);
        h.StepFrame(rootApi);
        io.AddKeyEvent(key, false);
        h.StepFrame(rootApi);
    }
}

void Test1_MouseScrollbarDrag() {
    auto& state = mhw_overlay::GetOverlayState();
    SetupTallTabState(state, true);
    const MhwOverlayApi root = MakeDummyRootApi();
    ScopedImGuiHarness h;

    ImGuiIO& io = ImGui::GetIO();
    io.ConfigFlags &= ~ImGuiConfigFlags_NoMouse;

    ImGuiWindow* body = h.StepFrame(root);
    body = h.StepFrame(root);
    CHECK(body != nullptr);
    CHECK(body->ScrollbarY);
    CHECK(body->ScrollMax.y > 400.0f);
    CHECK(state.GetFocusPane() == mhw_overlay::FocusPane::Sidebar);

    const ImRect sb = ImGui::GetWindowScrollbarRect(body, ImGuiAxis_Y);
    CHECK(sb.GetHeight() > 100.0f);

    const float startX = sb.GetCenter().x;
    const float startY = sb.Min.y + 12.0f;
    const float endY   = sb.Max.y - 4.0f;

    // Click thumb / top of scrollbar while panel was still on Sidebar focus.
    io.AddMousePosEvent(startX, startY);
    h.StepFrame(root);
    io.AddMouseButtonEvent(0, true);
    h.StepFrame(root);
    CHECK(state.GetFocusPane() == mhw_overlay::FocusPane::Content);

    // Drag scrollbar thumb smoothly down to bottom.
    for (int step = 1; step <= 10; ++step) {
        const float t = static_cast<float>(step) / 10.0f;
        io.AddMousePosEvent(startX, startY + (endY - startY) * t);
        body = h.StepFrame(root);
    }

    io.AddMouseButtonEvent(0, false);
    for (int idle = 0; idle < 4; ++idle) {
        body = h.StepFrame(root);
    }
    CHECK(body->Scroll.y >= body->ScrollMax.y * 0.85f);
}

void Test2_MouseWheelAndFallbackNoDoubleScroll() {
    auto& state = mhw_overlay::GetOverlayState();
    SetupTallTabState(state, true);
    const MhwOverlayApi root = MakeDummyRootApi();
    ScopedImGuiHarness h;

    ImGuiIO& io = ImGui::GetIO();
    io.ConfigFlags &= ~ImGuiConfigFlags_NoMouse;

    ImGuiWindow* body = h.StepFrame(root);
    body = h.StepFrame(root);
    CHECK(body != nullptr);
    CHECK(body->ScrollMax.y > 400.0f);

    // Part A: Mouse hovered over ##ovl_tab_body -> ImGui handles wheel natively, fallback must NOT double-scroll.
    const ImVec2 center = body->InnerRect.GetCenter();
    io.AddMousePosEvent(center.x, center.y);
    body = h.StepFrame(root);

    mhw_overlay::FrameInputSnapshot snap{};
    snap.mouseWheelY = -1.0f;
    state.UpdateFrameInput(snap);
    io.AddMouseWheelEvent(0.0f, -1.0f);
    body = h.StepFrame(root);

    snap.mouseWheelY = 0.0f;
    state.UpdateFrameInput(snap);
    body = h.StepFrame(root);

    const float singleStep = std::min(5.0f * body->FontRefSize, body->InnerRect.GetHeight() * 0.67f);
    CHECK(body->Scroll.y > 10.0f);
    CHECK(body->Scroll.y < singleStep * 1.5f);
    const float afterPartA = body->Scroll.y;

    // Part B: Hidden/unhovered cursor -> fallback handles wheel cleanly.
    io.AddMousePosEvent(-FLT_MAX, -FLT_MAX);
    body = h.StepFrame(root);

    snap.mouseWheelY = -2.0f;
    state.UpdateFrameInput(snap);
    body = h.StepFrame(root);

    snap.mouseWheelY = 0.0f;
    state.UpdateFrameInput(snap);
    body = h.StepFrame(root);
    CHECK(body->Scroll.y > afterPartA + singleStep);
}

void Test3_KeyboardArrowEdgeScroll() {
    auto& state = mhw_overlay::GetOverlayState();
    SetupTallTabState(state, true);
    const MhwOverlayApi root = MakeDummyRootApi();
    ScopedImGuiHarness h;

    ImGuiIO& io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NoMouse;
    io.AddMousePosEvent(-FLT_MAX, -FLT_MAX);

    state.EnterContentPane();
    ImGuiWindow* body = h.StepFrame(root);
    body = h.StepFrame(root);
    CHECK(body != nullptr);
    CHECK(body->ScrollMax.y > 400.0f);

    // Move past all 4 buttons and continue pressing DownArrow through trailing read-only lines.
    PressKeyPulse(h, root, ImGuiKey_DownArrow, 45);
    body = ScopedImGuiHarness::FindTabBodyWindow();
    CHECK(body != nullptr);
    CHECK(body->Scroll.y >= body->ScrollMax.y - 1.0f);

    // Move back to top.
    PressKeyPulse(h, root, ImGuiKey_UpArrow, 45);
    body = ScopedImGuiHarness::FindTabBodyWindow();
    CHECK(body != nullptr);
    CHECK(body->Scroll.y <= 1.0f);
}

void Test4_KeyboardPageDownUpEdgeScrollNoSnapBack() {
    auto& state = mhw_overlay::GetOverlayState();
    SetupTallTabState(state, true);
    const MhwOverlayApi root = MakeDummyRootApi();
    ScopedImGuiHarness h;

    ImGuiIO& io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NoMouse;
    io.AddMousePosEvent(-FLT_MAX, -FLT_MAX);

    state.EnterContentPane();
    h.StepFrame(root);
    h.StepFrame(root);

    // Advance focus to the last focusable button (Btn 3).
    PressKeyPulse(h, root, ImGuiKey_DownArrow, 3);

    // PageDown past trailing read-only text (including extra PageDown presses at bottom).
    PressKeyPulse(h, root, ImGuiKey_PageDown, 10);
    ImGuiWindow* body = ScopedImGuiHarness::FindTabBodyWindow();
    CHECK(body != nullptr);
    CHECK(body->Scroll.y >= body->ScrollMax.y - 1.0f);

    // Run idle frames to prove ScrollToRectEx does NOT snap back up to Btn 3.
    for (int i = 0; i < 6; ++i) {
        body = h.StepFrame(root);
    }
    CHECK(body->Scroll.y >= body->ScrollMax.y - 1.0f);

    // PageUp back to top.
    PressKeyPulse(h, root, ImGuiKey_PageUp, 10);
    body = ScopedImGuiHarness::FindTabBodyWindow();
    CHECK(body != nullptr);
    CHECK(body->Scroll.y <= 1.0f);
}

void Test5_GamepadRightStickScroll() {
    auto& state = mhw_overlay::GetOverlayState();
    SetupTallTabState(state, true);
    const MhwOverlayApi root = MakeDummyRootApi();
    ScopedImGuiHarness h;

    h.StepFrame(root);
    ImGuiWindow* body = h.StepFrame(root);
    CHECK(body != nullptr);
    CHECK(state.GetFocusPane() == mhw_overlay::FocusPane::Sidebar);
    CHECK(body->ScrollMax.y > 400.0f);

    mhw_overlay::FrameInputSnapshot snap{};
    snap.gamepad.connected   = true;
    snap.gamepad.rightStickY = -1.0f; // Push stick down -> scroll down
    state.UpdateFrameInput(snap);
    for (int i = 0; i < 360; ++i) {
        body = h.StepFrame(root);
    }
    CHECK(body->Scroll.y >= body->ScrollMax.y - 1.0f);

    snap.gamepad.rightStickY = +1.0f; // Push stick up -> scroll up
    state.UpdateFrameInput(snap);
    for (int i = 0; i < 360; ++i) {
        body = h.StepFrame(root);
    }
    CHECK(body->Scroll.y <= 1.0f);
}

void Test6_PinnedReadOnlyDoesNotScroll() {
    auto& state = mhw_overlay::GetOverlayState();
    SetupTallTabState(state, false);
    state.SetPanelPinned(true);
    const MhwOverlayApi root = MakeDummyRootApi();
    ScopedImGuiHarness h;

    ImGuiWindow* body = h.StepFrame(root);
    body = h.StepFrame(root);
    CHECK(body != nullptr);
    CHECK(body->Scroll.y == 0.0f);

    ImGuiIO& io = ImGui::GetIO();
    io.AddMousePosEvent(body->InnerRect.GetCenter().x, body->InnerRect.GetCenter().y);
    io.AddMouseWheelEvent(0.0f, -3.0f);

    mhw_overlay::FrameInputSnapshot snap{};
    snap.mouseWheelY         = -3.0f;
    snap.gamepad.connected   = true;
    snap.gamepad.rightStickY = -1.0f;
    state.UpdateFrameInput(snap);

    for (int i = 0; i < 10; ++i) {
        body = h.StepFrame(root);
    }
    CHECK(body->Scroll.y == 0.0f);
}

} // namespace

int main() {
    std::printf("=== MHW Overlay Headless Scroll Regression Suite ===\n");
    RUN_TEST(Test1_MouseScrollbarDrag);
    RUN_TEST(Test2_MouseWheelAndFallbackNoDoubleScroll);
    RUN_TEST(Test3_KeyboardArrowEdgeScroll);
    RUN_TEST(Test4_KeyboardPageDownUpEdgeScrollNoSnapBack);
    RUN_TEST(Test5_GamepadRightStickScroll);
    RUN_TEST(Test6_PinnedReadOnlyDoesNotScroll);
    std::printf("Summary: %d passed, %d failed\n", g_passed, g_failed);
    return (g_failed == 0) ? 0 : 1;
}
