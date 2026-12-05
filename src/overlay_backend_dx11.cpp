#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#include "overlay_backend.h"
#include "overlay_addresses.h"

#include <windows.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <dxgi.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>

#include "imgui.h"

namespace mhw_overlay {
namespace {

// ---- HLSL Shaders (compiled dynamically via d3dcompiler_47.dll) ----

constexpr const char* kImGuiVsHlsl = R"(
cbuffer VertexCB : register(b0) {
    float4x4 ProjectionMatrix;
};
struct VS_INPUT {
    float2 pos : POSITION;
    float4 col : COLOR0;
    float2 uv  : TEXCOORD0;
};
struct PS_INPUT {
    float4 pos : SV_POSITION;
    float4 col : COLOR0;
    float2 uv  : TEXCOORD0;
};
PS_INPUT main(VS_INPUT input) {
    PS_INPUT output;
    output.pos = mul(ProjectionMatrix, float4(input.pos.xy, 0.0f, 1.0f));
    output.col = input.col;
    output.uv  = input.uv;
    return output;
}
)";

constexpr const char* kImGuiPsHlsl = R"(
cbuffer HdrCB : register(b0) {
    float  gTargetNits;
    uint   gHdrMode;
    float2 gPad;
};
struct PS_INPUT {
    float4 pos : SV_POSITION;
    float4 col : COLOR0;
    float2 uv  : TEXCOORD0;
};
SamplerState sampler0 : register(s0);
Texture2D texture0    : register(t0);
float3 SrgbToLinear3(float3 c) {
    c = saturate(c);
    float3 lo = c / 12.92f;
    float3 hi = pow(max(c + 0.055f, 1e-5f) / 1.055f, 2.4f);
    return (c <= 0.04045f) ? lo : hi;
}
float3 Rec709ToRec2020(float3 lin) {
    return float3(
        0.6274040f * lin.r + 0.3292820f * lin.g + 0.0433136f * lin.b,
        0.0690970f * lin.r + 0.9195400f * lin.g + 0.0113612f * lin.b,
        0.0163916f * lin.r + 0.0880132f * lin.g + 0.8955950f * lin.b);
}
float3 LinearToSt2084Pq3(float3 lNorm) {
    lNorm = saturate(lNorm);
    const float m1 = 0.1593017578125f;
    const float m2 = 78.84375f;
    const float c1 = 0.8359375f;
    const float c2 = 18.8515625f;
    const float c3 = 18.6875f;
    float3 ym = pow(max(lNorm, 0.0f), m1);
    return pow((c1 + c2 * ym) / (1.0f + c3 * ym), m2);
}
float4 main(PS_INPUT input) : SV_Target {
    float4 c = input.col * texture0.Sample(sampler0, input.uv);
    if (gHdrMode == 0u) {
        return c;
    }
    float3 lin = SrgbToLinear3(c.rgb);
    if (gHdrMode == 2u) {
        return float4(lin * (gTargetNits / 80.0f), c.a);
    }
    float3 r2020 = Rec709ToRec2020(lin);
    return float4(LinearToSt2084Pq3(r2020 * (gTargetNits / 10000.0f)), c.a);
}
)";

struct alignas(16) VertexConstants {
    float mvp[4][4];
};

struct alignas(16) HdrConstants {
    float    targetNits;
    uint32_t hdrMode;
    float    pad[2];
};
static_assert(sizeof(HdrConstants) == 16, "HdrConstants must be 16 bytes");

struct Dx11DynTexSlot {
    MhwOverlayTexHandle       handle = MHW_OVERLAY_INVALID_HANDLE;
    ID3D11Texture2D*          tex    = nullptr;
    ID3D11ShaderResourceView* srv    = nullptr;
    uint32_t                  width  = 0U;
    uint32_t                  height = 0U;

    void release() noexcept {
        if (srv) { srv->Release(); srv = nullptr; }
        if (tex) { tex->Release(); tex = nullptr; }
        handle = MHW_OVERLAY_INVALID_HANDLE;
        width  = 0U;
        height = 0U;
    }
};

struct D3D11PipelineBackup {
    UINT                      scissorCount = D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE;
    UINT                      vpCount      = D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE;
    D3D11_RECT                scissorRects[D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE]{};
    D3D11_VIEWPORT            viewports[D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE]{};
    ID3D11RasterizerState*    rs           = nullptr;
    ID3D11BlendState*         blendState   = nullptr;
    FLOAT                     blendFactor[4]{};
    UINT                      sampleMask   = 0U;
    UINT                      stencilRef   = 0U;
    ID3D11DepthStencilState*  depthStencil = nullptr;
    ID3D11RenderTargetView*   rtv          = nullptr;
    ID3D11DepthStencilView*   dsv          = nullptr;
    ID3D11ShaderResourceView* psSrv        = nullptr;
    ID3D11SamplerState*       psSampler    = nullptr;
    ID3D11PixelShader*        ps           = nullptr;
    ID3D11VertexShader*       vs           = nullptr;
    ID3D11GeometryShader*     gs           = nullptr;
    ID3D11HullShader*         hs           = nullptr;
    ID3D11DomainShader*       ds           = nullptr;
    ID3D11ComputeShader*      cs           = nullptr;
    ID3D11Buffer*             vsCb         = nullptr;
    ID3D11Buffer*             psCb         = nullptr;
    ID3D11Buffer*             ib           = nullptr;
    DXGI_FORMAT               ibFmt        = DXGI_FORMAT_UNKNOWN;
    UINT                      ibOff        = 0U;
    ID3D11Buffer*             vb           = nullptr;
    UINT                      vbStride     = 0U;
    UINT                      vbOff        = 0U;
    ID3D11InputLayout*        inputLayout  = nullptr;
    D3D11_PRIMITIVE_TOPOLOGY  topology     = D3D11_PRIMITIVE_TOPOLOGY_UNDEFINED;

    void capture(ID3D11DeviceContext* ctx) noexcept {
        ctx->RSGetScissorRects(&scissorCount, scissorRects);
        ctx->RSGetViewports(&vpCount, viewports);
        ctx->RSGetState(&rs);
        ctx->OMGetBlendState(&blendState, blendFactor, &sampleMask);
        ctx->OMGetDepthStencilState(&depthStencil, &stencilRef);
        ctx->OMGetRenderTargets(1, &rtv, &dsv);
        ctx->PSGetShaderResources(0, 1, &psSrv);
        ctx->PSGetSamplers(0, 1, &psSampler);
        ctx->PSGetShader(&ps, nullptr, nullptr);
        ctx->VSGetShader(&vs, nullptr, nullptr);
        ctx->GSGetShader(&gs, nullptr, nullptr);
        ctx->HSGetShader(&hs, nullptr, nullptr);
        ctx->DSGetShader(&ds, nullptr, nullptr);
        ctx->CSGetShader(&cs, nullptr, nullptr);
        ctx->VSGetConstantBuffers(0, 1, &vsCb);
        ctx->PSGetConstantBuffers(0, 1, &psCb);
        ctx->IAGetPrimitiveTopology(&topology);
        ctx->IAGetIndexBuffer(&ib, &ibFmt, &ibOff);
        ctx->IAGetVertexBuffers(0, 1, &vb, &vbStride, &vbOff);
        ctx->IAGetInputLayout(&inputLayout);
    }

    void restore(ID3D11DeviceContext* ctx) noexcept {
        ID3D11ShaderResourceView* nullSrv = nullptr;
        ctx->PSSetShaderResources(0, 1, &nullSrv);

        ctx->RSSetScissorRects(scissorCount, scissorRects);
        ctx->RSSetViewports(vpCount, viewports);
        ctx->RSSetState(rs);
        if (rs) rs->Release();
        ctx->OMSetBlendState(blendState, blendFactor, sampleMask);
        if (blendState) blendState->Release();
        ctx->OMSetDepthStencilState(depthStencil, stencilRef);
        if (depthStencil) depthStencil->Release();
        ctx->OMSetRenderTargets(1, &rtv, dsv);
        if (rtv) rtv->Release();
        if (dsv) dsv->Release();
        ctx->PSSetShaderResources(0, 1, &psSrv);
        if (psSrv) psSrv->Release();
        ctx->PSSetSamplers(0, 1, &psSampler);
        if (psSampler) psSampler->Release();
        ctx->PSSetShader(ps, nullptr, 0);
        if (ps) ps->Release();
        ctx->VSSetShader(vs, nullptr, 0);
        if (vs) vs->Release();
        if (gs) {
            ctx->GSSetShader(gs, nullptr, 0);
            gs->Release();
        }
        if (hs) {
            ctx->HSSetShader(hs, nullptr, 0);
            hs->Release();
        }
        if (ds) {
            ctx->DSSetShader(ds, nullptr, 0);
            ds->Release();
        }
        if (cs) {
            ctx->CSSetShader(cs, nullptr, 0);
            cs->Release();
        }
        ctx->VSSetConstantBuffers(0, 1, &vsCb);
        if (vsCb) vsCb->Release();
        ctx->PSSetConstantBuffers(0, 1, &psCb);
        if (psCb) psCb->Release();
        ctx->IASetPrimitiveTopology(topology);
        ctx->IASetIndexBuffer(ib, ibFmt, ibOff);
        if (ib) ib->Release();
        ctx->IASetVertexBuffers(0, 1, &vb, &vbStride, &vbOff);
        if (vb) vb->Release();
        ctx->IASetInputLayout(inputLayout);
        if (inputLayout) inputLayout->Release();
    }
};

// ---- Helpers ----

std::uintptr_t GetExeBase() noexcept {
    static const std::uintptr_t kBase = reinterpret_cast<std::uintptr_t>(::GetModuleHandleW(nullptr));
    return kBase;
}

DXGI_FORMAT ResolveTypedRtvFormat(DXGI_FORMAT fmt) noexcept {
    switch (fmt) {
        case DXGI_FORMAT_R8G8B8A8_TYPELESS:
        case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:   return DXGI_FORMAT_R8G8B8A8_UNORM;
        case DXGI_FORMAT_B8G8R8A8_TYPELESS:
        case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:   return DXGI_FORMAT_B8G8R8A8_UNORM;
        case DXGI_FORMAT_R10G10B10A2_TYPELESS:  return DXGI_FORMAT_R10G10B10A2_UNORM;
        case DXGI_FORMAT_R16G16B16A16_TYPELESS: return DXGI_FORMAT_R16G16B16A16_FLOAT;
        default:                                return fmt;
    }
}

void ResolveHdrInfoSEH(std::uintptr_t exeBase,
                       DXGI_FORMAT rtvFmt,
                       float userOverrideNits,
                       HdrInfo& outHdr) noexcept {
    outHdr = HdrInfo{};
    bool  hdrActive = false;
    float whiteNits = 200.0f;
    __try {
        if (exeBase) {
            const std::uintptr_t mhRender = *reinterpret_cast<const std::uintptr_t*>(
                exeBase + addr::kRvaSMhRenderInstance);
            if (addr::IsValidUserPtr(mhRender)) {
                hdrActive = (*reinterpret_cast<const uint8_t*>(mhRender + addr::kOffRenderHdrOutput) != 0U);
                const float wn = *reinterpret_cast<const float*>(mhRender + addr::kOffRenderHdrWhiteNits);
                if (wn >= 50.0f && wn <= 2000.0f) {
                    whiteNits = wn;
                }
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        hdrActive = false;
    }

    outHdr.hdrActive          = hdrActive;
    outHdr.gameWhiteNits      = whiteNits;
    outHdr.effectiveWhiteNits = ComputeEffectiveHdrWhiteNits(whiteNits, userOverrideNits);

    if (rtvFmt == DXGI_FORMAT_R16G16B16A16_FLOAT || rtvFmt == DXGI_FORMAT_R16G16B16A16_TYPELESS) {
        outHdr.mode = HdrMode::ScRgb;
    } else if ((rtvFmt == DXGI_FORMAT_R10G10B10A2_UNORM || rtvFmt == DXGI_FORMAT_R10G10B10A2_TYPELESS) && hdrActive) {
        outHdr.mode = HdrMode::Hdr10Pq;
    } else {
        outHdr.mode = HdrMode::Sdr;
    }
}

pD3DCompile ResolveD3DCompileFn() noexcept {
    HMODULE mod = ::GetModuleHandleW(L"d3dcompiler_47.dll");
    if (!mod) mod = ::LoadLibraryW(L"d3dcompiler_47.dll");
    if (!mod) return nullptr;
    return reinterpret_cast<pD3DCompile>(::GetProcAddress(mod, "D3DCompile"));
}

bool CompileShader(pD3DCompile fnCompile,
                   const char* src,
                   const char* name,
                   const char* entry,
                   const char* target,
                   ID3DBlob** outBlob) noexcept {
    ID3DBlob* err = nullptr;
    const HRESULT hr = fnCompile(src, std::strlen(src), name,
                                 nullptr, nullptr, entry, target,
                                 D3DCOMPILE_OPTIMIZATION_LEVEL3, 0U, outBlob, &err);
    if (err) err->Release();
    return SUCCEEDED(hr) && (*outBlob != nullptr);
}

// Acquire DX11 PresentLock (+0x1620, outer) THEN ImmediateContextCs (+0x15F8, inner)
// Matches rng_tas.dll's DrainDx11GpuSEH lock order (strictly deadlock-free!).
struct ScopedDx11Locks {
    LPCRITICAL_SECTION presentCs = nullptr;
    LPCRITICAL_SECTION immCtxCs  = nullptr;

    explicit ScopedDx11Locks(std::uintptr_t d3dRender) noexcept {
        if (d3dRender) {
            presentCs = reinterpret_cast<LPCRITICAL_SECTION>(d3dRender + addr::kOffD3DPresentLock);
            immCtxCs  = reinterpret_cast<LPCRITICAL_SECTION>(d3dRender + addr::kOffD3DImmediateContextCs);
            ::EnterCriticalSection(presentCs);
            ::EnterCriticalSection(immCtxCs);
        }
    }
    ~ScopedDx11Locks() noexcept {
        if (immCtxCs)  ::LeaveCriticalSection(immCtxCs);
        if (presentCs) ::LeaveCriticalSection(presentCs);
    }
    ScopedDx11Locks(const ScopedDx11Locks&) = delete;
    ScopedDx11Locks& operator=(const ScopedDx11Locks&) = delete;
};

// ---- DX11 Backend Implementation ----

class Dx11OverlayBackend final : public IOverlayBackend {
public:
    const char* Name() const override { return "mhw_overlay_dx11"; }
    bool        IsDx12() const override { return false; }

    bool QueryFrameInfo(void* d3dRenderVoid,
                        float userHdrWhiteNits,
                        RenderFrameParams& outParams) override {
        outParams = RenderFrameParams{};
        const auto d3dRender = reinterpret_cast<std::uintptr_t>(d3dRenderVoid);
        if (!addr::IsValidUserPtr(d3dRender)) return false;

        if (*reinterpret_cast<const uint8_t*>(d3dRender + addr::kOffD3DOccludedByte) != 0U) return false;
        if (*reinterpret_cast<const uint32_t*>(d3dRender + addr::kOffD3DSwapChainCount) == 0U) return false;

        auto* dev  = *reinterpret_cast<ID3D11Device* const*>(d3dRender + addr::kOffD3DDevice11);
        auto* ctx  = *reinterpret_cast<ID3D11DeviceContext* const*>(d3dRender + addr::kOffD3DContext11);
        auto* swap = *reinterpret_cast<IDXGISwapChain* const*>(d3dRender + addr::kOffD3DSwapChain11);
        HWND  hwnd = *reinterpret_cast<HWND const*>(d3dRender + addr::kOffD3DSwapHwnd);
        if (!dev || !ctx || !swap) return false;

        D3D11_TEXTURE2D_DESC bbDesc{};
        bool gotDesc = false;
        {
            auto* cs = reinterpret_cast<LPCRITICAL_SECTION>(d3dRender + addr::kOffD3DPresentLock);
            ::EnterCriticalSection(cs);
            ID3D11Texture2D* backBuf = nullptr;
            if (SUCCEEDED(swap->GetBuffer(0, IID_PPV_ARGS(&backBuf))) && backBuf) {
                backBuf->GetDesc(&bbDesc);
                backBuf->Release(); // NEVER cache swapchain backbuffer across frames!
                gotDesc = (bbDesc.Width > 0U && bbDesc.Height > 0U);
            }
            ::LeaveCriticalSection(cs);
        }
        if (!gotDesc) return false;

        const DXGI_FORMAT rtvFmt = ResolveTypedRtvFormat(bbDesc.Format);
        HdrInfo hdr{};
        ResolveHdrInfoSEH(GetExeBase(), rtvFmt, userHdrWhiteNits, hdr);

        outParams.d3dRender        = d3dRenderVoid;
        outParams.hwnd             = hwnd;
        outParams.backbufferWidth  = bbDesc.Width;
        outParams.backbufferHeight = bbDesc.Height;
        outParams.hdr              = hdr;
        return true;
    }

    bool PrepareFrame(const RenderFrameParams& params,
                      const FontAtlasPixels& fontPixels,
                      const std::vector<TextureOp>& texOps) override {
        const auto d3dRender = reinterpret_cast<std::uintptr_t>(params.d3dRender);
        if (!addr::IsValidUserPtr(d3dRender)) return false;

        auto* dev = *reinterpret_cast<ID3D11Device* const*>(d3dRender + addr::kOffD3DDevice11);
        auto* ctx = *reinterpret_cast<ID3D11DeviceContext* const*>(d3dRender + addr::kOffD3DContext11);
        if (!dev || !ctx) return false;

        // Steady-state lock-free fast path: skip PresentLock + ImmediateContextCs when ready.
        if (m_device == dev && m_imguiVs && m_imguiPs && m_fontSrv &&
            !params.fontAtlasDirty && m_fontAtlasGen == fontPixels.generation &&
            texOps.empty()) {
            return true;
        }

        ScopedDx11Locks locks(d3dRender);

        if (!ensureDeviceResources(dev)) {
            return false;
        }

        // Upload / rebuild font atlas if dirty or missing
        if ((params.fontAtlasDirty || !m_fontSrv || m_fontAtlasGen != fontPixels.generation) &&
            fontPixels.rgba32 != nullptr && fontPixels.width > 0 && fontPixels.height > 0) {
            if (!uploadFontAtlas(dev, fontPixels)) {
                return false;
            }
        }

        // Commit pending dynamic RGBA texture ops
        for (const TextureOp& op : texOps) {
            processTextureOp(dev, ctx, op);
        }
        return true;
    }

    bool RenderDrawData(const RenderFrameParams& params,
                        ImDrawData* drawData) override {
        if (!drawData || drawData->DisplaySize.x <= 0.0f || drawData->DisplaySize.y <= 0.0f) {
            return true;
        }
        if (drawData->CmdListsCount <= 0 || drawData->TotalVtxCount <= 0) {
            return true;
        }

        const auto d3dRender = reinterpret_cast<std::uintptr_t>(params.d3dRender);
        if (!addr::IsValidUserPtr(d3dRender)) return false;

        auto* dev  = *reinterpret_cast<ID3D11Device* const*>(d3dRender + addr::kOffD3DDevice11);
        auto* ctx  = *reinterpret_cast<ID3D11DeviceContext* const*>(d3dRender + addr::kOffD3DContext11);
        auto* swap = *reinterpret_cast<IDXGISwapChain* const*>(d3dRender + addr::kOffD3DSwapChain11);
        if (!dev || !ctx || !swap) return false;

        ScopedDx11Locks locks(d3dRender);

        if (!ensureDeviceResources(dev)) {
            return false;
        }

        // Acquire transient backbuffer + RTV (ALWAYS released before returning!)
        ID3D11Texture2D* backBuf = nullptr;
        if (FAILED(swap->GetBuffer(0, IID_PPV_ARGS(&backBuf))) || !backBuf) {
            return false;
        }

        D3D11_TEXTURE2D_DESC bbDesc{};
        backBuf->GetDesc(&bbDesc);
        const DXGI_FORMAT rtvFmt = ResolveTypedRtvFormat(bbDesc.Format);

        D3D11_RENDER_TARGET_VIEW_DESC rtvDesc{};
        rtvDesc.Format        = rtvFmt;
        rtvDesc.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;
        ID3D11RenderTargetView* bbRtv = nullptr;
        const HRESULT hrRtv = dev->CreateRenderTargetView(backBuf, &rtvDesc, &bbRtv);
        backBuf->Release();
        if (FAILED(hrRtv) || !bbRtv) {
            return false;
        }

        if (!uploadGeometryBuffers(dev, ctx, drawData)) {
            bbRtv->Release();
            return false;
        }

        D3D11PipelineBackup backup{};
        backup.capture(ctx);

        // Clear unused shader stages only when non-null
        if (backup.gs) ctx->GSSetShader(nullptr, nullptr, 0);
        if (backup.hs) ctx->HSSetShader(nullptr, nullptr, 0);
        if (backup.ds) ctx->DSSetShader(nullptr, nullptr, 0);
        if (backup.cs) ctx->CSSetShader(nullptr, nullptr, 0);

        // Upload per-frame HDR mode & white nits constants for unified ImGui pixel shader
        D3D11_MAPPED_SUBRESOURCE hdrMap{};
        if (SUCCEEDED(ctx->Map(m_hdrCb, 0, D3D11_MAP_WRITE_DISCARD, 0, &hdrMap))) {
            auto* cb = static_cast<HdrConstants*>(hdrMap.pData);
            cb->targetNits = params.hdr.effectiveWhiteNits;
            cb->hdrMode    = static_cast<uint32_t>(params.hdr.mode);
            cb->pad[0]     = 0.0f;
            cb->pad[1]     = 0.0f;
            ctx->Unmap(m_hdrCb, 0);
        }

        // Direct draw onto transient backbuffer RTV for ALL modes (SDR, HDR10 PQ, scRGB)
        ctx->OMSetRenderTargets(1, &bbRtv, nullptr);
        drawImGuiLists(ctx, drawData, bbRtv);

        backup.restore(ctx);
        bbRtv->Release();
        return true;
    }

    void WaitForIdle() override {
        // DX11 ImmediateContext is serialized via ImmediateContextCs; no explicit fence wait needed.
    }

    void Shutdown() override {
        releaseAllDeviceObjects();
        if (m_imguiVsBlob) { m_imguiVsBlob->Release(); m_imguiVsBlob = nullptr; }
        if (m_imguiPsBlob) { m_imguiPsBlob->Release(); m_imguiPsBlob = nullptr; }
        m_shadersTried = false;
    }

private:
    bool ensureShaderBlobs() noexcept {
        if (m_imguiVsBlob && m_imguiPsBlob) return true;
        if (m_shadersTried) return false;
        m_shadersTried = true;

        pD3DCompile fnCompile = ResolveD3DCompileFn();
        if (!fnCompile) return false;

        return CompileShader(fnCompile, kImGuiVsHlsl, "imgui_vs.hlsl", "main", "vs_4_0", &m_imguiVsBlob) &&
               CompileShader(fnCompile, kImGuiPsHlsl, "imgui_ps.hlsl", "main", "ps_4_0", &m_imguiPsBlob);
    }

    void releaseAllDeviceObjects() noexcept {
        for (auto& slot : m_dynTextures) {
            slot.release();
        }
        ResetAllTextureBackendIds();

        if (m_fontSrv) { m_fontSrv->Release(); m_fontSrv = nullptr; }
        if (m_fontTex) { m_fontTex->Release(); m_fontTex = nullptr; }
        m_fontAtlasGen = 0U;
        if (ImGui::GetCurrentContext()) {
            ImGui::GetIO().Fonts->SetTexID(0);
        }

        if (m_vb)            { m_vb->Release();            m_vb            = nullptr; }
        if (m_ib)            { m_ib->Release();            m_ib            = nullptr; }
        m_vbCapacity = 0;
        m_ibCapacity = 0;

        if (m_vtxCb)         { m_vtxCb->Release();         m_vtxCb         = nullptr; }
        if (m_hdrCb)         { m_hdrCb->Release();         m_hdrCb         = nullptr; }
        if (m_sampler)       { m_sampler->Release();       m_sampler       = nullptr; }
        if (m_blendImGui)    { m_blendImGui->Release();    m_blendImGui    = nullptr; }
        if (m_rastScissor)   { m_rastScissor->Release();   m_rastScissor   = nullptr; }
        if (m_depthDisabled) { m_depthDisabled->Release(); m_depthDisabled = nullptr; }
        if (m_inputLayout)   { m_inputLayout->Release();   m_inputLayout   = nullptr; }
        if (m_imguiVs)       { m_imguiVs->Release();       m_imguiVs       = nullptr; }
        if (m_imguiPs)       { m_imguiPs->Release();       m_imguiPs       = nullptr; }
        m_device = nullptr;
    }

    bool ensureDeviceResources(ID3D11Device* dev) noexcept {
        if (m_device != dev) {
            releaseAllDeviceObjects();
            m_device = dev;
        }
        if (m_imguiVs && m_imguiPs && m_inputLayout && m_blendImGui &&
            m_rastScissor && m_depthDisabled && m_sampler && m_vtxCb && m_hdrCb) {
            return true;
        }
        if (!ensureShaderBlobs()) return false;

        if (!m_imguiVs && FAILED(dev->CreateVertexShader(
                m_imguiVsBlob->GetBufferPointer(), m_imguiVsBlob->GetBufferSize(), nullptr, &m_imguiVs))) {
            return false;
        }
        if (!m_imguiPs && FAILED(dev->CreatePixelShader(
                m_imguiPsBlob->GetBufferPointer(), m_imguiPsBlob->GetBufferSize(), nullptr, &m_imguiPs))) {
            return false;
        }

        if (!m_inputLayout) {
            const D3D11_INPUT_ELEMENT_DESC layout[] = {
                { "POSITION", 0, DXGI_FORMAT_R32G32_FLOAT,   0, static_cast<UINT>(offsetof(ImDrawVert, pos)), D3D11_INPUT_PER_VERTEX_DATA, 0 },
                { "TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT,   0, static_cast<UINT>(offsetof(ImDrawVert, uv)),  D3D11_INPUT_PER_VERTEX_DATA, 0 },
                { "COLOR",    0, DXGI_FORMAT_R8G8B8A8_UNORM, 0, static_cast<UINT>(offsetof(ImDrawVert, col)), D3D11_INPUT_PER_VERTEX_DATA, 0 },
            };
            if (FAILED(dev->CreateInputLayout(layout, 3,
                    m_imguiVsBlob->GetBufferPointer(), m_imguiVsBlob->GetBufferSize(), &m_inputLayout))) {
                return false;
            }
        }

        if (!m_vtxCb) {
            D3D11_BUFFER_DESC cbd{};
            cbd.ByteWidth      = sizeof(VertexConstants);
            cbd.Usage          = D3D11_USAGE_DYNAMIC;
            cbd.BindFlags      = D3D11_BIND_CONSTANT_BUFFER;
            cbd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
            if (FAILED(dev->CreateBuffer(&cbd, nullptr, &m_vtxCb))) return false;
        }

        if (!m_hdrCb) {
            D3D11_BUFFER_DESC cbd{};
            cbd.ByteWidth      = sizeof(HdrConstants);
            cbd.Usage          = D3D11_USAGE_DYNAMIC;
            cbd.BindFlags      = D3D11_BIND_CONSTANT_BUFFER;
            cbd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
            if (FAILED(dev->CreateBuffer(&cbd, nullptr, &m_hdrCb))) return false;
        }

        if (!m_blendImGui) {
            D3D11_BLEND_DESC bd{};
            bd.RenderTarget[0].BlendEnable           = TRUE;
            bd.RenderTarget[0].SrcBlend              = D3D11_BLEND_SRC_ALPHA;
            bd.RenderTarget[0].DestBlend             = D3D11_BLEND_INV_SRC_ALPHA;
            bd.RenderTarget[0].BlendOp               = D3D11_BLEND_OP_ADD;
            bd.RenderTarget[0].SrcBlendAlpha         = D3D11_BLEND_ONE;
            bd.RenderTarget[0].DestBlendAlpha        = D3D11_BLEND_INV_SRC_ALPHA;
            bd.RenderTarget[0].BlendOpAlpha          = D3D11_BLEND_OP_ADD;
            bd.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
            if (FAILED(dev->CreateBlendState(&bd, &m_blendImGui))) return false;
        }

        if (!m_rastScissor) {
            D3D11_RASTERIZER_DESC rd{};
            rd.FillMode        = D3D11_FILL_SOLID;
            rd.CullMode        = D3D11_CULL_NONE;
            rd.ScissorEnable   = TRUE;
            rd.DepthClipEnable = TRUE;
            if (FAILED(dev->CreateRasterizerState(&rd, &m_rastScissor))) return false;
        }

        if (!m_depthDisabled) {
            D3D11_DEPTH_STENCIL_DESC dd{};
            dd.DepthEnable   = FALSE;
            dd.StencilEnable = FALSE;
            if (FAILED(dev->CreateDepthStencilState(&dd, &m_depthDisabled))) return false;
        }

        if (!m_sampler) {
            D3D11_SAMPLER_DESC sd{};
            sd.Filter         = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
            sd.AddressU       = D3D11_TEXTURE_ADDRESS_CLAMP;
            sd.AddressV       = D3D11_TEXTURE_ADDRESS_CLAMP;
            sd.AddressW       = D3D11_TEXTURE_ADDRESS_CLAMP;
            sd.ComparisonFunc = D3D11_COMPARISON_ALWAYS;
            if (FAILED(dev->CreateSamplerState(&sd, &m_sampler))) return false;
        }

        if (ImGui::GetCurrentContext()) {
            ImGuiIO& io = ImGui::GetIO();
            io.BackendRendererName = "mhw_overlay_dx11";
            io.BackendFlags |= ImGuiBackendFlags_RendererHasVtxOffset;
        }
        return true;
    }

    bool uploadFontAtlas(ID3D11Device* dev, const FontAtlasPixels& fontPixels) noexcept {
        if (m_fontSrv) { m_fontSrv->Release(); m_fontSrv = nullptr; }
        if (m_fontTex) { m_fontTex->Release(); m_fontTex = nullptr; }

        D3D11_TEXTURE2D_DESC td{};
        td.Width            = static_cast<UINT>(fontPixels.width);
        td.Height           = static_cast<UINT>(fontPixels.height);
        td.MipLevels        = 1;
        td.ArraySize        = 1;
        td.Format           = DXGI_FORMAT_R8G8B8A8_UNORM;
        td.SampleDesc.Count = 1;
        td.Usage            = D3D11_USAGE_DEFAULT;
        td.BindFlags        = D3D11_BIND_SHADER_RESOURCE;

        D3D11_SUBRESOURCE_DATA initData{};
        initData.pSysMem     = fontPixels.rgba32;
        initData.SysMemPitch = static_cast<UINT>(fontPixels.width * 4);

        if (FAILED(dev->CreateTexture2D(&td, &initData, &m_fontTex)) || !m_fontTex) {
            return false;
        }

        D3D11_SHADER_RESOURCE_VIEW_DESC sd{};
        sd.Format              = DXGI_FORMAT_R8G8B8A8_UNORM;
        sd.ViewDimension       = D3D11_SRV_DIMENSION_TEXTURE2D;
        sd.Texture2D.MipLevels = 1;
        if (FAILED(dev->CreateShaderResourceView(m_fontTex, &sd, &m_fontSrv)) || !m_fontSrv) {
            m_fontTex->Release();
            m_fontTex = nullptr;
            return false;
        }

        m_fontAtlasGen = fontPixels.generation;
        if (ImGui::GetCurrentContext()) {
            ImGui::GetIO().Fonts->SetTexID(
                static_cast<ImTextureID>(reinterpret_cast<std::uintptr_t>(m_fontSrv)));
        }
        return true;
    }

    void processTextureOp(ID3D11Device* dev,
                          ID3D11DeviceContext* ctx,
                          const TextureOp& op) noexcept {
        if (op.slotIndex == 0U || op.slotIndex > kMaxDynamicTextures) {
            return;
        }
        Dx11DynTexSlot& slot = m_dynTextures[op.slotIndex];

        if (op.type == TextureOpType::Destroy) {
            if (slot.handle == op.handle) {
                slot.release();
            }
            SetTextureBackendId(op.handle, 0ULL);
            return;
        }

        // CreateOrUpdate
        if (op.width == 0U || op.height == 0U || op.width > kMaxTextureDim || op.height > kMaxTextureDim) {
            SetTextureBackendId(op.handle, 0ULL);
            return;
        }
        const std::size_t expectedBytes = static_cast<std::size_t>(op.width) * static_cast<std::size_t>(op.height) * 4U;
        if (op.rgbaPixels.size() < expectedBytes) {
            SetTextureBackendId(op.handle, 0ULL);
            return;
        }

        if (slot.tex && slot.srv && slot.handle == op.handle &&
            slot.width == op.width && slot.height == op.height) {
            ctx->UpdateSubresource(slot.tex, 0U, nullptr, op.rgbaPixels.data(), op.width * 4U, 0U);
            SetTextureBackendId(op.handle, static_cast<uint64_t>(reinterpret_cast<std::uintptr_t>(slot.srv)));
            return;
        }

        slot.release();

        D3D11_TEXTURE2D_DESC td{};
        td.Width            = op.width;
        td.Height           = op.height;
        td.MipLevels        = 1;
        td.ArraySize        = 1;
        td.Format           = DXGI_FORMAT_R8G8B8A8_UNORM;
        td.SampleDesc.Count = 1;
        td.Usage            = D3D11_USAGE_DEFAULT;
        td.BindFlags        = D3D11_BIND_SHADER_RESOURCE;

        D3D11_SUBRESOURCE_DATA initData{};
        initData.pSysMem     = op.rgbaPixels.data();
        initData.SysMemPitch = op.width * 4U;

        if (FAILED(dev->CreateTexture2D(&td, &initData, &slot.tex)) || !slot.tex) {
            SetTextureBackendId(op.handle, 0ULL);
            return;
        }

        D3D11_SHADER_RESOURCE_VIEW_DESC sd{};
        sd.Format              = DXGI_FORMAT_R8G8B8A8_UNORM;
        sd.ViewDimension       = D3D11_SRV_DIMENSION_TEXTURE2D;
        sd.Texture2D.MipLevels = 1;
        if (FAILED(dev->CreateShaderResourceView(slot.tex, &sd, &slot.srv)) || !slot.srv) {
            slot.release();
            SetTextureBackendId(op.handle, 0ULL);
            return;
        }

        slot.handle = op.handle;
        slot.width  = op.width;
        slot.height = op.height;
        SetTextureBackendId(op.handle, static_cast<uint64_t>(reinterpret_cast<std::uintptr_t>(slot.srv)));
    }

    bool uploadGeometryBuffers(ID3D11Device* dev,
                               ID3D11DeviceContext* ctx,
                               ImDrawData* drawData) noexcept {
        if (!m_vb || m_vbCapacity < drawData->TotalVtxCount) {
            if (m_vb) { m_vb->Release(); m_vb = nullptr; }
            m_vbCapacity = drawData->TotalVtxCount + 5000;
            D3D11_BUFFER_DESC bd{};
            bd.Usage          = D3D11_USAGE_DYNAMIC;
            bd.ByteWidth      = static_cast<UINT>(m_vbCapacity) * sizeof(ImDrawVert);
            bd.BindFlags      = D3D11_BIND_VERTEX_BUFFER;
            bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
            if (FAILED(dev->CreateBuffer(&bd, nullptr, &m_vb)) || !m_vb) {
                m_vbCapacity = 0;
                return false;
            }
        }
        if (!m_ib || m_ibCapacity < drawData->TotalIdxCount) {
            if (m_ib) { m_ib->Release(); m_ib = nullptr; }
            m_ibCapacity = drawData->TotalIdxCount + 10000;
            D3D11_BUFFER_DESC bd{};
            bd.Usage          = D3D11_USAGE_DYNAMIC;
            bd.ByteWidth      = static_cast<UINT>(m_ibCapacity) * sizeof(ImDrawIdx);
            bd.BindFlags      = D3D11_BIND_INDEX_BUFFER;
            bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
            if (FAILED(dev->CreateBuffer(&bd, nullptr, &m_ib)) || !m_ib) {
                m_ibCapacity = 0;
                return false;
            }
        }

        D3D11_MAPPED_SUBRESOURCE vtxMap{}, idxMap{};
        if (FAILED(ctx->Map(m_vb, 0, D3D11_MAP_WRITE_DISCARD, 0, &vtxMap))) return false;
        if (FAILED(ctx->Map(m_ib, 0, D3D11_MAP_WRITE_DISCARD, 0, &idxMap))) {
            ctx->Unmap(m_vb, 0);
            return false;
        }

        auto* vtxDst = static_cast<ImDrawVert*>(vtxMap.pData);
        auto* idxDst = static_cast<ImDrawIdx*>(idxMap.pData);
        for (int n = 0; n < drawData->CmdListsCount; ++n) {
            const ImDrawList* cmdList = drawData->CmdLists[n];
            std::memcpy(vtxDst, cmdList->VtxBuffer.Data, static_cast<std::size_t>(cmdList->VtxBuffer.Size) * sizeof(ImDrawVert));
            std::memcpy(idxDst, cmdList->IdxBuffer.Data, static_cast<std::size_t>(cmdList->IdxBuffer.Size) * sizeof(ImDrawIdx));
            vtxDst += cmdList->VtxBuffer.Size;
            idxDst += cmdList->IdxBuffer.Size;
        }
        ctx->Unmap(m_vb, 0);
        ctx->Unmap(m_ib, 0);
        return true;
    }

    void setupImGuiRenderState(ID3D11DeviceContext* ctx,
                               ImDrawData* drawData,
                               ID3D11RenderTargetView* targetRtv) noexcept {
        ctx->OMSetRenderTargets(1, &targetRtv, nullptr);

        D3D11_VIEWPORT vp{};
        vp.Width    = drawData->DisplaySize.x;
        vp.Height   = drawData->DisplaySize.y;
        vp.MinDepth = 0.0f;
        vp.MaxDepth = 1.0f;
        ctx->RSSetViewports(1, &vp);

        D3D11_MAPPED_SUBRESOURCE mapped{};
        if (SUCCEEDED(ctx->Map(m_vtxCb, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
            auto* cb = static_cast<VertexConstants*>(mapped.pData);
            const float L = drawData->DisplayPos.x;
            const float R = drawData->DisplayPos.x + drawData->DisplaySize.x;
            const float T = drawData->DisplayPos.y;
            const float B = drawData->DisplayPos.y + drawData->DisplaySize.y;
            const float mvp[4][4] = {
                { 2.0f / (R - L),     0.0f,               0.0f, 0.0f },
                { 0.0f,               2.0f / (T - B),     0.0f, 0.0f },
                { 0.0f,               0.0f,               0.5f, 0.0f },
                { (R + L) / (L - R),  (T + B) / (B - T),  0.5f, 1.0f },
            };
            std::memcpy(cb->mvp, mvp, sizeof(mvp));
            ctx->Unmap(m_vtxCb, 0);
        }

        const UINT stride = sizeof(ImDrawVert);
        const UINT offset = 0U;
        ctx->IASetInputLayout(m_inputLayout);
        ctx->IASetVertexBuffers(0, 1, &m_vb, &stride, &offset);
        ctx->IASetIndexBuffer(m_ib, sizeof(ImDrawIdx) == 2 ? DXGI_FORMAT_R16_UINT : DXGI_FORMAT_R32_UINT, 0U);
        ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        ctx->VSSetShader(m_imguiVs, nullptr, 0);
        ctx->VSSetConstantBuffers(0, 1, &m_vtxCb);
        ctx->PSSetShader(m_imguiPs, nullptr, 0);
        ctx->PSSetConstantBuffers(0, 1, &m_hdrCb);
        ctx->PSSetSamplers(0, 1, &m_sampler);
        const FLOAT bf[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
        ctx->OMSetBlendState(m_blendImGui, bf, 0xFFFFFFFFU);
        ctx->OMSetDepthStencilState(m_depthDisabled, 0U);
        ctx->RSSetState(m_rastScissor);
    }

    void drawImGuiLists(ID3D11DeviceContext* ctx,
                        ImDrawData* drawData,
                        ID3D11RenderTargetView* targetRtv) noexcept {
        setupImGuiRenderState(ctx, drawData, targetRtv);

        const ImVec2 clipOff = drawData->DisplayPos;
        int globalIdxOff = 0;
        int globalVtxOff = 0;

        for (int n = 0; n < drawData->CmdListsCount; ++n) {
            const ImDrawList* cmdList = drawData->CmdLists[n];
            for (int cmdIdx = 0; cmdIdx < cmdList->CmdBuffer.Size; ++cmdIdx) {
                const ImDrawCmd* pcmd = &cmdList->CmdBuffer[cmdIdx];
                if (pcmd->UserCallback != nullptr) {
                    if (pcmd->UserCallback == ImDrawCallback_ResetRenderState) {
                        setupImGuiRenderState(ctx, drawData, targetRtv);
                    } else {
                        pcmd->UserCallback(cmdList, pcmd);
                    }
                } else {
                    const ImVec2 clipMin(pcmd->ClipRect.x - clipOff.x, pcmd->ClipRect.y - clipOff.y);
                    const ImVec2 clipMax(pcmd->ClipRect.z - clipOff.x, pcmd->ClipRect.w - clipOff.y);
                    if (clipMax.x <= clipMin.x || clipMax.y <= clipMin.y) continue;

                    const D3D11_RECT r = {
                        static_cast<LONG>(clipMin.x),
                        static_cast<LONG>(clipMin.y),
                        static_cast<LONG>(clipMax.x),
                        static_cast<LONG>(clipMax.y)
                    };
                    ctx->RSSetScissorRects(1, &r);

                    auto* srv = reinterpret_cast<ID3D11ShaderResourceView*>(static_cast<std::uintptr_t>(pcmd->GetTexID()));
                    if (!srv) srv = m_fontSrv;
                    if (srv) {
                        ctx->PSSetShaderResources(0, 1, &srv);
                        ctx->DrawIndexed(pcmd->ElemCount,
                                         pcmd->IdxOffset + static_cast<UINT>(globalIdxOff),
                                         static_cast<INT>(pcmd->VtxOffset) + globalVtxOff);
                    }
                }
            }
            globalIdxOff += cmdList->IdxBuffer.Size;
            globalVtxOff += cmdList->VtxBuffer.Size;
        }
    }

    ID3DBlob*                 m_imguiVsBlob       = nullptr;
    ID3DBlob*                 m_imguiPsBlob       = nullptr;
    bool                      m_shadersTried      = false;

    ID3D11Device*             m_device            = nullptr;
    ID3D11VertexShader*       m_imguiVs           = nullptr;
    ID3D11PixelShader*        m_imguiPs           = nullptr;
    ID3D11InputLayout*        m_inputLayout       = nullptr;
    ID3D11Buffer*             m_vtxCb             = nullptr;
    ID3D11Buffer*             m_hdrCb             = nullptr;
    ID3D11SamplerState*       m_sampler           = nullptr;
    ID3D11BlendState*         m_blendImGui        = nullptr;
    ID3D11RasterizerState*    m_rastScissor       = nullptr;
    ID3D11DepthStencilState*  m_depthDisabled     = nullptr;

    ID3D11Buffer*             m_vb                = nullptr;
    ID3D11Buffer*             m_ib                = nullptr;
    int                       m_vbCapacity        = 0;
    int                       m_ibCapacity        = 0;

    ID3D11Texture2D*          m_fontTex           = nullptr;
    ID3D11ShaderResourceView* m_fontSrv           = nullptr;
    uint32_t                  m_fontAtlasGen      = 0U;

    std::array<Dx11DynTexSlot, kMaxDynamicTextures + 1U> m_dynTextures{};
};

Dx11OverlayBackend g_dx11Backend;

} // namespace

IOverlayBackend* GetDx11Backend() {
    return &g_dx11Backend;
}

} // namespace mhw_overlay
