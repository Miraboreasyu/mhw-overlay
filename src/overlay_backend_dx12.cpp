#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#include "overlay_backend.h"
#include "overlay_addresses.h"

#include <windows.h>
#include <d3d12.h>
#include <d3dcompiler.h>
#include <dxgi1_4.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <vector>

#include "imgui.h"

namespace mhw_overlay {
namespace {

constexpr uint32_t kFrameRingCount  = 4U;
constexpr uint32_t kSrvHeapCapacity = 256U;
constexpr uint32_t kSrvSlotFont     = 0U;
constexpr uint32_t kSrvSlotDynBase  = 1U; // slotIndex (1..252) -> heap index (1..252)

// ---- HLSL Shaders (SM 5.0, dynamically compiled via d3dcompiler_47.dll) ----

constexpr const char* kImGuiVsHlsl12 = R"(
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

constexpr const char* kImGuiPsHlsl12 = R"(
cbuffer HdrCB : register(b0) {
    float gTargetNits;
    uint  gHdrMode;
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

struct HdrRootConstants {
    float    targetNits;
    uint32_t hdrMode;
};
static_assert(sizeof(HdrRootConstants) == 8, "HdrRootConstants must be 2 dwords");

struct Dx12DynTexSlot {
    MhwOverlayTexHandle handle = MHW_OVERLAY_INVALID_HANDLE;
    ID3D12Resource*     tex    = nullptr;
    uint32_t            width  = 0U;
    uint32_t            height = 0U;
};

struct PendingTexUpload {
    ID3D12Resource* dstTex       = nullptr; // non-owning; owned by m_fontTex or m_dynTextures[i].tex
    ID3D12Resource* uploadBuf    = nullptr; // owning; moved to deferred release once submitted
    uint32_t        width        = 0U;
    uint32_t        height       = 0U;
    uint32_t        rowPitch     = 0U;
    bool            alreadyInPsr = false;   // true if updating existing texture currently in PIXEL_SHADER_RESOURCE
};

struct DeferredRelease {
    ID3D12Resource* resource    = nullptr;
    UINT64          retireFence = 0ULL;
};

// ---- Helpers ----

std::uintptr_t GetExeBase12() noexcept {
    static const std::uintptr_t kBase = reinterpret_cast<std::uintptr_t>(::GetModuleHandleW(nullptr));
    return kBase;
}

DXGI_FORMAT ResolveTypedRtvFormat12(DXGI_FORMAT fmt) noexcept {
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

void ResolveHdrInfo12SEH(std::uintptr_t exeBase,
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

pD3DCompile ResolveD3DCompileFn12() noexcept {
    HMODULE mod = ::GetModuleHandleW(L"d3dcompiler_47.dll");
    if (!mod) mod = ::LoadLibraryW(L"d3dcompiler_47.dll");
    if (!mod) return nullptr;
    return reinterpret_cast<pD3DCompile>(::GetProcAddress(mod, "D3DCompile"));
}

bool CompileShader12(pD3DCompile fnCompile,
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

D3D12_RESOURCE_BARRIER MakeTransitionBarrier(ID3D12Resource* res,
                                             D3D12_RESOURCE_STATES before,
                                             D3D12_RESOURCE_STATES after) noexcept {
    D3D12_RESOURCE_BARRIER b{};
    b.Type                   = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition.pResource   = res;
    b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    b.Transition.StateBefore = before;
    b.Transition.StateAfter  = after;
    return b;
}

D3D12_HEAP_PROPERTIES MakeHeapProps(D3D12_HEAP_TYPE type) noexcept {
    D3D12_HEAP_PROPERTIES hp{};
    hp.Type                 = type;
    hp.CPUPageProperty      = D3D12_CPU_PAGE_PROPERTY_UNKNOWN;
    hp.MemoryPoolPreference = D3D12_MEMORY_POOL_UNKNOWN;
    hp.CreationNodeMask     = 1;
    hp.VisibleNodeMask      = 1;
    return hp;
}

D3D12_RESOURCE_DESC MakeBufferDesc(UINT64 byteSize) noexcept {
    D3D12_RESOURCE_DESC d{};
    d.Dimension          = D3D12_RESOURCE_DIMENSION_BUFFER;
    d.Alignment          = 0;
    d.Width              = byteSize;
    d.Height             = 1;
    d.DepthOrArraySize   = 1;
    d.MipLevels          = 1;
    d.Format             = DXGI_FORMAT_UNKNOWN;
    d.SampleDesc.Count   = 1;
    d.SampleDesc.Quality = 0;
    d.Layout             = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    d.Flags              = D3D12_RESOURCE_FLAG_NONE;
    return d;
}

// ---- DX12 Backend Implementation ----

class Dx12OverlayBackend final : public IOverlayBackend {
public:
    const char* Name() const override { return "mhw_overlay_dx12"; }
    bool        IsDx12() const override { return true; }

    bool QueryFrameInfo(void* d3dRenderVoid,
                        float userHdrWhiteNits,
                        RenderFrameParams& outParams) override {
        outParams = RenderFrameParams{};
        const auto d3dRender = reinterpret_cast<std::uintptr_t>(d3dRenderVoid);
        if (!addr::IsValidUserPtr(d3dRender)) return false;

        if (*reinterpret_cast<const uint8_t*>(d3dRender + addr::kOffD3DOccludedByte) != 0U) return false;
        if (*reinterpret_cast<const uint32_t*>(d3dRender + addr::kOffD3DSwapChainCount) == 0U) return false;

        auto* dev     = *reinterpret_cast<ID3D12Device* const*>(d3dRender + addr::kOffD3DDevice12);
        auto* queue   = *reinterpret_cast<ID3D12CommandQueue* const*>(d3dRender + addr::kOffD3DCmdQueue12);
        auto* swap    = *reinterpret_cast<IDXGISwapChain3* const*>(d3dRender + addr::kOffD3DSwapChain12);
        auto* rtvHeap = *reinterpret_cast<ID3D12DescriptorHeap* const*>(d3dRender + addr::kOffD3DRtvHeap12);
        HWND  hwnd    = *reinterpret_cast<HWND const*>(d3dRender + addr::kOffD3DSwapHwnd);
        if (!dev || !queue || !swap || !rtvHeap) return false;

        auto* cs = reinterpret_cast<LPCRITICAL_SECTION>(d3dRender + addr::kOffD3DPresentLock);
        ::EnterCriticalSection(cs);

        // Mirror cD3DRender::present12 fullscreen latch check!
        BOOL fsState = FALSE;
        swap->GetFullscreenState(&fsState, nullptr);
        const bool curFs  = (fsState != FALSE);
        const bool prevFs = (*reinterpret_cast<const uint8_t*>(d3dRender + addr::kOffD3DFullscreenLatch) != 0U);
        if (curFs != prevFs) {
            WaitForIdle();
            ::LeaveCriticalSection(cs);
            return false;
        }

        const UINT bbIdx = swap->GetCurrentBackBufferIndex();
        if (bbIdx >= 3U) {
            ::LeaveCriticalSection(cs);
            return false;
        }
        // NEVER AddRef MHW's backBuffers[bbIdx]!
        auto* backBuf = *reinterpret_cast<ID3D12Resource* const*>(
            d3dRender + addr::kOffD3DBackBuffers12 + static_cast<std::size_t>(bbIdx) * 8U);
        if (!backBuf) {
            ::LeaveCriticalSection(cs);
            return false;
        }

        const D3D12_RESOURCE_DESC bbDesc = backBuf->GetDesc();
        ::LeaveCriticalSection(cs);

        if (bbDesc.Width == 0ULL || bbDesc.Height == 0U) return false;

        const DXGI_FORMAT rtvFmt = ResolveTypedRtvFormat12(bbDesc.Format);
        HdrInfo hdr{};
        ResolveHdrInfo12SEH(GetExeBase12(), rtvFmt, userHdrWhiteNits, hdr);

        outParams.d3dRender        = d3dRenderVoid;
        outParams.hwnd             = hwnd;
        outParams.backbufferWidth  = static_cast<uint32_t>(bbDesc.Width);
        outParams.backbufferHeight = bbDesc.Height;
        outParams.hdr              = hdr;
        return true;
    }

    bool PrepareFrame(const RenderFrameParams& params,
                      const FontAtlasPixels& fontPixels,
                      const std::vector<TextureOp>& texOps) override {
        const auto d3dRender = reinterpret_cast<std::uintptr_t>(params.d3dRender);
        if (!addr::IsValidUserPtr(d3dRender)) return false;

        auto* dev = *reinterpret_cast<ID3D12Device* const*>(d3dRender + addr::kOffD3DDevice12);
        if (!dev) return false;

        if (!ensureCoreDeviceResources(dev)) {
            return false;
        }

        reapDeferredReleases();

        // Font atlas upload / rebuild
        if ((params.fontAtlasDirty || !m_fontTex || m_fontAtlasGen != fontPixels.generation) &&
            fontPixels.rgba32 != nullptr && fontPixels.width > 0 && fontPixels.height > 0) {
            if (!stageFontAtlasUpload(dev, fontPixels)) {
                return false;
            }
        }

        // Dynamic RGBA textures
        for (const TextureOp& op : texOps) {
            stageTextureOp(dev, op);
        }
        return true;
    }

    bool RenderDrawData(const RenderFrameParams& params,
                        ImDrawData* drawData) override {
        const bool hasDraw = (drawData != nullptr &&
                              drawData->DisplaySize.x > 0.0f &&
                              drawData->DisplaySize.y > 0.0f &&
                              drawData->CmdListsCount > 0 &&
                              drawData->TotalVtxCount > 0);
        if (!hasDraw && m_pendingUploads.empty()) {
            return true;
        }

        const auto d3dRender = reinterpret_cast<std::uintptr_t>(params.d3dRender);
        if (!addr::IsValidUserPtr(d3dRender)) return false;

        auto* dev     = *reinterpret_cast<ID3D12Device* const*>(d3dRender + addr::kOffD3DDevice12);
        auto* queue   = *reinterpret_cast<ID3D12CommandQueue* const*>(d3dRender + addr::kOffD3DCmdQueue12);
        auto* swap    = *reinterpret_cast<IDXGISwapChain3* const*>(d3dRender + addr::kOffD3DSwapChain12);
        auto* rtvHeap = *reinterpret_cast<ID3D12DescriptorHeap* const*>(d3dRender + addr::kOffD3DRtvHeap12);
        if (!dev || !queue || !swap || !rtvHeap) return false;

        auto* cs = reinterpret_cast<LPCRITICAL_SECTION>(d3dRender + addr::kOffD3DPresentLock);
        ::EnterCriticalSection(cs);

        // Mirror cD3DRender::present12 fullscreen latch check!
        BOOL fsState = FALSE;
        swap->GetFullscreenState(&fsState, nullptr);
        const bool curFs  = (fsState != FALSE);
        const bool prevFs = (*reinterpret_cast<const uint8_t*>(d3dRender + addr::kOffD3DFullscreenLatch) != 0U);
        if (curFs != prevFs) {
            WaitForIdle();
            ::LeaveCriticalSection(cs);
            return false;
        }

        const UINT bbIdx = swap->GetCurrentBackBufferIndex();
        if (bbIdx >= 3U) {
            ::LeaveCriticalSection(cs);
            return false;
        }
        auto* backBuf = *reinterpret_cast<ID3D12Resource* const*>(
            d3dRender + addr::kOffD3DBackBuffers12 + static_cast<std::size_t>(bbIdx) * 8U);
        if (!backBuf) {
            ::LeaveCriticalSection(cs);
            return false;
        }

        if (!ensureCoreDeviceResources(dev)) {
            ::LeaveCriticalSection(cs);
            return false;
        }

        const D3D12_RESOURCE_DESC bbDesc = backBuf->GetDesc();
        const DXGI_FORMAT rtvFmt = ResolveTypedRtvFormat12(bbDesc.Format);

        if (hasDraw) {
            if (!ensureBackbufferPso(dev, rtvFmt)) {
                ::LeaveCriticalSection(cs);
                return false;
            }
        }

        // Wait for this ring slot to become free
        const uint32_t curSlot = m_slotIndex;
        m_slotIndex = (curSlot + 1U) % kFrameRingCount;
        waitForFenceValue(m_slotFence[curSlot]);
        reapDeferredReleases();

        if (hasDraw && !uploadFrameGeometry(dev, curSlot, drawData)) {
            ::LeaveCriticalSection(cs);
            return false;
        }

        ID3D12CommandAllocator* alloc = m_allocs[curSlot];
        if (FAILED(alloc->Reset()) || FAILED(m_cmdList->Reset(alloc, nullptr))) {
            ::LeaveCriticalSection(cs);
            return false;
        }

        // 1. Execute any staged font / dynamic RGBA texture uploads first
        std::vector<ID3D12Resource*> stagedUploadBuffers;
        if (!m_pendingUploads.empty()) {
            stagedUploadBuffers.reserve(m_pendingUploads.size());
            for (const PendingTexUpload& up : m_pendingUploads) {
                if (up.dstTex && up.uploadBuf) {
                    if (up.alreadyInPsr) {
                        const D3D12_RESOURCE_BARRIER bPre = MakeTransitionBarrier(
                            up.dstTex,
                            D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,
                            D3D12_RESOURCE_STATE_COPY_DEST);
                        m_cmdList->ResourceBarrier(1, &bPre);
                    }

                    D3D12_TEXTURE_COPY_LOCATION dstLoc{};
                    dstLoc.pResource        = up.dstTex;
                    dstLoc.Type             = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
                    dstLoc.SubresourceIndex = 0;

                    D3D12_TEXTURE_COPY_LOCATION srcLoc{};
                    srcLoc.pResource                          = up.uploadBuf;
                    srcLoc.Type                               = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
                    srcLoc.PlacedFootprint.Offset             = 0;
                    srcLoc.PlacedFootprint.Footprint.Format   = DXGI_FORMAT_R8G8B8A8_UNORM;
                    srcLoc.PlacedFootprint.Footprint.Width    = up.width;
                    srcLoc.PlacedFootprint.Footprint.Height   = up.height;
                    srcLoc.PlacedFootprint.Footprint.Depth    = 1;
                    srcLoc.PlacedFootprint.Footprint.RowPitch = up.rowPitch;

                    m_cmdList->CopyTextureRegion(&dstLoc, 0, 0, 0, &srcLoc, nullptr);

                    const D3D12_RESOURCE_BARRIER bPost = MakeTransitionBarrier(
                        up.dstTex,
                        D3D12_RESOURCE_STATE_COPY_DEST,
                        D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
                    m_cmdList->ResourceBarrier(1, &bPost);
                }
                if (up.uploadBuf) {
                    stagedUploadBuffers.push_back(up.uploadBuf);
                }
            }
            m_pendingUploads.clear();
        }

        // 2. Render ImDrawData directly onto MHW's backbuffer (SDR, HDR10 PQ, and scRGB)
        if (hasDraw) {
            const uint32_t rtvDescSize = *reinterpret_cast<const uint32_t*>(
                d3dRender + addr::kOffD3DRtvDescSize12);
            const SIZE_T rtvStart = *reinterpret_cast<const SIZE_T*>(
                d3dRender + addr::kOffD3DRtvStart12);
            const D3D12_CPU_DESCRIPTOR_HANDLE bbRtvHandle{
                rtvStart + static_cast<SIZE_T>(bbIdx) * static_cast<SIZE_T>(rtvDescSize)
            };

            ID3D12DescriptorHeap* heaps[1] = { m_srvHeap };
            m_cmdList->SetDescriptorHeaps(1, heaps);

            const D3D12_RESOURCE_BARRIER bIn = MakeTransitionBarrier(
                backBuf,
                D3D12_RESOURCE_STATE_PRESENT,
                D3D12_RESOURCE_STATE_RENDER_TARGET);
            m_cmdList->ResourceBarrier(1, &bIn);

            m_cmdList->OMSetRenderTargets(1, &bbRtvHandle, FALSE, nullptr);
            recordImGuiDrawCommands(curSlot, drawData, m_psoImGui, params.hdr);

            const D3D12_RESOURCE_BARRIER bOut = MakeTransitionBarrier(
                backBuf,
                D3D12_RESOURCE_STATE_RENDER_TARGET,
                D3D12_RESOURCE_STATE_PRESENT);
            m_cmdList->ResourceBarrier(1, &bOut);
        }

        if (SUCCEEDED(m_cmdList->Close())) {
            ID3D12CommandList* lists[1] = { m_cmdList };
            queue->ExecuteCommandLists(1, lists);
            const UINT64 fv = ++m_nextFenceVal;
            queue->Signal(m_fence, fv);
            m_slotFence[curSlot] = fv;

            for (ID3D12Resource* ub : stagedUploadBuffers) {
                m_deferredReleases.push_back(DeferredRelease{ ub, fv });
            }
        } else {
            for (ID3D12Resource* ub : stagedUploadBuffers) {
                ub->Release();
            }
        }

        ::LeaveCriticalSection(cs);
        return true;
    }

    void WaitForIdle() override {
        waitForFenceValue(m_nextFenceVal);
        reapDeferredReleases();
    }

    void Shutdown() override {
        releaseAllDeviceObjects();
        if (m_imguiVsBlob) { m_imguiVsBlob->Release(); m_imguiVsBlob = nullptr; }
        if (m_imguiPsBlob) { m_imguiPsBlob->Release(); m_imguiPsBlob = nullptr; }
        m_shadersTried = false;
    }

private:
    D3D12_CPU_DESCRIPTOR_HANDLE srvCpuHandle(uint32_t idx) const noexcept {
        D3D12_CPU_DESCRIPTOR_HANDLE h = m_srvHeap->GetCPUDescriptorHandleForHeapStart();
        h.ptr += static_cast<SIZE_T>(idx) * static_cast<SIZE_T>(m_srvDescSize);
        return h;
    }

    D3D12_GPU_DESCRIPTOR_HANDLE srvGpuHandle(uint32_t idx) const noexcept {
        D3D12_GPU_DESCRIPTOR_HANDLE h = m_srvHeap->GetGPUDescriptorHandleForHeapStart();
        h.ptr += static_cast<UINT64>(idx) * static_cast<UINT64>(m_srvDescSize);
        return h;
    }

    void waitForFenceValue(UINT64 val) noexcept {
        if (!m_fence || !m_fenceEvent || val == 0ULL) return;
        if (m_fence->GetCompletedValue() < val) {
            if (SUCCEEDED(m_fence->SetEventOnCompletion(val, m_fenceEvent))) {
                ::WaitForSingleObject(m_fenceEvent, 2000U);
            }
        }
    }

    void reapDeferredReleases() noexcept {
        if (m_deferredReleases.empty()) return;
        const UINT64 completed = m_fence ? m_fence->GetCompletedValue() : UINT64_MAX;
        std::size_t writeIdx = 0U;
        for (std::size_t i = 0U; i < m_deferredReleases.size(); ++i) {
            if (completed >= m_deferredReleases[i].retireFence) {
                if (m_deferredReleases[i].resource) {
                    m_deferredReleases[i].resource->Release();
                }
            } else {
                m_deferredReleases[writeIdx++] = m_deferredReleases[i];
            }
        }
        m_deferredReleases.resize(writeIdx);
    }

    void deferRelease(ID3D12Resource* res) noexcept {
        if (!res) return;
        if (m_nextFenceVal == 0ULL || !m_fence) {
            res->Release();
            return;
        }
        m_deferredReleases.push_back(DeferredRelease{ res, m_nextFenceVal });
    }

    bool ensureShaderBlobs() noexcept {
        if (m_imguiVsBlob && m_imguiPsBlob) return true;
        if (m_shadersTried) return false;
        m_shadersTried = true;

        pD3DCompile fnCompile = ResolveD3DCompileFn12();
        if (!fnCompile) return false;

        return CompileShader12(fnCompile, kImGuiVsHlsl12, "imgui_vs12.hlsl", "main", "vs_5_0", &m_imguiVsBlob) &&
               CompileShader12(fnCompile, kImGuiPsHlsl12, "imgui_ps12.hlsl", "main", "ps_5_0", &m_imguiPsBlob);
    }

    void releaseBackbufferPso() noexcept {
        WaitForIdle();
        if (m_psoImGui) { m_psoImGui->Release(); m_psoImGui = nullptr; }
        m_psoBackbufferFmt = DXGI_FORMAT_UNKNOWN;
    }

    void releaseAllDeviceObjects() noexcept {
        WaitForIdle();

        for (auto& up : m_pendingUploads) {
            if (up.uploadBuf) up.uploadBuf->Release();
        }
        m_pendingUploads.clear();

        for (auto& d : m_deferredReleases) {
            if (d.resource) d.resource->Release();
        }
        m_deferredReleases.clear();

        for (auto& slot : m_dynTextures) {
            if (slot.tex) { slot.tex->Release(); slot.tex = nullptr; }
            slot.handle = MHW_OVERLAY_INVALID_HANDLE;
            slot.width  = 0U;
            slot.height = 0U;
        }
        ResetAllTextureBackendIds();

        if (m_fontTex) { m_fontTex->Release(); m_fontTex = nullptr; }
        m_fontAtlasGen = 0U;
        if (ImGui::GetCurrentContext()) {
            ImGui::GetIO().Fonts->SetTexID(0);
        }

        for (uint32_t i = 0U; i < kFrameRingCount; ++i) {
            if (m_vb[i])     { m_vb[i]->Release();     m_vb[i]     = nullptr; }
            if (m_ib[i])     { m_ib[i]->Release();     m_ib[i]     = nullptr; }
            if (m_allocs[i]) { m_allocs[i]->Release(); m_allocs[i] = nullptr; }
            m_vbCap[i]     = 0;
            m_ibCap[i]     = 0;
            m_slotFence[i] = 0ULL;
        }

        if (m_cmdList)      { m_cmdList->Release();      m_cmdList      = nullptr; }
        if (m_fence)        { m_fence->Release();        m_fence        = nullptr; }
        if (m_fenceEvent)   { ::CloseHandle(m_fenceEvent); m_fenceEvent = nullptr; }
        m_nextFenceVal = 0ULL;
        m_slotIndex    = 0U;

        if (m_psoImGui)     { m_psoImGui->Release();     m_psoImGui     = nullptr; }
        m_psoBackbufferFmt = DXGI_FORMAT_UNKNOWN;

        if (m_imguiRootSig) { m_imguiRootSig->Release(); m_imguiRootSig = nullptr; }
        if (m_srvHeap)      { m_srvHeap->Release();      m_srvHeap      = nullptr; }
        m_srvDescSize = 0U;
        m_device      = nullptr;
    }

    bool createRootSignature(ID3D12Device* dev) noexcept {
        // ImGui Root Signature:
        //  [0] 16 root constants (b0, VS) -- ProjectionMatrix
        //  [1]  2 root constants (b0, PS) -- HdrCB (gTargetNits, gHdrMode)
        //  [2]  1 SRV table      (t0, PS) -- font or dynamic texture
        //  Static linear clamp sampler (s0, PS)
        if (m_imguiRootSig) return true;

        D3D12_DESCRIPTOR_RANGE srvRange{};
        srvRange.RangeType                         = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
        srvRange.NumDescriptors                    = 1;
        srvRange.BaseShaderRegister                = 0;
        srvRange.RegisterSpace                     = 0;
        srvRange.OffsetInDescriptorsFromTableStart = 0;

        D3D12_ROOT_PARAMETER params[3]{};
        params[0].ParameterType            = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
        params[0].Constants.ShaderRegister = 0;
        params[0].Constants.RegisterSpace  = 0;
        params[0].Constants.Num32BitValues = 16;
        params[0].ShaderVisibility         = D3D12_SHADER_VISIBILITY_VERTEX;

        params[1].ParameterType            = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
        params[1].Constants.ShaderRegister = 0;
        params[1].Constants.RegisterSpace  = 0;
        params[1].Constants.Num32BitValues = 2;
        params[1].ShaderVisibility         = D3D12_SHADER_VISIBILITY_PIXEL;

        params[2].ParameterType                       = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        params[2].DescriptorTable.NumDescriptorRanges = 1;
        params[2].DescriptorTable.pDescriptorRanges   = &srvRange;
        params[2].ShaderVisibility                    = D3D12_SHADER_VISIBILITY_PIXEL;

        D3D12_STATIC_SAMPLER_DESC sampler{};
        sampler.Filter           = D3D12_FILTER_MIN_MAG_MIP_LINEAR;
        sampler.AddressU         = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
        sampler.AddressV         = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
        sampler.AddressW         = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
        sampler.ComparisonFunc   = D3D12_COMPARISON_FUNC_ALWAYS;
        sampler.BorderColor      = D3D12_STATIC_BORDER_COLOR_TRANSPARENT_BLACK;
        sampler.MaxLOD           = D3D12_FLOAT32_MAX;
        sampler.ShaderRegister   = 0;
        sampler.RegisterSpace    = 0;
        sampler.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;

        D3D12_ROOT_SIGNATURE_DESC rsDesc{};
        rsDesc.NumParameters     = 3;
        rsDesc.pParameters       = params;
        rsDesc.NumStaticSamplers = 1;
        rsDesc.pStaticSamplers   = &sampler;
        rsDesc.Flags             = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;

        ID3DBlob* sigBlob = nullptr;
        ID3DBlob* errBlob = nullptr;
        const HRESULT hr = ::D3D12SerializeRootSignature(&rsDesc, D3D_ROOT_SIGNATURE_VERSION_1, &sigBlob, &errBlob);
        if (errBlob) errBlob->Release();
        if (FAILED(hr) || !sigBlob) return false;
        const HRESULT hrCreate = dev->CreateRootSignature(0, sigBlob->GetBufferPointer(), sigBlob->GetBufferSize(),
                                                          IID_PPV_ARGS(&m_imguiRootSig));
        sigBlob->Release();
        return SUCCEEDED(hrCreate) && (m_imguiRootSig != nullptr);
    }

    bool createImGuiPso(ID3D12Device* dev, DXGI_FORMAT rtvFmt, ID3D12PipelineState** outPso) noexcept {
        static const D3D12_INPUT_ELEMENT_DESC kLayout[] = {
            { "POSITION", 0, DXGI_FORMAT_R32G32_FLOAT,   0, static_cast<UINT>(offsetof(ImDrawVert, pos)), D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
            { "TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT,   0, static_cast<UINT>(offsetof(ImDrawVert, uv)),  D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
            { "COLOR",    0, DXGI_FORMAT_R8G8B8A8_UNORM, 0, static_cast<UINT>(offsetof(ImDrawVert, col)), D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
        };

        D3D12_GRAPHICS_PIPELINE_STATE_DESC desc{};
        desc.pRootSignature        = m_imguiRootSig;
        desc.VS                    = { m_imguiVsBlob->GetBufferPointer(), m_imguiVsBlob->GetBufferSize() };
        desc.PS                    = { m_imguiPsBlob->GetBufferPointer(), m_imguiPsBlob->GetBufferSize() };
        desc.InputLayout           = { kLayout, 3U };
        desc.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        desc.SampleMask            = UINT_MAX;
        desc.NumRenderTargets      = 1;
        desc.RTVFormats[0]         = rtvFmt;
        desc.SampleDesc.Count      = 1;

        desc.BlendState.RenderTarget[0].BlendEnable           = TRUE;
        desc.BlendState.RenderTarget[0].SrcBlend              = D3D12_BLEND_SRC_ALPHA;
        desc.BlendState.RenderTarget[0].DestBlend             = D3D12_BLEND_INV_SRC_ALPHA;
        desc.BlendState.RenderTarget[0].BlendOp               = D3D12_BLEND_OP_ADD;
        desc.BlendState.RenderTarget[0].SrcBlendAlpha         = D3D12_BLEND_ONE;
        desc.BlendState.RenderTarget[0].DestBlendAlpha        = D3D12_BLEND_INV_SRC_ALPHA;
        desc.BlendState.RenderTarget[0].BlendOpAlpha          = D3D12_BLEND_OP_ADD;
        desc.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;

        desc.RasterizerState.FillMode        = D3D12_FILL_MODE_SOLID;
        desc.RasterizerState.CullMode        = D3D12_CULL_MODE_NONE;
        desc.RasterizerState.DepthClipEnable = TRUE;

        desc.DepthStencilState.DepthEnable   = FALSE;
        desc.DepthStencilState.StencilEnable = FALSE;

        return SUCCEEDED(dev->CreateGraphicsPipelineState(&desc, IID_PPV_ARGS(outPso))) && (*outPso != nullptr);
    }

    bool ensureCoreDeviceResources(ID3D12Device* dev) noexcept {
        if (m_device != dev) {
            releaseAllDeviceObjects();
            m_device = dev;
        }
        if (m_srvHeap && m_imguiRootSig && m_cmdList && m_fence && m_fenceEvent) {
            return true;
        }
        if (!ensureShaderBlobs()) return false;
        if (!createRootSignature(dev)) return false;

        if (!m_srvHeap) {
            D3D12_DESCRIPTOR_HEAP_DESC hd{};
            hd.Type           = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
            hd.NumDescriptors = kSrvHeapCapacity;
            hd.Flags          = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
            if (FAILED(dev->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&m_srvHeap))) || !m_srvHeap) {
                return false;
            }
            m_srvDescSize = dev->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
        }

        for (uint32_t i = 0U; i < kFrameRingCount; ++i) {
            if (!m_allocs[i]) {
                if (FAILED(dev->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&m_allocs[i]))) ||
                    !m_allocs[i]) {
                    return false;
                }
            }
        }

        if (!m_cmdList) {
            if (FAILED(dev->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, m_allocs[0], nullptr,
                                              IID_PPV_ARGS(&m_cmdList))) || !m_cmdList) {
                return false;
            }
            m_cmdList->Close();
        }

        if (!m_fence) {
            if (FAILED(dev->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&m_fence))) || !m_fence) {
                return false;
            }
        }

        if (!m_fenceEvent) {
            m_fenceEvent = ::CreateEventW(nullptr, FALSE, FALSE, nullptr);
            if (!m_fenceEvent) return false;
        }

        if (ImGui::GetCurrentContext()) {
            ImGuiIO& io = ImGui::GetIO();
            io.BackendRendererName = "mhw_overlay_dx12";
            io.BackendFlags |= ImGuiBackendFlags_RendererHasVtxOffset;
        }
        return true;
    }

    bool ensureBackbufferPso(ID3D12Device* dev, DXGI_FORMAT rtvFmt) noexcept {
        if (m_psoImGui && m_psoBackbufferFmt == rtvFmt) {
            return true;
        }
        releaseBackbufferPso();
        if (!createImGuiPso(dev, rtvFmt, &m_psoImGui)) {
            return false;
        }
        m_psoBackbufferFmt = rtvFmt;
        return true;
    }

    ID3D12Resource* createTexture2DResource(ID3D12Device* dev, uint32_t w, uint32_t h) noexcept {
        const D3D12_HEAP_PROPERTIES hp = MakeHeapProps(D3D12_HEAP_TYPE_DEFAULT);
        D3D12_RESOURCE_DESC td{};
        td.Dimension        = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        td.Width            = w;
        td.Height           = h;
        td.DepthOrArraySize = 1;
        td.MipLevels        = 1;
        td.Format           = DXGI_FORMAT_R8G8B8A8_UNORM;
        td.SampleDesc.Count = 1;
        td.Layout           = D3D12_TEXTURE_LAYOUT_UNKNOWN;
        td.Flags            = D3D12_RESOURCE_FLAG_NONE;

        ID3D12Resource* tex = nullptr;
        if (FAILED(dev->CreateCommittedResource(
                &hp, D3D12_HEAP_FLAG_NONE, &td,
                D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
                IID_PPV_ARGS(&tex)))) {
            return nullptr;
        }
        return tex;
    }

    ID3D12Resource* createUploadStagingBuffer(ID3D12Device* dev,
                                              const uint8_t* rgba,
                                              uint32_t w,
                                              uint32_t h,
                                              uint32_t& outRowPitch) noexcept {
        const uint32_t srcRowBytes = w * 4U;
        outRowPitch = (srcRowBytes + D3D12_TEXTURE_DATA_PITCH_ALIGNMENT - 1U) &
                      ~(D3D12_TEXTURE_DATA_PITCH_ALIGNMENT - 1U);
        const UINT64 totalBytes = static_cast<UINT64>(outRowPitch) * static_cast<UINT64>(h);

        const D3D12_HEAP_PROPERTIES hp = MakeHeapProps(D3D12_HEAP_TYPE_UPLOAD);
        const D3D12_RESOURCE_DESC bd   = MakeBufferDesc(totalBytes);
        ID3D12Resource* uploadBuf = nullptr;
        if (FAILED(dev->CreateCommittedResource(
                &hp, D3D12_HEAP_FLAG_NONE, &bd,
                D3D12_RESOURCE_STATE_GENERIC_READ, nullptr,
                IID_PPV_ARGS(&uploadBuf))) || !uploadBuf) {
            return nullptr;
        }

        void* mapped = nullptr;
        const D3D12_RANGE readRange{ 0, 0 };
        if (FAILED(uploadBuf->Map(0, &readRange, &mapped)) || !mapped) {
            uploadBuf->Release();
            return nullptr;
        }
        auto* dst = static_cast<uint8_t*>(mapped);
        for (uint32_t y = 0U; y < h; ++y) {
            std::memcpy(dst + static_cast<std::size_t>(y) * outRowPitch,
                        rgba + static_cast<std::size_t>(y) * srcRowBytes,
                        srcRowBytes);
        }
        uploadBuf->Unmap(0, nullptr);
        return uploadBuf;
    }

    void writeTextureSrv(ID3D12Device* dev, ID3D12Resource* tex, uint32_t heapIdx) noexcept {
        D3D12_SHADER_RESOURCE_VIEW_DESC sd{};
        sd.Format                  = DXGI_FORMAT_R8G8B8A8_UNORM;
        sd.ViewDimension           = D3D12_SRV_DIMENSION_TEXTURE2D;
        sd.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        sd.Texture2D.MipLevels     = 1;
        dev->CreateShaderResourceView(tex, &sd, srvCpuHandle(heapIdx));
    }

    bool stageFontAtlasUpload(ID3D12Device* dev, const FontAtlasPixels& fontPixels) noexcept {
        const uint32_t w = static_cast<uint32_t>(fontPixels.width);
        const uint32_t h = static_cast<uint32_t>(fontPixels.height);

        ID3D12Resource* newTex = createTexture2DResource(dev, w, h);
        if (!newTex) return false;

        uint32_t rowPitch = 0U;
        ID3D12Resource* uploadBuf = createUploadStagingBuffer(dev, fontPixels.rgba32, w, h, rowPitch);
        if (!uploadBuf) {
            newTex->Release();
            return false;
        }

        // Remove any prior unsubmitted font uploads targeting old m_fontTex
        if (m_fontTex) {
            cancelPendingUploadsFor(m_fontTex);
            deferRelease(m_fontTex);
        }
        m_fontTex      = newTex;
        m_fontAtlasGen = fontPixels.generation;
        writeTextureSrv(dev, m_fontTex, kSrvSlotFont);

        m_pendingUploads.push_back(PendingTexUpload{
            m_fontTex, uploadBuf, w, h, rowPitch, /*alreadyInPsr=*/false
        });

        if (ImGui::GetCurrentContext()) {
            ImGui::GetIO().Fonts->SetTexID(static_cast<ImTextureID>(srvGpuHandle(kSrvSlotFont).ptr));
        }
        return true;
    }

    void cancelPendingUploadsFor(ID3D12Resource* tex) noexcept {
        std::size_t writeIdx = 0U;
        for (std::size_t i = 0U; i < m_pendingUploads.size(); ++i) {
            if (m_pendingUploads[i].dstTex == tex) {
                if (m_pendingUploads[i].uploadBuf) {
                    m_pendingUploads[i].uploadBuf->Release();
                }
            } else {
                m_pendingUploads[writeIdx++] = m_pendingUploads[i];
            }
        }
        m_pendingUploads.resize(writeIdx);
    }

    void stageTextureOp(ID3D12Device* dev, const TextureOp& op) noexcept {
        if (op.slotIndex == 0U || op.slotIndex > kMaxDynamicTextures) {
            return;
        }
        Dx12DynTexSlot& slot = m_dynTextures[op.slotIndex];
        const uint32_t heapIdx = kSrvSlotDynBase + (op.slotIndex - 1U);

        if (op.type == TextureOpType::Destroy) {
            if (slot.handle == op.handle && slot.tex) {
                cancelPendingUploadsFor(slot.tex);
                deferRelease(slot.tex);
                slot.tex    = nullptr;
                slot.handle = MHW_OVERLAY_INVALID_HANDLE;
                slot.width  = 0U;
                slot.height = 0U;
            }
            SetTextureBackendId(op.handle, 0ULL);
            return;
        }

        if (op.width == 0U || op.height == 0U || op.width > kMaxTextureDim || op.height > kMaxTextureDim) {
            SetTextureBackendId(op.handle, 0ULL);
            return;
        }
        const std::size_t expectedBytes = static_cast<std::size_t>(op.width) * static_cast<std::size_t>(op.height) * 4U;
        if (op.rgbaPixels.size() < expectedBytes) {
            SetTextureBackendId(op.handle, 0ULL);
            return;
        }

        uint32_t rowPitch = 0U;
        ID3D12Resource* uploadBuf = createUploadStagingBuffer(dev, op.rgbaPixels.data(), op.width, op.height, rowPitch);
        if (!uploadBuf) {
            SetTextureBackendId(op.handle, 0ULL);
            return;
        }

        // Reuse existing texture if same handle + dimensions (common for 160x90 thumbnails)
        if (slot.tex && slot.handle == op.handle && slot.width == op.width && slot.height == op.height) {
            // Check whether this texture still has an unsubmitted initial upload in COPY_DEST
            bool hasPendingInitial = false;
            for (const auto& up : m_pendingUploads) {
                if (up.dstTex == slot.tex && !up.alreadyInPsr) {
                    hasPendingInitial = true;
                    break;
                }
            }
            cancelPendingUploadsFor(slot.tex);
            m_pendingUploads.push_back(PendingTexUpload{
                slot.tex, uploadBuf, op.width, op.height, rowPitch, !hasPendingInitial
            });
            SetTextureBackendId(op.handle, static_cast<uint64_t>(srvGpuHandle(heapIdx).ptr));
            return;
        }

        ID3D12Resource* newTex = createTexture2DResource(dev, op.width, op.height);
        if (!newTex) {
            uploadBuf->Release();
            SetTextureBackendId(op.handle, 0ULL);
            return;
        }

        if (slot.tex) {
            cancelPendingUploadsFor(slot.tex);
            deferRelease(slot.tex);
        }
        slot.tex    = newTex;
        slot.handle = op.handle;
        slot.width  = op.width;
        slot.height = op.height;
        writeTextureSrv(dev, slot.tex, heapIdx);

        m_pendingUploads.push_back(PendingTexUpload{
            slot.tex, uploadBuf, op.width, op.height, rowPitch, /*alreadyInPsr=*/false
        });
        SetTextureBackendId(op.handle, static_cast<uint64_t>(srvGpuHandle(heapIdx).ptr));
    }

    bool uploadFrameGeometry(ID3D12Device* dev, uint32_t slot, ImDrawData* drawData) noexcept {
        if (!m_vb[slot] || m_vbCap[slot] < drawData->TotalVtxCount) {
            if (m_vb[slot]) { m_vb[slot]->Release(); m_vb[slot] = nullptr; }
            m_vbCap[slot] = drawData->TotalVtxCount + 5000;
            const D3D12_HEAP_PROPERTIES hp = MakeHeapProps(D3D12_HEAP_TYPE_UPLOAD);
            const D3D12_RESOURCE_DESC   bd = MakeBufferDesc(static_cast<UINT64>(m_vbCap[slot]) * sizeof(ImDrawVert));
            if (FAILED(dev->CreateCommittedResource(
                    &hp, D3D12_HEAP_FLAG_NONE, &bd,
                    D3D12_RESOURCE_STATE_GENERIC_READ, nullptr,
                    IID_PPV_ARGS(&m_vb[slot]))) || !m_vb[slot]) {
                m_vbCap[slot] = 0;
                return false;
            }
        }

        if (!m_ib[slot] || m_ibCap[slot] < drawData->TotalIdxCount) {
            if (m_ib[slot]) { m_ib[slot]->Release(); m_ib[slot] = nullptr; }
            m_ibCap[slot] = drawData->TotalIdxCount + 10000;
            const D3D12_HEAP_PROPERTIES hp = MakeHeapProps(D3D12_HEAP_TYPE_UPLOAD);
            const D3D12_RESOURCE_DESC   bd = MakeBufferDesc(static_cast<UINT64>(m_ibCap[slot]) * sizeof(ImDrawIdx));
            if (FAILED(dev->CreateCommittedResource(
                    &hp, D3D12_HEAP_FLAG_NONE, &bd,
                    D3D12_RESOURCE_STATE_GENERIC_READ, nullptr,
                    IID_PPV_ARGS(&m_ib[slot]))) || !m_ib[slot]) {
                m_ibCap[slot] = 0;
                return false;
            }
        }

        void* vtxMapped = nullptr;
        void* idxMapped = nullptr;
        const D3D12_RANGE readRange{ 0, 0 };
        if (FAILED(m_vb[slot]->Map(0, &readRange, &vtxMapped)) || !vtxMapped) return false;
        if (FAILED(m_ib[slot]->Map(0, &readRange, &idxMapped)) || !idxMapped) {
            m_vb[slot]->Unmap(0, nullptr);
            return false;
        }

        auto* vtxDst = static_cast<ImDrawVert*>(vtxMapped);
        auto* idxDst = static_cast<ImDrawIdx*>(idxMapped);
        for (int n = 0; n < drawData->CmdListsCount; ++n) {
            const ImDrawList* cl = drawData->CmdLists[n];
            std::memcpy(vtxDst, cl->VtxBuffer.Data, static_cast<std::size_t>(cl->VtxBuffer.Size) * sizeof(ImDrawVert));
            std::memcpy(idxDst, cl->IdxBuffer.Data, static_cast<std::size_t>(cl->IdxBuffer.Size) * sizeof(ImDrawIdx));
            vtxDst += cl->VtxBuffer.Size;
            idxDst += cl->IdxBuffer.Size;
        }
        m_vb[slot]->Unmap(0, nullptr);
        m_ib[slot]->Unmap(0, nullptr);
        return true;
    }

    void setupImGuiCmdState(uint32_t slot,
                            ImDrawData* drawData,
                            ID3D12PipelineState* pso,
                            const HdrInfo& hdr) noexcept {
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

        const D3D12_VIEWPORT vp{ 0.0f, 0.0f, drawData->DisplaySize.x, drawData->DisplaySize.y, 0.0f, 1.0f };
        m_cmdList->RSSetViewports(1, &vp);

        D3D12_VERTEX_BUFFER_VIEW vbv{};
        vbv.BufferLocation = m_vb[slot]->GetGPUVirtualAddress();
        vbv.SizeInBytes    = static_cast<UINT>(m_vbCap[slot]) * sizeof(ImDrawVert);
        vbv.StrideInBytes  = sizeof(ImDrawVert);
        m_cmdList->IASetVertexBuffers(0, 1, &vbv);

        D3D12_INDEX_BUFFER_VIEW ibv{};
        ibv.BufferLocation = m_ib[slot]->GetGPUVirtualAddress();
        ibv.SizeInBytes    = static_cast<UINT>(m_ibCap[slot]) * sizeof(ImDrawIdx);
        ibv.Format         = (sizeof(ImDrawIdx) == 2) ? DXGI_FORMAT_R16_UINT : DXGI_FORMAT_R32_UINT;
        m_cmdList->IASetIndexBuffer(&ibv);

        m_cmdList->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        m_cmdList->SetPipelineState(pso);
        m_cmdList->SetGraphicsRootSignature(m_imguiRootSig);
        m_cmdList->SetGraphicsRoot32BitConstants(0, 16U, mvp, 0U);
        HdrRootConstants hdrConsts{};
        hdrConsts.targetNits = hdr.effectiveWhiteNits;
        hdrConsts.hdrMode    = static_cast<uint32_t>(hdr.mode);
        m_cmdList->SetGraphicsRoot32BitConstants(1, 2U, &hdrConsts, 0U);
        const float bf[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
        m_cmdList->OMSetBlendFactor(bf);
    }

    void recordImGuiDrawCommands(uint32_t slot,
                                 ImDrawData* drawData,
                                 ID3D12PipelineState* pso,
                                 const HdrInfo& hdr) noexcept {
        setupImGuiCmdState(slot, drawData, pso, hdr);

        const ImVec2 clipOff = drawData->DisplayPos;
        int globalIdxOff = 0;
        int globalVtxOff = 0;

        for (int n = 0; n < drawData->CmdListsCount; ++n) {
            const ImDrawList* cl = drawData->CmdLists[n];
            for (int cmdIdx = 0; cmdIdx < cl->CmdBuffer.Size; ++cmdIdx) {
                const ImDrawCmd* pcmd = &cl->CmdBuffer[cmdIdx];
                if (pcmd->UserCallback != nullptr) {
                    if (pcmd->UserCallback == ImDrawCallback_ResetRenderState) {
                        setupImGuiCmdState(slot, drawData, pso, hdr);
                    } else {
                        pcmd->UserCallback(cl, pcmd);
                    }
                } else {
                    const ImVec2 clipMin(pcmd->ClipRect.x - clipOff.x, pcmd->ClipRect.y - clipOff.y);
                    const ImVec2 clipMax(pcmd->ClipRect.z - clipOff.x, pcmd->ClipRect.w - clipOff.y);
                    if (clipMax.x <= clipMin.x || clipMax.y <= clipMin.y) continue;

                    const D3D12_RECT r = {
                        static_cast<LONG>(clipMin.x),
                        static_cast<LONG>(clipMin.y),
                        static_cast<LONG>(clipMax.x),
                        static_cast<LONG>(clipMax.y)
                    };
                    m_cmdList->RSSetScissorRects(1, &r);

                    D3D12_GPU_DESCRIPTOR_HANDLE texHandle{};
                    texHandle.ptr = static_cast<UINT64>(pcmd->GetTexID());
                    if (texHandle.ptr == 0ULL) {
                        texHandle = srvGpuHandle(kSrvSlotFont);
                    }
                    m_cmdList->SetGraphicsRootDescriptorTable(2, texHandle);
                    m_cmdList->DrawIndexedInstanced(
                        pcmd->ElemCount, 1U,
                        pcmd->IdxOffset + static_cast<UINT>(globalIdxOff),
                        static_cast<INT>(pcmd->VtxOffset) + globalVtxOff,
                        0U);
                }
            }
            globalIdxOff += cl->IdxBuffer.Size;
            globalVtxOff += cl->VtxBuffer.Size;
        }
    }

    ID3DBlob*                  m_imguiVsBlob       = nullptr;
    ID3DBlob*                  m_imguiPsBlob       = nullptr;
    bool                       m_shadersTried      = false;

    ID3D12Device*              m_device            = nullptr;
    ID3D12RootSignature*       m_imguiRootSig      = nullptr;
    ID3D12PipelineState*       m_psoImGui          = nullptr;
    DXGI_FORMAT                m_psoBackbufferFmt  = DXGI_FORMAT_UNKNOWN;

    ID3D12DescriptorHeap*      m_srvHeap           = nullptr;
    uint32_t                   m_srvDescSize       = 0U;

    ID3D12CommandAllocator*    m_allocs[kFrameRingCount]{};
    ID3D12Resource*            m_vb[kFrameRingCount]{};
    ID3D12Resource*            m_ib[kFrameRingCount]{};
    int                        m_vbCap[kFrameRingCount]{};
    int                        m_ibCap[kFrameRingCount]{};
    UINT64                     m_slotFence[kFrameRingCount]{};
    ID3D12GraphicsCommandList* m_cmdList           = nullptr;
    ID3D12Fence*               m_fence             = nullptr;
    HANDLE                     m_fenceEvent        = nullptr;
    UINT64                     m_nextFenceVal      = 0ULL;
    uint32_t                   m_slotIndex         = 0U;

    ID3D12Resource*            m_fontTex           = nullptr;
    uint32_t                   m_fontAtlasGen      = 0U;

    std::array<Dx12DynTexSlot, kMaxDynamicTextures + 1U> m_dynTextures{};
    std::vector<PendingTexUpload> m_pendingUploads;
    std::vector<DeferredRelease>  m_deferredReleases;
};

Dx12OverlayBackend g_dx12Backend;

} // namespace

IOverlayBackend* GetDx12Backend() {
    return &g_dx12Backend;
}

} // namespace mhw_overlay
