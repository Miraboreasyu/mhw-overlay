/* ============================================================================
 * test_overlay_abi_c.c -- Strict C11 ABI & Win32 Macro Collision Test
 *
 * Compiled in 3 modes by run_tests.bat under `cl.exe /TC /std:c11 /W4 /WX`:
 *   1. Default:                ZERO OS/Win32/DirectX/ImGui headers
 *   2. -DTEST_BEFORE_WINDOWS:  mhw_overlay_api.h included BEFORE <windows.h>
 *   3. -DTEST_AFTER_WINDOWS:   <windows.h> (full, no LEAN_AND_MEAN) BEFORE mhw_overlay_api.h
 * ============================================================================ */

#if defined(TEST_AFTER_WINDOWS)
#include <windows.h>
#endif

#include "mhw_overlay_api.h"

#if defined(TEST_BEFORE_WINDOWS)
#include <windows.h>
#endif

#include <stdio.h>
#include <string.h>

/* ---- Compile-time ABI layout & alignment assertions ---- */
_Static_assert(MHW_OVERLAY_MAGIC == 0x4C564F4DU, "MHW_OVERLAY_MAGIC mismatch");
_Static_assert(MHW_OVERLAY_API_VERSION == 1U, "MHW_OVERLAY_API_VERSION mismatch");
_Static_assert(MHW_OVERLAY_RUNTIME_BUILD == 3U, "MHW_OVERLAY_RUNTIME_BUILD mismatch");
_Static_assert(sizeof(MhwOverlayTabHandle) == 8U, "TabHandle must be 64-bit");
_Static_assert(sizeof(MhwOverlayLayerHandle) == 8U, "LayerHandle must be 64-bit");
_Static_assert(sizeof(MhwOverlayTexHandle) == 8U, "TexHandle must be 64-bit");
_Static_assert(sizeof(MhwOverlayHotkeyHandle) == 8U, "HotkeyHandle must be 64-bit");
_Static_assert(sizeof(MhwOvlCol32) == 4U, "MhwOvlCol32 must be 32-bit");
_Static_assert(sizeof(MhwOvlVec2) == 8U, "MhwOvlVec2 must be 8 bytes");
_Static_assert(offsetof(MhwOvlVec2, x) == 0U, "MhwOvlVec2.x offset");
_Static_assert(offsetof(MhwOvlVec2, y) == 4U, "MhwOvlVec2.y offset");
_Static_assert(offsetof(MhwOverlayApi, magic) == 0U, "Api.magic offset");
_Static_assert(offsetof(MhwOverlayApi, abiVersion) == 4U, "Api.abiVersion offset");
_Static_assert(offsetof(MhwOverlayApi, structSize) == 8U, "Api.structSize offset");
_Static_assert(offsetof(MhwOverlayApi, runtimeBuild) == 12U, "Api.runtimeBuild offset");
_Static_assert(offsetof(MhwOverlayLayerApi, structSize) == 0U, "LayerApi.structSize offset");
_Static_assert(offsetof(MhwOverlayUiApi, structSize) == 0U, "UiApi.structSize offset");
_Static_assert(offsetof(MhwOverlayDrawApi, structSize) == 0U, "DrawApi.structSize offset");
_Static_assert(offsetof(MhwOverlayTexApi, structSize) == 0U, "TexApi.structSize offset");
_Static_assert(offsetof(MhwOverlayInputApi, structSize) == 0U, "InputApi.structSize offset");
_Static_assert(sizeof(MhwOverlayDisplayInfo) == 56U, "DisplayInfo size");
_Static_assert(kMhwOverlayBucketCount == 2, "2 always-on 2D buckets (Background + Hud)");
_Static_assert(MHW_OVL_HUD_NONE == 0U, "MHW_OVL_HUD_NONE");
_Static_assert(MHW_OVL_HUD_NO_BACKGROUND == (1U << 0), "MHW_OVL_HUD_NO_BACKGROUND");
_Static_assert(MHW_OVL_HUD_NO_BORDER == (1U << 1), "MHW_OVL_HUD_NO_BORDER");
_Static_assert(MHW_OVL_HUD_COMPACT_PADDING == (1U << 2), "MHW_OVL_HUD_COMPACT_PADDING");
_Static_assert(offsetof(MhwOverlayLayerApi, FocusTabContent) ==
                   offsetof(MhwOverlayLayerApi, SaveConfigNow) + sizeof(void*),
               "FocusTabContent must be appended immediately after SaveConfigNow");
_Static_assert(offsetof(MhwOverlayLayerApi, FocusTabContent) + sizeof(void*) == sizeof(MhwOverlayLayerApi),
               "FocusTabContent must be the final field of MhwOverlayLayerApi");
_Static_assert(offsetof(MhwOverlayUiApi, BeginHudWidget) ==
                   offsetof(MhwOverlayUiApi, PopFontScale) + sizeof(void*),
               "BeginHudWidget must be appended immediately after PopFontScale");
_Static_assert(offsetof(MhwOverlayUiApi, EndHudWidget) ==
                   offsetof(MhwOverlayUiApi, BeginHudWidget) + sizeof(void*),
               "EndHudWidget must immediately follow BeginHudWidget");
_Static_assert(offsetof(MhwOverlayUiApi, EndHudWidget) + sizeof(void*) == sizeof(MhwOverlayUiApi),
               "EndHudWidget must be the final field of MhwOverlayUiApi");

static void MHW_OVERLAY_CALL Stub_FocusTabContent(void) {}
static bool MHW_OVERLAY_CALL Stub_IsReady(void) { return true; }
static void MHW_OVERLAY_CALL Stub_GetDisplayInfo(MhwOverlayDisplayInfo* outInfo) {
    if (outInfo) {
        memset(outInfo, 0, sizeof(*outInfo));
        outInfo->structSize = (uint32_t)sizeof(MhwOverlayDisplayInfo);
    }
}

static MhwOverlayLayerApi g_stubLayers = { (uint32_t)sizeof(MhwOverlayLayerApi), 0U, NULL };
static MhwOverlayUiApi    g_stubUi     = { (uint32_t)sizeof(MhwOverlayUiApi), 0U, NULL };
static MhwOverlayDrawApi  g_stubDraw   = { (uint32_t)sizeof(MhwOverlayDrawApi), 0U, NULL };
static MhwOverlayTexApi   g_stubTex    = { (uint32_t)sizeof(MhwOverlayTexApi), 0U, NULL };
static MhwOverlayInputApi g_stubInput  = { (uint32_t)sizeof(MhwOverlayInputApi), 0U, NULL };

static MhwOverlayApi g_stubRoot = {
    MHW_OVERLAY_MAGIC,
    MHW_OVERLAY_API_VERSION,
    (uint32_t)sizeof(MhwOverlayApi),
    MHW_OVERLAY_RUNTIME_BUILD,
    &g_stubLayers,
    &g_stubUi,
    &g_stubDraw,
    &g_stubTex,
    &g_stubInput,
    &Stub_IsReady,
    &Stub_GetDisplayInfo
};

static const MhwOverlayApi* MHW_OVERLAY_CALL Stub_GetApi(void) {
    return &g_stubRoot;
}

static int CheckMacroSafeMembers(const MhwOverlayApi* api) {
    /* Touch Win32-collision-prone identifiers to verify zero macro corruption */
    if (api->layers->RegisterTab != NULL) return 1;
    if (api->layers->SetPanelOpen != NULL) return 1;
    if (api->layers->RegisterLayer != NULL) return 1;
    if (api->layers->FocusTabContent != NULL) return 1;
    if (api->draw->AddLine != NULL) return 1;
    if (api->draw->AddPolyline != NULL) return 1;
    if (api->draw->AddRect != NULL) return 1;
    if (api->draw->AddRectFilled != NULL) return 1;
    if (api->draw->AddRectFilledMultiColor != NULL) return 1;
    if (api->draw->AddCircle != NULL) return 1;
    if (api->draw->AddCircleFilled != NULL) return 1;
    if (api->draw->AddTriangleFilled != NULL) return 1;
    if (api->draw->AddConvexPolyFilled != NULL) return 1;
    if (api->draw->AddText != NULL) return 1;
    if (api->draw->AddTextOutlined != NULL) return 1;
    if (api->draw->AddImage != NULL) return 1;
    if (api->draw->PushClipRect != NULL) return 1;
    if (api->draw->PopClipRect != NULL) return 1;
    if (api->ui->BeginChild != NULL) return 1;
    if (api->ui->SetKeyboardFocusHere != NULL) return 1;
    if (api->ui->IsItemFocused != NULL) return 1;
    if (api->ui->Image != NULL) return 1;
    if (api->ui->ImageButton != NULL) return 1;
    if (api->ui->StatusPill != NULL) return 1;
    if (api->ui->BeginHudWidget != NULL) return 1;
    if (api->ui->EndHudWidget != NULL) return 1;
    if (api->tex->CreateTextureRGBA != NULL) return 1;
    if (api->input->IsGamepadConnected != NULL) return 1;
    if (api->input->GetMouseState != NULL) return 1;
    if (api->input->ConsumeHotkeyTriggers != NULL) return 1;
    return 0;
}

int main(void) {
    MhwOverlayApi bad;
    const MhwOverlayApi* acquired;
    MhwOvlCol32 c = MHW_OVL_COL32(0x11, 0x22, 0x33, 0x44);
    uint32_t hudFlags = (uint32_t)(MHW_OVL_HUD_NONE |
                                   MHW_OVL_HUD_NO_BACKGROUND |
                                   MHW_OVL_HUD_NO_BORDER |
                                   MHW_OVL_HUD_COMPACT_PADDING);

    if (hudFlags != 7U) {
        fprintf(stderr, "FAIL: MhwOverlayHudFlags mask expected 7, got %u\n", hudFlags);
        return 1;
    }

    if (c != 0x44332211U) {
        fprintf(stderr, "FAIL: MHW_OVL_COL32 expected 0x44332211, got 0x%08X\n", c);
        return 1;
    }

    if (!MhwOverlay_ValidateApi(&g_stubRoot)) {
        fprintf(stderr, "FAIL: valid root rejected\n");
        return 1;
    }

    if (MhwOverlay_ValidateApi(NULL)) {
        fprintf(stderr, "FAIL: NULL accepted\n");
        return 1;
    }

    bad = g_stubRoot;
    bad.magic = 0xDEADBEEFU;
    if (MhwOverlay_ValidateApi(&bad)) {
        fprintf(stderr, "FAIL: bad magic accepted\n");
        return 1;
    }

    bad = g_stubRoot;
    bad.abiVersion = 99U;
    if (MhwOverlay_ValidateApi(&bad)) {
        fprintf(stderr, "FAIL: wrong abiVersion accepted\n");
        return 1;
    }

    bad = g_stubRoot;
    bad.structSize = (uint32_t)(sizeof(MhwOverlayApi) - 4U);
    if (MhwOverlay_ValidateApi(&bad)) {
        fprintf(stderr, "FAIL: truncated root structSize accepted\n");
        return 1;
    }

    bad = g_stubRoot;
    bad.structSize = (uint32_t)(sizeof(MhwOverlayApi) + 64U);
    if (!MhwOverlay_ValidateApi(&bad)) {
        fprintf(stderr, "FAIL: forward-compatible larger structSize rejected\n");
        return 1;
    }

    /* Backward compatibility: older build-1/2 runtimes lacking append-only v1 extensions must validate cleanly */
    {
        MhwOverlayLayerApi oldLayers = g_stubLayers;
        MhwOverlayUiApi oldUi = g_stubUi;
        MhwOverlayApi oldRoot = g_stubRoot;
        oldLayers.structSize = (uint32_t)offsetof(MhwOverlayLayerApi, FocusTabContent);
        oldUi.structSize = (uint32_t)offsetof(MhwOverlayUiApi, BeginHudWidget);
        oldRoot.runtimeBuild = 1U;
        oldRoot.layers = &oldLayers;
        oldRoot.ui = &oldUi;
        if (!MhwOverlay_ValidateApi(&oldRoot)) {
            fprintf(stderr, "FAIL: build-1/2 base v1 table rejected by MhwOverlay_ValidateApi\n");
            return 1;
        }
        if (MhwOverlay_HasFocusTabContent(&oldRoot)) {
            fprintf(stderr, "FAIL: MhwOverlay_HasFocusTabContent returned true for build-1/2 structSize\n");
            return 1;
        }

        /* Truncated below base v1 must still fail */
        oldLayers.structSize = (uint32_t)(offsetof(MhwOverlayLayerApi, FocusTabContent) - sizeof(void*));
        if (MhwOverlay_ValidateApi(&oldRoot)) {
            fprintf(stderr, "FAIL: sub-base-v1 LayerApi structSize accepted\n");
            return 1;
        }
    }

    /* MhwOverlay_HasFocusTabContent helper validation */
    if (MhwOverlay_HasFocusTabContent(NULL)) {
        fprintf(stderr, "FAIL: MhwOverlay_HasFocusTabContent(NULL) returned true\n");
        return 1;
    }
    if (MhwOverlay_HasFocusTabContent(&g_stubRoot)) {
        fprintf(stderr, "FAIL: MhwOverlay_HasFocusTabContent returned true when FocusTabContent is NULL\n");
        return 1;
    }
    {
        MhwOverlayLayerApi withFocus = g_stubLayers;
        MhwOverlayApi focusRoot = g_stubRoot;
        withFocus.FocusTabContent = &Stub_FocusTabContent;
        focusRoot.layers = &withFocus;
        if (!MhwOverlay_HasFocusTabContent(&focusRoot)) {
            fprintf(stderr, "FAIL: MhwOverlay_HasFocusTabContent returned false for valid build-3 table\n");
            return 1;
        }
    }

    acquired = MhwOverlay_TryAcquireFromProc(&Stub_GetApi);
    if (acquired != &g_stubRoot) {
        fprintf(stderr, "FAIL: TryAcquireFromProc failed\n");
        return 1;
    }
    if (MhwOverlay_TryAcquireFromProc(NULL) != NULL) {
        fprintf(stderr, "FAIL: TryAcquireFromProc(NULL) returned non-NULL\n");
        return 1;
    }

    if (CheckMacroSafeMembers(acquired) != 0) {
        fprintf(stderr, "FAIL: macro-safe check failed\n");
        return 1;
    }

#if defined(TEST_AFTER_WINDOWS)
    if (MhwOverlay_TryAcquire() != NULL) {
        fprintf(stderr, "FAIL: MhwOverlay_TryAcquire unexpectedly found mhw_overlay.dll\n");
        return 1;
    }
    printf("[PASS] test_overlay_abi_c (C11 after <windows.h>)\n");
#elif defined(TEST_BEFORE_WINDOWS)
    printf("[PASS] test_overlay_abi_c (C11 before <windows.h>)\n");
#else
    printf("[PASS] test_overlay_abi_c (strict pure C11, zero OS headers)\n");
#endif
    return 0;
}
