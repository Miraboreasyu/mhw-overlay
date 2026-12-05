#include "overlay_backend.h"

#include <atomic>
#include <cstring>
#include <mutex>
#include <vector>

namespace mhw_overlay {

namespace {

struct TextureSlot {
    bool     alive      = false;
    uint32_t generation = 1;
    uint32_t width      = 0;
    uint32_t height     = 0;
    uint64_t imTexId    = 0;
};

class TextureStagingStore {
public:
    TextureStagingStore() {
        InitSlotsLocked();
    }

    MhwOverlayTexHandle CreateRGBA(uint32_t width, uint32_t height,
                                   const void* rgbaBytes, uint32_t rowPitchBytes) {
        std::vector<uint8_t> packed;
        if (!UnpackRGBA(width, height, rgbaBytes, rowPitchBytes, packed)) {
            return MHW_OVERLAY_INVALID_HANDLE;
        }

        std::lock_guard<std::mutex> lock(mutex_);
        if (freeSlots_.empty()) {
            return MHW_OVERLAY_INVALID_HANDLE;
        }

        const uint32_t slotIdx = freeSlots_.back();
        freeSlots_.pop_back();

        TextureSlot& s = slots_[slotIdx];
        if (s.generation == 0) s.generation = 1;
        s.alive   = true;
        s.width   = width;
        s.height  = height;
        s.imTexId = 0;

        const MhwOverlayTexHandle handle = MakeHandle(slotIdx, s.generation);

        TextureOp op;
        op.type       = TextureOpType::CreateOrUpdate;
        op.handle     = handle;
        op.slotIndex  = slotIdx;
        op.generation = s.generation;
        op.width      = width;
        op.height     = height;
        op.rgbaPixels = std::move(packed);
        pendingOps_.push_back(std::move(op));
        hasPending_.store(true, std::memory_order_release);

        return handle;
    }

    bool UpdateRGBA(MhwOverlayTexHandle handle, uint32_t width, uint32_t height,
                    const void* rgbaBytes, uint32_t rowPitchBytes) {
        if (handle == MHW_OVERLAY_INVALID_HANDLE) return false;

        std::vector<uint8_t> packed;
        if (!UnpackRGBA(width, height, rgbaBytes, rowPitchBytes, packed)) {
            return false;
        }

        std::lock_guard<std::mutex> lock(mutex_);
        const uint32_t slotIdx = HandleSlot(handle);
        const uint32_t gen     = HandleGen(handle);
        if (slotIdx == 0 || slotIdx > kMaxDynamicTextures) return false;

        TextureSlot& s = slots_[slotIdx];
        if (!s.alive || s.generation != gen) return false;

        s.width  = width;
        s.height = height;

        // Coalesce with any existing un-drained CreateOrUpdate for this exact handle.
        for (auto it = pendingOps_.rbegin(); it != pendingOps_.rend(); ++it) {
            if (it->handle == handle && it->type == TextureOpType::CreateOrUpdate) {
                it->width      = width;
                it->height     = height;
                it->rgbaPixels = std::move(packed);
                hasPending_.store(true, std::memory_order_release);
                return true;
            }
        }

        TextureOp op;
        op.type       = TextureOpType::CreateOrUpdate;
        op.handle     = handle;
        op.slotIndex  = slotIdx;
        op.generation = gen;
        op.width      = width;
        op.height     = height;
        op.rgbaPixels = std::move(packed);
        pendingOps_.push_back(std::move(op));
        hasPending_.store(true, std::memory_order_release);
        return true;
    }

    void Destroy(MhwOverlayTexHandle handle) {
        if (handle == MHW_OVERLAY_INVALID_HANDLE) return;

        std::lock_guard<std::mutex> lock(mutex_);
        const uint32_t slotIdx = HandleSlot(handle);
        const uint32_t gen     = HandleGen(handle);
        if (slotIdx == 0 || slotIdx > kMaxDynamicTextures) return;

        TextureSlot& s = slots_[slotIdx];
        if (!s.alive || s.generation != gen) return;

        s.alive   = false;
        s.width   = 0;
        s.height  = 0;
        s.imTexId = 0;
        s.generation++;
        if (s.generation == 0) s.generation = 1;
        freeSlots_.push_back(slotIdx);

        // Drop any queued CreateOrUpdate for this exact now-dead handle.
        for (size_t i = 0; i < pendingOps_.size(); ) {
            if (pendingOps_[i].handle == handle &&
                pendingOps_[i].type == TextureOpType::CreateOrUpdate) {
                pendingOps_.erase(pendingOps_.begin() + static_cast<ptrdiff_t>(i));
            } else {
                ++i;
            }
        }

        TextureOp op;
        op.type       = TextureOpType::Destroy;
        op.handle     = handle;
        op.slotIndex  = slotIdx;
        op.generation = gen;
        pendingOps_.push_back(std::move(op));
        hasPending_.store(true, std::memory_order_release);
    }

    bool GetSize(MhwOverlayTexHandle handle, uint32_t* outWidth, uint32_t* outHeight) const {
        if (handle == MHW_OVERLAY_INVALID_HANDLE) return false;
        std::lock_guard<std::mutex> lock(mutex_);

        const uint32_t slotIdx = HandleSlot(handle);
        const uint32_t gen     = HandleGen(handle);
        if (slotIdx == 0 || slotIdx > kMaxDynamicTextures) return false;

        const TextureSlot& s = slots_[slotIdx];
        if (!s.alive || s.generation != gen) return false;

        if (outWidth)  *outWidth  = s.width;
        if (outHeight) *outHeight = s.height;
        return true;
    }

    void Drain(std::vector<TextureOp>& outOps) {
        outOps.clear();
        if (!hasPending_.load(std::memory_order_acquire)) {
            return;
        }
        std::lock_guard<std::mutex> lock(mutex_);
        outOps.swap(pendingOps_);
        hasPending_.store(false, std::memory_order_release);
    }

    bool HasPending() const {
        return hasPending_.load(std::memory_order_relaxed);
    }

    void SetBackendId(MhwOverlayTexHandle handle, uint64_t imTexId) {
        if (handle == MHW_OVERLAY_INVALID_HANDLE) return;
        std::lock_guard<std::mutex> lock(mutex_);

        const uint32_t slotIdx = HandleSlot(handle);
        const uint32_t gen     = HandleGen(handle);
        if (slotIdx == 0 || slotIdx > kMaxDynamicTextures) return;

        TextureSlot& s = slots_[slotIdx];
        if (!s.alive || s.generation != gen) return;
        s.imTexId = imTexId;
    }

    uint64_t ResolveId(MhwOverlayTexHandle handle) const {
        if (handle == MHW_OVERLAY_INVALID_HANDLE) return 0;
        std::lock_guard<std::mutex> lock(mutex_);

        const uint32_t slotIdx = HandleSlot(handle);
        const uint32_t gen     = HandleGen(handle);
        if (slotIdx == 0 || slotIdx > kMaxDynamicTextures) return 0;

        const TextureSlot& s = slots_[slotIdx];
        if (!s.alive || s.generation != gen) return 0;
        return s.imTexId;
    }

    void ResetAllBackendIds() {
        std::lock_guard<std::mutex> lock(mutex_);
        for (uint32_t i = 1; i <= kMaxDynamicTextures; ++i) {
            slots_[i].imTexId = 0;
        }
    }

    void ResetForTests() {
        std::lock_guard<std::mutex> lock(mutex_);
        pendingOps_.clear();
        hasPending_.store(false, std::memory_order_release);
        InitSlotsLocked();
    }

private:
    static MhwOverlayTexHandle MakeHandle(uint32_t slotIndex, uint32_t generation) {
        return (static_cast<uint64_t>(generation) << 32) | static_cast<uint64_t>(slotIndex);
    }

    static uint32_t HandleSlot(MhwOverlayTexHandle handle) {
        return static_cast<uint32_t>(handle & 0xFFFFFFFFULL);
    }

    static uint32_t HandleGen(MhwOverlayTexHandle handle) {
        return static_cast<uint32_t>(handle >> 32);
    }

    static bool UnpackRGBA(uint32_t width, uint32_t height,
                           const void* rgbaBytes, uint32_t rowPitchBytes,
                           std::vector<uint8_t>& outPacked) {
        if (width == 0 || height == 0 || width > kMaxTextureDim || height > kMaxTextureDim) {
            return false;
        }
        if (!rgbaBytes) {
            return false;
        }

        const size_t tightRowBytes = static_cast<size_t>(width) * 4U;
        const size_t srcStride     = (rowPitchBytes == 0) ? tightRowBytes : static_cast<size_t>(rowPitchBytes);
        if (srcStride < tightRowBytes) {
            return false;
        }

        const size_t totalBytes = tightRowBytes * static_cast<size_t>(height);
        outPacked.resize(totalBytes);

        const auto* src = static_cast<const uint8_t*>(rgbaBytes);
        if (srcStride == tightRowBytes) {
            std::memcpy(outPacked.data(), src, totalBytes);
        } else {
            uint8_t* dst = outPacked.data();
            for (uint32_t y = 0; y < height; ++y) {
                std::memcpy(dst + static_cast<size_t>(y) * tightRowBytes,
                            src + static_cast<size_t>(y) * srcStride,
                            tightRowBytes);
            }
        }
        return true;
    }

    void InitSlotsLocked() {
        slots_.assign(kMaxDynamicTextures + 1U, TextureSlot{});
        freeSlots_.clear();
        freeSlots_.reserve(kMaxDynamicTextures);
        for (uint32_t i = kMaxDynamicTextures; i >= 1; --i) {
            freeSlots_.push_back(i);
        }
    }

    mutable std::mutex       mutex_;
    std::vector<TextureSlot> slots_;
    std::vector<uint32_t>    freeSlots_;
    std::vector<TextureOp>   pendingOps_;
    std::atomic<bool>        hasPending_{false};
};

TextureStagingStore& GetTexStore() {
    static TextureStagingStore s_store;
    return s_store;
}

MhwOverlayTexHandle MHW_OVERLAY_CALL Api_CreateTextureRGBA(
    uint32_t width, uint32_t height, const void* rgbaBytes, uint32_t rowPitchBytes) {
    return GetTexStore().CreateRGBA(width, height, rgbaBytes, rowPitchBytes);
}

bool MHW_OVERLAY_CALL Api_UpdateTextureRGBA(
    MhwOverlayTexHandle tex, uint32_t width, uint32_t height,
    const void* rgbaBytes, uint32_t rowPitchBytes) {
    return GetTexStore().UpdateRGBA(tex, width, height, rgbaBytes, rowPitchBytes);
}

void MHW_OVERLAY_CALL Api_DestroyTexture(MhwOverlayTexHandle tex) {
    GetTexStore().Destroy(tex);
}

bool MHW_OVERLAY_CALL Api_GetTextureSize(
    MhwOverlayTexHandle tex, uint32_t* outWidth, uint32_t* outHeight) {
    return GetTexStore().GetSize(tex, outWidth, outHeight);
}

const MhwOverlayTexApi g_texApi = {
    static_cast<uint32_t>(sizeof(MhwOverlayTexApi)),
    0U,
    &Api_CreateTextureRGBA,
    &Api_UpdateTextureRGBA,
    &Api_DestroyTexture,
    &Api_GetTextureSize,
};

} // namespace

void DrainTextureOps(std::vector<TextureOp>& outOps) {
    GetTexStore().Drain(outOps);
}

bool HasPendingTextureOps() {
    return GetTexStore().HasPending();
}

void SetTextureBackendId(MhwOverlayTexHandle handle, uint64_t imTexId) {
    GetTexStore().SetBackendId(handle, imTexId);
}

uint64_t ResolveImTextureId(MhwOverlayTexHandle handle) {
    return GetTexStore().ResolveId(handle);
}

void ResetAllTextureBackendIds() {
    GetTexStore().ResetAllBackendIds();
}

void ResetTextureStoreForTests() {
    GetTexStore().ResetForTests();
}

const MhwOverlayTexApi* GetTexApiTable() {
    return &g_texApi;
}

} // namespace mhw_overlay
