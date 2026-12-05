#include "overlay_state.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>
#include <tuple>

namespace mhw_overlay {

namespace {

constexpr uint32_t kAllModsMask = kMhwOverlayModCtrl | kMhwOverlayModShift | kMhwOverlayModAlt;

float ClampFloat(float v, float lo, float hi) {
    if (std::isnan(v)) return lo;
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

std::string TrimWhitespace(const std::string& s) {
    size_t start = 0;
    while (start < s.size() && std::isspace(static_cast<unsigned char>(s[start]))) {
        ++start;
    }
    size_t end = s.size();
    while (end > start && std::isspace(static_cast<unsigned char>(s[end - 1]))) {
        --end;
    }
    return s.substr(start, end - start);
}

std::string ToLowerAscii(const std::string& s) {
    std::string out = s;
    for (char& ch : out) {
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    }
    return out;
}

std::string FormatVkName(uint32_t vk) {
    if (vk == 0) return "None";
    if (vk >= '0' && vk <= '9') return std::string(1, static_cast<char>(vk));
    if (vk >= 'A' && vk <= 'Z') return std::string(1, static_cast<char>(vk));
    if (vk >= 0x70 && vk <= 0x87) {
        return "F" + std::to_string(vk - 0x70 + 1);
    }
    if (vk >= 0x60 && vk <= 0x69) {
        return "Num" + std::to_string(vk - 0x60);
    }
    switch (vk) {
        case 0x08: return "Backspace";
        case 0x09: return "Tab";
        case 0x0D: return "Enter";
        case 0x13: return "Pause";
        case 0x1B: return "Escape";
        case 0x20: return "Space";
        case 0x21: return "PageUp";
        case 0x22: return "PageDown";
        case 0x23: return "End";
        case 0x24: return "Home";
        case 0x25: return "Left";
        case 0x26: return "Up";
        case 0x27: return "Right";
        case 0x28: return "Down";
        case 0x2C: return "PrintScreen";
        case 0x2D: return "Insert";
        case 0x2E: return "Delete";
        case 0x91: return "ScrollLock";
        case 0xBA: return ";";
        case 0xBB: return "=";
        case 0xBC: return ",";
        case 0xBD: return "-";
        case 0xBE: return ".";
        case 0xBF: return "/";
        case 0xC0: return "`";
        case 0xDB: return "[";
        case 0xDC: return "\\";
        case 0xDD: return "]";
        case 0xDE: return "'";
        default: {
            char buf[16];
            std::snprintf(buf, sizeof(buf), "0x%02X", vk);
            return std::string(buf);
        }
    }
}

bool ParseBoolToken(const std::string& val, bool defaultVal) {
    std::string lo = ToLowerAscii(TrimWhitespace(val));
    if (lo == "1" || lo == "true" || lo == "yes" || lo == "on") return true;
    if (lo == "0" || lo == "false" || lo == "no" || lo == "off") return false;
    return defaultVal;
}

bool ParseFloatToken(const std::string& val, float& outVal) {
    std::string t = TrimWhitespace(val);
    if (t.empty()) return false;
    char* endPtr = nullptr;
    float parsed = std::strtof(t.c_str(), &endPtr);
    if (endPtr == t.c_str() || !std::isfinite(parsed)) return false;
    outVal = parsed;
    return true;
}

int ClampDockSide(int side) {
    if (side < kPanelDockLeft) return kPanelDockLeft;
    if (side > kPanelDockBottom) return kPanelDockBottom;
    return side;
}

bool ParseDockSideToken(const std::string& val, int& outSide) {
    std::string lo = ToLowerAscii(TrimWhitespace(val));
    if (lo.empty()) return false;
    if (lo == "left" || lo == "l") { outSide = kPanelDockLeft; return true; }
    if (lo == "right" || lo == "r") { outSide = kPanelDockRight; return true; }
    if (lo == "bottom" || lo == "b") { outSide = kPanelDockBottom; return true; }
    char* endPtr = nullptr;
    long parsed = std::strtol(lo.c_str(), &endPtr, 0);
    if (endPtr == lo.c_str()) return false;
    outSide = ClampDockSide(static_cast<int>(parsed));
    return true;
}

bool ParseUint32Token(const std::string& val, uint32_t& outVal) {
    std::string t = TrimWhitespace(val);
    if (t.empty()) return false;
    char* endPtr = nullptr;
    unsigned long parsed = std::strtoul(t.c_str(), &endPtr, 0);
    if (endPtr == t.c_str()) return false;
    outVal = static_cast<uint32_t>(parsed);
    return true;
}

// ---- C ABI Trampolines (LayerApi & InputApi) ----

MhwOverlayTabHandle MHW_OVERLAY_CALL Api_RegisterTab(const MhwOverlayTabDesc* desc) {
    return GetOverlayState().RegisterTab(desc);
}
void MHW_OVERLAY_CALL Api_UnregisterTab(MhwOverlayTabHandle tab) {
    GetOverlayState().UnregisterTab(tab);
}
void MHW_OVERLAY_CALL Api_SetActiveTab(MhwOverlayTabHandle tab) {
    GetOverlayState().SetActiveTab(tab);
}
MhwOverlayTabHandle MHW_OVERLAY_CALL Api_GetActiveTab(void) {
    return GetOverlayState().GetActiveTab();
}
MhwOverlayLayerHandle MHW_OVERLAY_CALL Api_RegisterLayer(const MhwOverlayLayerDesc* desc) {
    return GetOverlayState().RegisterLayer(desc);
}
void MHW_OVERLAY_CALL Api_UnregisterLayer(MhwOverlayLayerHandle layer) {
    GetOverlayState().UnregisterLayer(layer);
}
void MHW_OVERLAY_CALL Api_SetLayerVisible(MhwOverlayLayerHandle layer, bool visible) {
    GetOverlayState().SetLayerVisible(layer, visible);
}
bool MHW_OVERLAY_CALL Api_IsLayerVisible(MhwOverlayLayerHandle layer) {
    return GetOverlayState().IsLayerVisible(layer);
}
void MHW_OVERLAY_CALL Api_SetLayerOpacity(MhwOverlayLayerHandle layer, float opacity) {
    GetOverlayState().SetLayerOpacity(layer, opacity);
}
float MHW_OVERLAY_CALL Api_GetLayerOpacity(MhwOverlayLayerHandle layer) {
    return GetOverlayState().GetLayerOpacity(layer);
}
void MHW_OVERLAY_CALL Api_SetPanelOpen(bool open) {
    GetOverlayState().SetPanelOpen(open);
}
bool MHW_OVERLAY_CALL Api_IsPanelOpen(void) {
    return GetOverlayState().IsPanelOpen();
}
void MHW_OVERLAY_CALL Api_SetCleanScreenshotMode(bool enabled) {
    GetOverlayState().SetCleanScreenshotMode(enabled);
}
bool MHW_OVERLAY_CALL Api_IsCleanScreenshotMode(void) {
    return GetOverlayState().IsCleanScreenshotMode();
}
bool MHW_OVERLAY_CALL Api_SaveConfigNow(void) {
    return GetOverlayState().SaveConfigNow();
}
void MHW_OVERLAY_CALL Api_FocusTabContent(void) {
    GetOverlayState().EnterContentPane();
}

bool MHW_OVERLAY_CALL Api_IsCapturingKeyboard(void) {
    return GetOverlayState().IsCapturingKeyboard();
}
bool MHW_OVERLAY_CALL Api_IsCapturingGamepad(void) {
    return GetOverlayState().IsCapturingGamepad();
}
void MHW_OVERLAY_CALL Api_NotifyExternalCapture(const char* sourceTag, bool captureKeyboard, bool captureGamepad) {
    GetOverlayState().NotifyExternalCapture(sourceTag, captureKeyboard, captureGamepad);
}
uint32_t MHW_OVERLAY_CALL Api_GetKeyMods(void) {
    return GetOverlayState().GetFrameInput().keyMods;
}
bool MHW_OVERLAY_CALL Api_IsKeyDown(uint32_t vkCode) {
    if (vkCode >= 256) return false;
    return GetOverlayState().GetFrameInput().keyDown[vkCode] != 0;
}
bool MHW_OVERLAY_CALL Api_IsKeyPressed(uint32_t vkCode, bool repeat) {
    if (vkCode >= 256) return false;
    FrameInputSnapshot snap = GetOverlayState().GetFrameInput();
    return repeat ? (snap.keyPressedRepeat[vkCode] != 0) : (snap.keyPressed[vkCode] != 0);
}
bool MHW_OVERLAY_CALL Api_IsGamepadConnected(void) {
    return GetOverlayState().GetFrameInput().gamepad.connected;
}
bool MHW_OVERLAY_CALL Api_IsGamepadButtonDown(uint32_t padBtnBit) {
    if (padBtnBit == 0) return false;
    return (GetOverlayState().GetFrameInput().gamepad.buttons & padBtnBit) != 0;
}
bool MHW_OVERLAY_CALL Api_IsGamepadButtonPressed(uint32_t padBtnBit) {
    if (padBtnBit == 0) return false;
    return (GetOverlayState().GetFrameInput().gamepad.buttonsPressed & padBtnBit) != 0;
}
void MHW_OVERLAY_CALL Api_GetMouseState(MhwOvlVec2* outClientPos, uint32_t* outButtonsMask) {
    FrameInputSnapshot snap = GetOverlayState().GetFrameInput();
    if (outClientPos) {
        outClientPos->x = snap.mouseClientX;
        outClientPos->y = snap.mouseClientY;
    }
    if (outButtonsMask) {
        *outButtonsMask = snap.mouseButtonsMask;
    }
}
MhwOverlayHotkeyHandle MHW_OVERLAY_CALL Api_RegisterHotkey(const MhwOverlayHotkeyDesc* desc) {
    return GetOverlayState().RegisterHotkey(desc);
}
void MHW_OVERLAY_CALL Api_UnregisterHotkey(MhwOverlayHotkeyHandle handle) {
    GetOverlayState().UnregisterHotkey(handle);
}
bool MHW_OVERLAY_CALL Api_UpdateHotkeyBinding(MhwOverlayHotkeyHandle handle, uint32_t vkCode, uint32_t modifiers) {
    return GetOverlayState().UpdateHotkeyBinding(handle, vkCode, modifiers);
}
uint32_t MHW_OVERLAY_CALL Api_ConsumeHotkeyTriggers(MhwOverlayHotkeyHandle handle) {
    return GetOverlayState().ConsumeHotkeyTriggers(handle);
}
bool MHW_OVERLAY_CALL Api_HasHotkeyConflict(MhwOverlayHotkeyHandle handle) {
    return GetOverlayState().HasHotkeyConflict(handle);
}
void MHW_OVERLAY_CALL Api_SetImeCaretPos(float clientX, float clientY, float lineHeightPx) {
    GetOverlayState().SetImeCaretPos(clientX, clientY, lineHeightPx);
}

const MhwOverlayLayerApi g_layerApi = {
    static_cast<uint32_t>(sizeof(MhwOverlayLayerApi)),
    0U,
    &Api_RegisterTab,
    &Api_UnregisterTab,
    &Api_SetActiveTab,
    &Api_GetActiveTab,
    &Api_RegisterLayer,
    &Api_UnregisterLayer,
    &Api_SetLayerVisible,
    &Api_IsLayerVisible,
    &Api_SetLayerOpacity,
    &Api_GetLayerOpacity,
    &Api_SetPanelOpen,
    &Api_IsPanelOpen,
    &Api_SetCleanScreenshotMode,
    &Api_IsCleanScreenshotMode,
    &Api_SaveConfigNow,
    &Api_FocusTabContent,
};

const MhwOverlayInputApi g_inputApi = {
    static_cast<uint32_t>(sizeof(MhwOverlayInputApi)),
    0U,
    &Api_IsCapturingKeyboard,
    &Api_IsCapturingGamepad,
    &Api_NotifyExternalCapture,
    &Api_GetKeyMods,
    &Api_IsKeyDown,
    &Api_IsKeyPressed,
    &Api_IsGamepadConnected,
    &Api_IsGamepadButtonDown,
    &Api_IsGamepadButtonPressed,
    &Api_GetMouseState,
    &Api_RegisterHotkey,
    &Api_UnregisterHotkey,
    &Api_UpdateHotkeyBinding,
    &Api_ConsumeHotkeyTriggers,
    &Api_HasHotkeyConflict,
    &Api_SetImeCaretPos,
};

} // namespace

// ---- Formatting / Parsing Helpers ----

std::string FormatHotkeyText(uint32_t vkCode, uint32_t modifiers) {
    if (vkCode == 0) {
        return "Unbound";
    }
    std::string out;
    if (modifiers & kMhwOverlayModCtrl)  out += "Ctrl+";
    if (modifiers & kMhwOverlayModShift) out += "Shift+";
    if (modifiers & kMhwOverlayModAlt)   out += "Alt+";
    out += FormatVkName(vkCode);
    return out;
}

std::string FormatGamepadMaskText(uint32_t padMask) {
    if (padMask == 0) return "Disabled";
    struct Entry { uint32_t bit; const char* name; };
    static constexpr Entry kNames[] = {
        {kMhwOvlPadLB,        "LB"},
        {kMhwOvlPadRB,        "RB"},
        {kMhwOvlPadBack,      "Back"},
        {kMhwOvlPadStart,     "Start"},
        {kMhwOvlPadL3,        "L3"},
        {kMhwOvlPadR3,        "R3"},
        {kMhwOvlPadA,         "A"},
        {kMhwOvlPadB,         "B"},
        {kMhwOvlPadX,         "X"},
        {kMhwOvlPadY,         "Y"},
        {kMhwOvlPadDpadUp,    "DUp"},
        {kMhwOvlPadDpadDown,  "DDown"},
        {kMhwOvlPadDpadLeft,  "DLeft"},
        {kMhwOvlPadDpadRight, "DRight"},
    };
    std::string out;
    for (const auto& e : kNames) {
        if (padMask & e.bit) {
            if (!out.empty()) out += "+";
            out += e.name;
        }
    }
    return out.empty() ? "Custom" : out;
}

bool ParseVkCodeToken(const std::string& token, uint32_t& outVk) {
    std::string t = TrimWhitespace(token);
    if (t.empty()) return false;
    std::string lo = ToLowerAscii(t);

    if (lo == "none" || lo == "unbound") { outVk = 0; return true; }
    if (lo == "insert" || lo == "ins") { outVk = 0x2D; return true; }
    if (lo == "scrolllock" || lo == "scroll" || lo == "scrlk") { outVk = 0x91; return true; }
    if (lo == "home") { outVk = 0x24; return true; }
    if (lo == "end") { outVk = 0x23; return true; }
    if (lo == "delete" || lo == "del") { outVk = 0x2E; return true; }
    if (lo == "pageup" || lo == "pgup") { outVk = 0x21; return true; }
    if (lo == "pagedown" || lo == "pgdn") { outVk = 0x22; return true; }
    if (lo == "pause") { outVk = 0x13; return true; }
    if (lo == "escape" || lo == "esc") { outVk = 0x1B; return true; }
    if (lo == "tab") { outVk = 0x09; return true; }
    if (lo == "space") { outVk = 0x20; return true; }
    if (lo == "tilde" || lo == "grave" || lo == "`") { outVk = 0xC0; return true; }

    if (lo.size() >= 2 && lo[0] == 'f' && std::isdigit(static_cast<unsigned char>(lo[1]))) {
        unsigned long fn = std::strtoul(lo.c_str() + 1, nullptr, 10);
        if (fn >= 1 && fn <= 24) {
            outVk = static_cast<uint32_t>(0x70 + (fn - 1));
            return true;
        }
    }
    if (t.size() == 1 && std::isalpha(static_cast<unsigned char>(t[0]))) {
        outVk = static_cast<uint32_t>(std::toupper(static_cast<unsigned char>(t[0])));
        return true;
    }

    uint32_t numeric = 0;
    if (ParseUint32Token(t, numeric) && numeric <= 0xFF) {
        outVk = numeric;
        return true;
    }
    return false;
}

// ---- OverlayState Implementation ----

OverlayState::OverlayState() {
    tabs_.emplace_back();    // Slot 0 sentinel
    layers_.emplace_back();  // Slot 0 sentinel
    hotkeys_.emplace_back(); // Slot 0 sentinel
}

uint64_t OverlayState::MakeHandle(uint32_t slotIndex, uint32_t generation) {
    return (static_cast<uint64_t>(generation) << 32) | static_cast<uint64_t>(slotIndex);
}

uint32_t OverlayState::HandleSlot(uint64_t handle) {
    return static_cast<uint32_t>(handle & 0xFFFFFFFFULL);
}

uint32_t OverlayState::HandleGen(uint64_t handle) {
    return static_cast<uint32_t>(handle >> 32);
}

void OverlayState::SetReady(bool ready) {
    ready_.store(ready, std::memory_order_release);
}

bool OverlayState::IsReady() const {
    return ready_.load(std::memory_order_acquire);
}

bool OverlayState::HasActiveRenderWork() const {
    return hasActiveRenderWork_.load(std::memory_order_relaxed) || HasPendingTextureOps();
}

void OverlayState::RecomputeActiveWorkLocked() {
    if ((panelOpen_ || config_.panelPinned) && !cleanScreenshotMode_) {
        hasActiveRenderWork_.store(true, std::memory_order_relaxed);
        return;
    }
    bool anyVisible = false;
    for (size_t i = 1; i < layers_.size(); ++i) {
        const LayerSlot& s = layers_[i];
        if (!s.alive || !s.visible) continue;
        if (cleanScreenshotMode_ && (s.flags & kMhwOverlayLayerFlagHideInCleanShot)) {
            continue;
        }
        anyVisible = true;
        break;
    }
    hasActiveRenderWork_.store(anyVisible, std::memory_order_relaxed);
}

// ---- Unified Panel Tabs ----

MhwOverlayTabHandle OverlayState::RegisterTab(const MhwOverlayTabDesc* desc) {
    if (!desc) return MHW_OVERLAY_INVALID_HANDLE;
    if (desc->structSize < static_cast<uint32_t>(sizeof(MhwOverlayTabDesc))) {
        return MHW_OVERLAY_INVALID_HANDLE;
    }
    if (!desc->id || desc->id[0] == '\0' || !desc->onDrawTab) {
        return MHW_OVERLAY_INVALID_HANDLE;
    }

    std::lock_guard<std::mutex> lock(mutex_);

    uint32_t slotIdx = 0;
    if (!freeTabSlots_.empty()) {
        slotIdx = freeTabSlots_.back();
        freeTabSlots_.pop_back();
    } else {
        slotIdx = static_cast<uint32_t>(tabs_.size());
        tabs_.emplace_back();
    }

    TabSlot& s = tabs_[slotIdx];
    if (s.generation == 0) s.generation = 1;
    s.alive     = true;
    s.regOrder  = nextTabRegOrder_++;
    s.id        = desc->id;
    s.ownerMod  = (desc->ownerMod && desc->ownerMod[0]) ? desc->ownerMod : "unknown";
    s.label     = (desc->label && desc->label[0]) ? desc->label : desc->id;
    s.sortOrder = desc->sortOrder;
    s.onDrawTab = desc->onDrawTab;
    s.userData  = desc->userData;

    const MhwOverlayTabHandle h = MakeHandle(slotIdx, s.generation);
    if (!userPickedTab_) {
        // Automatically select the registered tab with lowest (sortOrder, regOrder)
        // until the user or a mod explicitly chooses a tab.
        std::vector<MhwOverlayTabHandle> ordered = CollectOrderedTabHandlesLocked();
        if (!ordered.empty()) {
            activeTab_ = ordered.front();
        }
    }
    return h;
}

void OverlayState::UnregisterTab(MhwOverlayTabHandle tab) {
    if (tab == MHW_OVERLAY_INVALID_HANDLE) return;
    std::lock_guard<std::mutex> lock(mutex_);

    const uint32_t slotIdx = HandleSlot(tab);
    const uint32_t gen     = HandleGen(tab);
    if (slotIdx == 0 || slotIdx >= tabs_.size()) return;

    TabSlot& s = tabs_[slotIdx];
    if (!s.alive || s.generation != gen) return;

    s.alive     = false;
    s.onDrawTab = nullptr;
    s.userData  = nullptr;
    s.generation++;
    if (s.generation == 0) s.generation = 1;
    freeTabSlots_.push_back(slotIdx);

    if (activeTab_ == tab) {
        std::vector<MhwOverlayTabHandle> ordered = CollectOrderedTabHandlesLocked();
        // ordered always ends with MHW_OVERLAY_INVALID_HANDLE (built-in Overlay tab)
        activeTab_ = ordered.empty() ? MHW_OVERLAY_INVALID_HANDLE : ordered.front();
    }
}

void OverlayState::SetActiveTab(MhwOverlayTabHandle tab) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (tab == MHW_OVERLAY_INVALID_HANDLE) {
        activeTab_     = MHW_OVERLAY_INVALID_HANDLE;
        userPickedTab_ = true;
        return;
    }
    const uint32_t slotIdx = HandleSlot(tab);
    const uint32_t gen     = HandleGen(tab);
    if (slotIdx == 0 || slotIdx >= tabs_.size()) return;
    const TabSlot& s = tabs_[slotIdx];
    if (!s.alive || s.generation != gen) return;
    activeTab_     = tab;
    userPickedTab_ = true;
}

MhwOverlayTabHandle OverlayState::GetActiveTab() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return activeTab_;
}

std::vector<MhwOverlayTabHandle> OverlayState::CollectOrderedTabHandlesLocked() const {
    struct Entry {
        int32_t             sortOrder;
        uint64_t            regOrder;
        MhwOverlayTabHandle handle;
    };
    std::vector<Entry> tmp;
    tmp.reserve(tabs_.size());
    for (size_t i = 1; i < tabs_.size(); ++i) {
        const TabSlot& s = tabs_[i];
        if (!s.alive) continue;
        tmp.push_back(Entry{s.sortOrder, s.regOrder, MakeHandle(static_cast<uint32_t>(i), s.generation)});
    }
    std::sort(tmp.begin(), tmp.end(), [](const Entry& a, const Entry& b) {
        return std::tie(a.sortOrder, a.regOrder) < std::tie(b.sortOrder, b.regOrder);
    });

    std::vector<MhwOverlayTabHandle> out;
    out.reserve(tmp.size() + 1U);
    for (const auto& e : tmp) {
        out.push_back(e.handle);
    }
    // Built-in Overlay tab is always last in the sidebar.
    out.push_back(MHW_OVERLAY_INVALID_HANDLE);
    return out;
}

void OverlayState::StepActiveTabLocked(int delta) {
    std::vector<MhwOverlayTabHandle> ordered = CollectOrderedTabHandlesLocked();
    if (ordered.empty()) return;

    size_t curIdx = ordered.size() - 1;
    for (size_t i = 0; i < ordered.size(); ++i) {
        if (ordered[i] == activeTab_) {
            curIdx = i;
            break;
        }
    }
    const ptrdiff_t n    = static_cast<ptrdiff_t>(ordered.size());
    ptrdiff_t       next = (static_cast<ptrdiff_t>(curIdx) + delta) % n;
    if (next < 0) next += n;
    activeTab_            = ordered[static_cast<size_t>(next)];
    userPickedTab_        = true;
    focusPane_            = FocusPane::Content;
    pendingFocusTransfer_ = FocusTransfer::ToContent;
}

void OverlayState::SelectNextTab() {
    std::lock_guard<std::mutex> lock(mutex_);
    StepActiveTabLocked(+1);
}

void OverlayState::SelectPrevTab() {
    std::lock_guard<std::mutex> lock(mutex_);
    StepActiveTabLocked(-1);
}

std::vector<PanelTabItem> OverlayState::CollectPanelTabs() const {
    std::vector<PanelTabItem> out;
    std::lock_guard<std::mutex> lock(mutex_);

    out.reserve(tabs_.size());
    for (size_t i = 1; i < tabs_.size(); ++i) {
        const TabSlot& s = tabs_[i];
        if (!s.alive || !s.onDrawTab) continue;
        PanelTabItem item;
        item.handle    = MakeHandle(static_cast<uint32_t>(i), s.generation);
        item.id        = s.id;
        item.ownerMod  = s.ownerMod;
        item.label     = s.label;
        item.sortOrder = s.sortOrder;
        item.regOrder  = s.regOrder;
        item.onDrawTab = s.onDrawTab;
        item.userData  = s.userData;
        out.push_back(std::move(item));
    }

    std::sort(out.begin(), out.end(), [](const PanelTabItem& a, const PanelTabItem& b) {
        return std::tie(a.sortOrder, a.regOrder) < std::tie(b.sortOrder, b.regOrder);
    });
    return out;
}

// ---- Always-On 2D Layer Registry ----

MhwOverlayLayerHandle OverlayState::RegisterLayer(const MhwOverlayLayerDesc* desc) {
    if (!desc) return MHW_OVERLAY_INVALID_HANDLE;
    if (desc->structSize < static_cast<uint32_t>(sizeof(MhwOverlayLayerDesc))) {
        return MHW_OVERLAY_INVALID_HANDLE;
    }
    if (!desc->id || desc->id[0] == '\0' || !desc->onRender) {
        return MHW_OVERLAY_INVALID_HANDLE;
    }

    std::lock_guard<std::mutex> lock(mutex_);

    uint32_t slotIdx = 0;
    if (!freeLayerSlots_.empty()) {
        slotIdx = freeLayerSlots_.back();
        freeLayerSlots_.pop_back();
    } else {
        slotIdx = static_cast<uint32_t>(layers_.size());
        layers_.emplace_back();
    }

    LayerSlot& s = layers_[slotIdx];
    if (s.generation == 0) s.generation = 1;
    s.alive       = true;
    s.regOrder    = nextLayerRegOrder_++;
    s.id          = desc->id;
    s.ownerMod    = (desc->ownerMod && desc->ownerMod[0]) ? desc->ownerMod : "unknown";
    s.displayName = (desc->displayName && desc->displayName[0]) ? desc->displayName : desc->id;
    s.bucket      = (desc->bucket < kMhwOverlayBucketCount) ? desc->bucket : kMhwOverlayBucketHud;
    s.zOrder      = desc->zOrder;
    s.flags       = desc->flags;
    s.visible     = (desc->flags & kMhwOverlayLayerFlagVisibleByDefault) != 0;
    s.opacity     = 1.0f;
    s.onRender    = desc->onRender;
    s.userData    = desc->userData;

    auto it = persistedLayers_.find(s.id);
    if (it != persistedLayers_.end()) {
        if (it->second.hasVisible) {
            s.visible = it->second.visible;
        }
        if (it->second.hasOpacity) {
            s.opacity = ClampFloat(it->second.opacity, 0.10f, 1.00f);
        }
    }

    RecomputeActiveWorkLocked();
    return MakeHandle(slotIdx, s.generation);
}

void OverlayState::UnregisterLayer(MhwOverlayLayerHandle layer) {
    if (layer == MHW_OVERLAY_INVALID_HANDLE) return;
    std::lock_guard<std::mutex> lock(mutex_);

    const uint32_t slotIdx = HandleSlot(layer);
    const uint32_t gen     = HandleGen(layer);
    if (slotIdx == 0 || slotIdx >= layers_.size()) return;

    LayerSlot& s = layers_[slotIdx];
    if (!s.alive || s.generation != gen) return;

    PersistedLayerConfig& p = persistedLayers_[s.id];
    p.hasVisible = true;
    p.visible    = s.visible;
    p.hasOpacity = true;
    p.opacity    = s.opacity;

    s.alive    = false;
    s.onRender = nullptr;
    s.userData = nullptr;
    s.generation++;
    if (s.generation == 0) s.generation = 1;
    freeLayerSlots_.push_back(slotIdx);

    RecomputeActiveWorkLocked();
}

void OverlayState::SetLayerVisible(MhwOverlayLayerHandle layer, bool visible) {
    if (layer == MHW_OVERLAY_INVALID_HANDLE) return;
    std::lock_guard<std::mutex> lock(mutex_);

    const uint32_t slotIdx = HandleSlot(layer);
    const uint32_t gen     = HandleGen(layer);
    if (slotIdx == 0 || slotIdx >= layers_.size()) return;

    LayerSlot& s = layers_[slotIdx];
    if (!s.alive || s.generation != gen) return;

    s.visible = visible;
    LayerOverride& ov = persistedLayers_[s.id];
    ov.hasVisible = true;
    ov.visible    = visible;
    RecomputeActiveWorkLocked();
}

bool OverlayState::IsLayerVisible(MhwOverlayLayerHandle layer) const {
    if (layer == MHW_OVERLAY_INVALID_HANDLE) return false;
    std::lock_guard<std::mutex> lock(mutex_);

    const uint32_t slotIdx = HandleSlot(layer);
    const uint32_t gen     = HandleGen(layer);
    if (slotIdx == 0 || slotIdx >= layers_.size()) return false;

    const LayerSlot& s = layers_[slotIdx];
    return s.alive && s.generation == gen && s.visible;
}

void OverlayState::SetLayerOpacity(MhwOverlayLayerHandle layer, float opacity) {
    if (layer == MHW_OVERLAY_INVALID_HANDLE) return;
    std::lock_guard<std::mutex> lock(mutex_);

    const uint32_t slotIdx = HandleSlot(layer);
    const uint32_t gen     = HandleGen(layer);
    if (slotIdx == 0 || slotIdx >= layers_.size()) return;

    LayerSlot& s = layers_[slotIdx];
    if (!s.alive || s.generation != gen) return;
    s.opacity = ClampFloat(opacity, 0.10f, 1.00f);
    LayerOverride& ov = persistedLayers_[s.id];
    ov.hasOpacity = true;
    ov.opacity    = s.opacity;
}

float OverlayState::GetLayerOpacity(MhwOverlayLayerHandle layer) const {
    if (layer == MHW_OVERLAY_INVALID_HANDLE) return 0.0f;
    std::lock_guard<std::mutex> lock(mutex_);

    const uint32_t slotIdx = HandleSlot(layer);
    const uint32_t gen     = HandleGen(layer);
    if (slotIdx == 0 || slotIdx >= layers_.size()) return 0.0f;

    const LayerSlot& s = layers_[slotIdx];
    if (!s.alive || s.generation != gen) return 0.0f;
    return s.opacity;
}

void OverlayState::HideAllLayers() {
    std::lock_guard<std::mutex> lock(mutex_);
    for (size_t i = 1; i < layers_.size(); ++i) {
        LayerSlot& s = layers_[i];
        if (!s.alive) continue;
        s.visible = false;
        LayerOverride& ov = persistedLayers_[s.id];
        ov.hasVisible = true;
        ov.visible    = false;
    }
    RecomputeActiveWorkLocked();
}

void OverlayState::ResetLayersToDefaults() {
    std::lock_guard<std::mutex> lock(mutex_);
    for (size_t i = 1; i < layers_.size(); ++i) {
        LayerSlot& s = layers_[i];
        if (!s.alive) continue;
        s.visible = (s.flags & kMhwOverlayLayerFlagVisibleByDefault) != 0;
        s.opacity = 1.0f;
        LayerOverride& ov = persistedLayers_[s.id];
        ov.hasVisible = true;
        ov.visible    = s.visible;
        ov.hasOpacity = true;
        ov.opacity    = 1.0f;
    }
    RecomputeActiveWorkLocked();
}

std::vector<RenderLayerItem> OverlayState::CollectRenderLayers() const {
    std::vector<RenderLayerItem> out;
    std::lock_guard<std::mutex> lock(mutex_);

    out.reserve(layers_.size());
    for (size_t i = 1; i < layers_.size(); ++i) {
        const LayerSlot& s = layers_[i];
        if (!s.alive || !s.visible || !s.onRender) continue;
        if (cleanScreenshotMode_ && (s.flags & kMhwOverlayLayerFlagHideInCleanShot)) {
            continue;
        }

        RenderLayerItem item;
        item.handle           = MakeHandle(static_cast<uint32_t>(i), s.generation);
        item.bucket           = s.bucket;
        item.zOrder           = s.zOrder;
        item.regOrder         = s.regOrder;
        item.flags            = s.flags;
        item.effectiveOpacity = (s.flags & kMhwOverlayLayerFlagAllowOpacity)
                                    ? ClampFloat(s.opacity * config_.globalOpacity, 0.0f, 1.0f)
                                    : ClampFloat(s.opacity, 0.0f, 1.0f);
        item.onRender         = s.onRender;
        item.userData         = s.userData;
        out.push_back(item);
    }

    std::sort(out.begin(), out.end(), [](const RenderLayerItem& a, const RenderLayerItem& b) {
        return std::tie(a.bucket, a.zOrder, a.regOrder) < std::tie(b.bucket, b.zOrder, b.regOrder);
    });
    return out;
}

std::vector<HubLayerSnapshot> OverlayState::CollectHubLayers() const {
    std::vector<HubLayerSnapshot> out;
    std::lock_guard<std::mutex> lock(mutex_);

    out.reserve(layers_.size());
    for (size_t i = 1; i < layers_.size(); ++i) {
        const LayerSlot& s = layers_[i];
        if (!s.alive) continue;
        HubLayerSnapshot item;
        item.handle      = MakeHandle(static_cast<uint32_t>(i), s.generation);
        item.id          = s.id;
        item.ownerMod    = s.ownerMod;
        item.displayName = s.displayName;
        item.bucket      = s.bucket;
        item.zOrder      = s.zOrder;
        item.regOrder    = s.regOrder;
        item.flags       = s.flags;
        item.visible     = s.visible;
        item.opacity     = s.opacity;
        out.push_back(std::move(item));
    }

    std::sort(out.begin(), out.end(), [](const HubLayerSnapshot& a, const HubLayerSnapshot& b) {
        return std::tie(a.bucket, a.zOrder, a.regOrder) < std::tie(b.bucket, b.zOrder, b.regOrder);
    });
    return out;
}

// ---- Panel, Two-Pane Focus & Clean Screenshot Modes ----

void OverlayState::SetPanelOpen(bool open) {
    std::lock_guard<std::mutex> lock(mutex_);
    const bool wasOpen = panelOpen_;
    panelOpen_ = open;
    if (open) {
        if (cleanScreenshotMode_) {
            cleanScreenshotMode_ = false;
        }
        if (!wasOpen) {
            focusPane_            = FocusPane::Sidebar;
            pendingFocusTransfer_ = FocusTransfer::ToSidebar;
        }
    } else {
        focusPane_            = FocusPane::Sidebar;
        pendingFocusTransfer_ = FocusTransfer::None;
    }
    RecomputeActiveWorkLocked();
}

bool OverlayState::IsPanelOpen() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return panelOpen_;
}

FocusPane OverlayState::GetFocusPane() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return focusPane_;
}

void OverlayState::SetFocusPane(FocusPane pane, bool requestImGuiFocus) {
    std::lock_guard<std::mutex> lock(mutex_);
    focusPane_ = pane;
    if (requestImGuiFocus) {
        pendingFocusTransfer_ = (pane == FocusPane::Content)
                                    ? FocusTransfer::ToContent
                                    : FocusTransfer::ToSidebar;
    }
}

FocusTransfer OverlayState::ConsumeFocusTransfer() {
    std::lock_guard<std::mutex> lock(mutex_);
    const FocusTransfer t = pendingFocusTransfer_;
    pendingFocusTransfer_ = FocusTransfer::None;
    return t;
}

void OverlayState::EnterContentPane() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!panelOpen_) {
        return;
    }
    focusPane_            = FocusPane::Content;
    pendingFocusTransfer_ = FocusTransfer::ToContent;
}

bool OverlayState::HandleBackOrEscape() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!panelOpen_) {
        return true;
    }
    if (focusPane_ == FocusPane::Content) {
        focusPane_            = FocusPane::Sidebar;
        pendingFocusTransfer_ = FocusTransfer::ToSidebar;
        return false;
    }
    panelOpen_            = false;
    focusPane_            = FocusPane::Sidebar;
    pendingFocusTransfer_ = FocusTransfer::None;
    RecomputeActiveWorkLocked();
    return true;
}

void OverlayState::SetCleanScreenshotMode(bool enabled) {
    std::lock_guard<std::mutex> lock(mutex_);
    cleanScreenshotMode_ = enabled;
    if (enabled) {
        panelOpen_            = false;
        focusPane_            = FocusPane::Sidebar;
        pendingFocusTransfer_ = FocusTransfer::None;
    }
    RecomputeActiveWorkLocked();
}

bool OverlayState::IsCleanScreenshotMode() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return cleanScreenshotMode_;
}

// ---- Config & INI ----

OverlayConfig OverlayState::GetConfig() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return config_;
}

void OverlayState::SetConfig(const OverlayConfig& cfg) {
    std::lock_guard<std::mutex> lock(mutex_);
    config_.panelHotkeyVk       = cfg.panelHotkeyVk & 0xFFU;
    config_.panelHotkeyMods     = cfg.panelHotkeyMods & kAllModsMask;
    config_.cleanShotHotkeyVk   = cfg.cleanShotHotkeyVk & 0xFFU;
    config_.cleanShotHotkeyMods = cfg.cleanShotHotkeyMods & kAllModsMask;
    config_.gamepadToggleMask   = cfg.gamepadToggleMask;
    config_.hdrWhiteNits        = (cfg.hdrWhiteNits <= 0.0f) ? 0.0f : ClampFloat(cfg.hdrWhiteNits, 80.0f, 1000.0f);
    config_.uiScale             = (cfg.uiScale <= 0.0f) ? 0.0f : ClampFloat(cfg.uiScale, 0.5f, 2.5f);
    config_.globalOpacity       = ClampFloat(cfg.globalOpacity, 0.2f, 1.0f);
    config_.panelDockSide       = ClampDockSide(cfg.panelDockSide);
    config_.panelWidthPct       = ClampFloat(cfg.panelWidthPct, kMinPanelWidthPct, kMaxPanelWidthPct);
    config_.panelBgAlpha        = ClampFloat(cfg.panelBgAlpha, kMinPanelBgAlpha, kMaxPanelBgAlpha);
    config_.panelPinned         = cfg.panelPinned;
    RecomputeActiveWorkLocked();
}

void OverlayState::SetHdrWhiteNits(float nits) {
    std::lock_guard<std::mutex> lock(mutex_);
    config_.hdrWhiteNits = (nits <= 0.0f) ? 0.0f : ClampFloat(nits, 80.0f, 1000.0f);
}

void OverlayState::SetUiScale(float scale) {
    std::lock_guard<std::mutex> lock(mutex_);
    config_.uiScale = (scale <= 0.0f) ? 0.0f : ClampFloat(scale, 0.5f, 2.5f);
}

void OverlayState::SetGlobalOpacity(float opacity) {
    std::lock_guard<std::mutex> lock(mutex_);
    config_.globalOpacity = ClampFloat(opacity, 0.2f, 1.0f);
}

void OverlayState::SetPanelHotkey(uint32_t vkCode, uint32_t mods) {
    std::lock_guard<std::mutex> lock(mutex_);
    config_.panelHotkeyVk   = vkCode & 0xFFU;
    config_.panelHotkeyMods = mods & kAllModsMask;
}

void OverlayState::SetCleanShotHotkey(uint32_t vkCode, uint32_t mods) {
    std::lock_guard<std::mutex> lock(mutex_);
    config_.cleanShotHotkeyVk   = vkCode & 0xFFU;
    config_.cleanShotHotkeyMods = mods & kAllModsMask;
}

void OverlayState::SetGamepadToggleMask(uint32_t padMask) {
    std::lock_guard<std::mutex> lock(mutex_);
    config_.gamepadToggleMask = padMask;
}

void OverlayState::SetPanelDockSide(int dockSide) {
    std::lock_guard<std::mutex> lock(mutex_);
    config_.panelDockSide = ClampDockSide(dockSide);
}

void OverlayState::SetPanelWidthPct(float widthPct) {
    std::lock_guard<std::mutex> lock(mutex_);
    config_.panelWidthPct = ClampFloat(widthPct, kMinPanelWidthPct, kMaxPanelWidthPct);
}

void OverlayState::SetPanelBgAlpha(float bgAlpha) {
    std::lock_guard<std::mutex> lock(mutex_);
    config_.panelBgAlpha = ClampFloat(bgAlpha, kMinPanelBgAlpha, kMaxPanelBgAlpha);
}

void OverlayState::SetPanelPinned(bool pinned) {
    std::lock_guard<std::mutex> lock(mutex_);
    config_.panelPinned = pinned;
    RecomputeActiveWorkLocked();
}

bool OverlayState::IsPanelPinned() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return config_.panelPinned;
}

void OverlayState::SetIniPath(const std::string& path) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!path.empty()) {
        iniPath_ = path;
    }
}

std::string OverlayState::GetIniPath() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return iniPath_;
}

bool OverlayState::LoadIniFromString(const std::string& content) {
    std::lock_guard<std::mutex> lock(mutex_);

    std::istringstream iss(content);
    std::string line;
    std::string currentSection;

    while (std::getline(iss, line)) {
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        if (line.size() >= 3 &&
            static_cast<unsigned char>(line[0]) == 0xEF &&
            static_cast<unsigned char>(line[1]) == 0xBB &&
            static_cast<unsigned char>(line[2]) == 0xBF) {
            line.erase(0, 3);
        }

        std::string trimmed = TrimWhitespace(line);
        if (trimmed.empty() || trimmed[0] == ';' || trimmed[0] == '#') {
            continue;
        }

        if (trimmed.front() == '[' && trimmed.back() == ']') {
            currentSection = TrimWhitespace(trimmed.substr(1, trimmed.size() - 2));
            continue;
        }

        size_t eq = trimmed.find('=');
        if (eq == std::string::npos) continue;

        std::string key = TrimWhitespace(trimmed.substr(0, eq));
        std::string val = TrimWhitespace(trimmed.substr(eq + 1));
        size_t semi = val.find(';');
        if (semi != std::string::npos) {
            val = TrimWhitespace(val.substr(0, semi));
        }

        std::string keyLo = ToLowerAscii(key);
        std::string secLo = ToLowerAscii(currentSection);

        if (secLo == "general" || secLo.empty()) {
            uint32_t uval = 0;
            float fval = 0.0f;
            if (keyLo == "panelhotkeyvk" || keyLo == "panelhotkey" ||
                keyLo == "hubhotkeyvk" || keyLo == "hubhotkey") {
                if (ParseVkCodeToken(val, uval)) config_.panelHotkeyVk = uval;
            } else if (keyLo == "panelhotkeymods" || keyLo == "hubhotkeymods") {
                if (ParseUint32Token(val, uval)) config_.panelHotkeyMods = uval & kAllModsMask;
            } else if (keyLo == "cleanshothotkeyvk" || keyLo == "cleanshothotkey") {
                if (ParseVkCodeToken(val, uval)) config_.cleanShotHotkeyVk = uval;
            } else if (keyLo == "cleanshothotkeymods") {
                if (ParseUint32Token(val, uval)) config_.cleanShotHotkeyMods = uval & kAllModsMask;
            } else if (keyLo == "gamepadtogglemask") {
                if (ParseUint32Token(val, uval)) config_.gamepadToggleMask = uval;
            } else if (keyLo == "hdrwhitenits") {
                if (ParseFloatToken(val, fval)) {
                    config_.hdrWhiteNits = (fval <= 0.0f) ? 0.0f : ClampFloat(fval, 80.0f, 1000.0f);
                }
            } else if (keyLo == "uiscale") {
                if (ParseFloatToken(val, fval)) {
                    config_.uiScale = (fval <= 0.0f) ? 0.0f : ClampFloat(fval, 0.5f, 2.5f);
                }
            } else if (keyLo == "globalopacity") {
                if (ParseFloatToken(val, fval)) {
                    config_.globalOpacity = ClampFloat(fval, 0.2f, 1.0f);
                }
            } else if (keyLo == "paneldockside") {
                int dockVal = kPanelDockLeft;
                if (ParseDockSideToken(val, dockVal)) {
                    config_.panelDockSide = dockVal;
                }
            } else if (keyLo == "panelwidthpct") {
                if (ParseFloatToken(val, fval)) {
                    config_.panelWidthPct = ClampFloat(fval, kMinPanelWidthPct, kMaxPanelWidthPct);
                }
            } else if (keyLo == "panelbgalpha") {
                if (ParseFloatToken(val, fval)) {
                    config_.panelBgAlpha = ClampFloat(fval, kMinPanelBgAlpha, kMaxPanelBgAlpha);
                }
            } else if (keyLo == "panelpinned") {
                config_.panelPinned = ParseBoolToken(val, config_.panelPinned);
            }
        } else if (secLo == "layers") {
            constexpr size_t kSuffixLen = 8U; // ".visible" or ".opacity"
            if (key.size() > kSuffixLen) {
                const std::string suffix = keyLo.substr(keyLo.size() - kSuffixLen);
                const std::string layerId = TrimWhitespace(key.substr(0, key.size() - kSuffixLen));
                if (!layerId.empty()) {
                    LayerOverride& p = persistedLayers_[layerId];
                    float fval = 0.0f;
                    if (suffix == ".visible") {
                        p.hasVisible = true;
                        p.visible    = ParseBoolToken(val, true);
                    } else if (suffix == ".opacity") {
                        if (ParseFloatToken(val, fval)) {
                            p.hasOpacity = true;
                            p.opacity    = ClampFloat(fval, 0.10f, 1.00f);
                        }
                    }
                }
            }
        } else if (secLo.rfind("layer.", 0) == 0 && currentSection.size() > 6) {
            // Legacy compatibility: [Layer.<id>]
            std::string layerId = currentSection.substr(6);
            LayerOverride& p = persistedLayers_[layerId];
            float fval = 0.0f;
            if (keyLo == "visible") {
                p.hasVisible = true;
                p.visible    = ParseBoolToken(val, true);
            } else if (keyLo == "opacity") {
                if (ParseFloatToken(val, fval)) {
                    p.hasOpacity = true;
                    p.opacity    = ClampFloat(fval, 0.10f, 1.00f);
                }
            }
        }
    }

    // Apply loaded persisted settings to any already-registered layers.
    for (size_t i = 1; i < layers_.size(); ++i) {
        LayerSlot& s = layers_[i];
        if (!s.alive) continue;
        auto it = persistedLayers_.find(s.id);
        if (it == persistedLayers_.end()) continue;
        if (it->second.hasVisible) {
            s.visible = it->second.visible;
        }
        if (it->second.hasOpacity) {
            s.opacity = ClampFloat(it->second.opacity, 0.10f, 1.00f);
        }
    }

    RecomputeActiveWorkLocked();
    return true;
}

void OverlayState::SyncLiveLayersToPersistedLocked() {
    for (size_t i = 1; i < layers_.size(); ++i) {
        const LayerSlot& s = layers_[i];
        if (!s.alive) continue;
        PersistedLayerConfig& p = persistedLayers_[s.id];
        p.hasVisible = true;
        p.visible    = s.visible;
        p.hasOpacity = true;
        p.opacity    = s.opacity;
    }
}

std::string OverlayState::SaveIniToString() {
    std::lock_guard<std::mutex> lock(mutex_);
    SyncLiveLayersToPersistedLocked();

    std::ostringstream oss;
    char buf[128];

    oss << "; mhw_overlay.dll configuration (Keyboard + Gamepad Unified Panel)\n";
    oss << "[General]\n";
    std::snprintf(buf, sizeof(buf), "PanelHotkeyVk=0x%02X\n", config_.panelHotkeyVk);
    oss << buf;
    std::snprintf(buf, sizeof(buf), "PanelHotkeyMods=%u\n", config_.panelHotkeyMods);
    oss << buf;
    std::snprintf(buf, sizeof(buf), "CleanShotHotkeyVk=0x%02X\n", config_.cleanShotHotkeyVk);
    oss << buf;
    std::snprintf(buf, sizeof(buf), "CleanShotHotkeyMods=%u\n", config_.cleanShotHotkeyMods);
    oss << buf;
    std::snprintf(buf, sizeof(buf), "GamepadToggleMask=0x%X\n", config_.gamepadToggleMask);
    oss << buf;
    std::snprintf(buf, sizeof(buf), "HdrWhiteNits=%.1f\n", config_.hdrWhiteNits);
    oss << buf;
    std::snprintf(buf, sizeof(buf), "UiScale=%.2f\n", config_.uiScale);
    oss << buf;
    std::snprintf(buf, sizeof(buf), "GlobalOpacity=%.2f\n", config_.globalOpacity);
    oss << buf;
    std::snprintf(buf, sizeof(buf), "PanelDockSide=%d\n", config_.panelDockSide);
    oss << buf;
    std::snprintf(buf, sizeof(buf), "PanelWidthPct=%.2f\n", config_.panelWidthPct);
    oss << buf;
    std::snprintf(buf, sizeof(buf), "PanelBgAlpha=%.2f\n", config_.panelBgAlpha);
    oss << buf;
    oss << "PanelPinned=" << (config_.panelPinned ? "1" : "0") << "\n";

    std::vector<std::string> ids;
    ids.reserve(persistedLayers_.size());
    for (const auto& kv : persistedLayers_) {
        ids.push_back(kv.first);
    }
    std::sort(ids.begin(), ids.end());

    if (!ids.empty()) {
        oss << "\n[Layers]\n";
        for (const std::string& id : ids) {
            const LayerOverride& p = persistedLayers_.at(id);
            if (p.hasVisible) {
                oss << id << ".visible=" << (p.visible ? "1" : "0") << "\n";
            }
            if (p.hasOpacity) {
                std::snprintf(buf, sizeof(buf), "%.2f", ClampFloat(p.opacity, 0.10f, 1.00f));
                oss << id << ".opacity=" << buf << "\n";
            }
        }
    }

    return oss.str();
}

bool OverlayState::LoadIni(const std::string& path) {
    std::ifstream ifs(path, std::ios::in | std::ios::binary);
    if (!ifs.is_open()) {
        return false;
    }
    std::ostringstream ss;
    ss << ifs.rdbuf();
    return LoadIniFromString(ss.str());
}

bool OverlayState::SaveIni(const std::string& path) {
    const std::string text = SaveIniToString();
    std::ofstream ofs(path, std::ios::out | std::ios::binary | std::ios::trunc);
    if (!ofs.is_open()) {
        return false;
    }
    ofs.write(text.data(), static_cast<std::streamsize>(text.size()));
    return ofs.good();
}

bool OverlayState::SaveConfigNow() {
    std::string path;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        path = iniPath_;
    }
    return SaveIni(path);
}

// ---- Capture Arbitration (KB + Gamepad + External Coexistence) ----

void OverlayState::SetImGuiWantTextInput(bool wantTextInput) {
    std::lock_guard<std::mutex> lock(mutex_);
    imguiWantText_ = wantTextInput;
}

void OverlayState::NotifyExternalCapture(const char* sourceTag, bool captureKeyboard, bool captureGamepad) {
    if (!sourceTag || sourceTag[0] == '\0') return;
    std::lock_guard<std::mutex> lock(mutex_);
    std::string key(sourceTag);
    if (!captureKeyboard && !captureGamepad) {
        externalCaptures_.erase(key);
    } else {
        externalCaptures_[key] = ExternalCaptureEntry{captureKeyboard, captureGamepad};
    }
}

bool OverlayState::HasExternalCaptureLocked() const {
    for (const auto& kv : externalCaptures_) {
        if (kv.second.captureKeyboard || kv.second.captureGamepad) {
            return true;
        }
    }
    return false;
}

bool OverlayState::HasExternalCapture() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return HasExternalCaptureLocked();
}

bool OverlayState::IsOverlayCapturingKeyboard() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return panelOpen_ && !cleanScreenshotMode_;
}

bool OverlayState::IsOverlayCapturingGamepad() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return panelOpen_ && !cleanScreenshotMode_;
}

bool OverlayState::IsCapturingKeyboard() const {
    std::lock_guard<std::mutex> lock(mutex_);
    if (panelOpen_ && !cleanScreenshotMode_) return true;
    for (const auto& kv : externalCaptures_) {
        if (kv.second.captureKeyboard) return true;
    }
    return false;
}

bool OverlayState::IsCapturingGamepad() const {
    std::lock_guard<std::mutex> lock(mutex_);
    if (panelOpen_ && !cleanScreenshotMode_) return true;
    for (const auto& kv : externalCaptures_) {
        if (kv.second.captureGamepad) return true;
    }
    return false;
}

bool OverlayState::IsImGuiWantTextInput() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return panelOpen_ && !cleanScreenshotMode_ && imguiWantText_;
}

// ---- Hotkey Registry ----

MhwOverlayHotkeyHandle OverlayState::RegisterHotkey(const MhwOverlayHotkeyDesc* desc) {
    if (!desc) return MHW_OVERLAY_INVALID_HANDLE;
    if (desc->structSize < static_cast<uint32_t>(sizeof(MhwOverlayHotkeyDesc))) {
        return MHW_OVERLAY_INVALID_HANDLE;
    }
    if (!desc->id || desc->id[0] == '\0') {
        return MHW_OVERLAY_INVALID_HANDLE;
    }

    std::lock_guard<std::mutex> lock(mutex_);

    uint32_t slotIdx = 0;
    if (!freeHotkeySlots_.empty()) {
        slotIdx = freeHotkeySlots_.back();
        freeHotkeySlots_.pop_back();
    } else {
        slotIdx = static_cast<uint32_t>(hotkeys_.size());
        hotkeys_.emplace_back();
    }

    HotkeySlot& s = hotkeys_[slotIdx];
    if (s.generation == 0) s.generation = 1;
    s.alive       = true;
    s.id          = desc->id;
    s.ownerMod    = (desc->ownerMod && desc->ownerMod[0]) ? desc->ownerMod : "unknown";
    s.displayName = (desc->displayName && desc->displayName[0]) ? desc->displayName : desc->id;
    s.vkCode      = desc->vkCode & 0xFFU;
    s.modifiers   = desc->modifiers & kAllModsMask;
    s.flags       = desc->flags;
    s.onTrigger   = desc->onTrigger;
    s.userData    = desc->userData;
    s.pendingCount.store(0, std::memory_order_relaxed);

    return MakeHandle(slotIdx, s.generation);
}

void OverlayState::UnregisterHotkey(MhwOverlayHotkeyHandle handle) {
    if (handle == MHW_OVERLAY_INVALID_HANDLE) return;
    std::lock_guard<std::mutex> lock(mutex_);

    const uint32_t slotIdx = HandleSlot(handle);
    const uint32_t gen     = HandleGen(handle);
    if (slotIdx == 0 || slotIdx >= hotkeys_.size()) return;

    HotkeySlot& s = hotkeys_[slotIdx];
    if (!s.alive || s.generation != gen) return;

    s.alive     = false;
    s.onTrigger = nullptr;
    s.userData  = nullptr;
    s.pendingCount.store(0, std::memory_order_relaxed);
    s.generation++;
    if (s.generation == 0) s.generation = 1;
    freeHotkeySlots_.push_back(slotIdx);
}

bool OverlayState::UpdateHotkeyBinding(MhwOverlayHotkeyHandle handle, uint32_t vkCode, uint32_t modifiers) {
    if (handle == MHW_OVERLAY_INVALID_HANDLE) return false;
    std::lock_guard<std::mutex> lock(mutex_);

    const uint32_t slotIdx = HandleSlot(handle);
    const uint32_t gen     = HandleGen(handle);
    if (slotIdx == 0 || slotIdx >= hotkeys_.size()) return false;

    HotkeySlot& s = hotkeys_[slotIdx];
    if (!s.alive || s.generation != gen) return false;

    s.vkCode    = vkCode & 0xFFU;
    s.modifiers = modifiers & kAllModsMask;
    return true;
}

uint32_t OverlayState::ConsumeHotkeyTriggers(MhwOverlayHotkeyHandle handle) {
    if (handle == MHW_OVERLAY_INVALID_HANDLE) return 0;
    std::lock_guard<std::mutex> lock(mutex_);

    const uint32_t slotIdx = HandleSlot(handle);
    const uint32_t gen     = HandleGen(handle);
    if (slotIdx == 0 || slotIdx >= hotkeys_.size()) return 0;

    HotkeySlot& s = hotkeys_[slotIdx];
    if (!s.alive || s.generation != gen) return 0;

    return s.pendingCount.exchange(0, std::memory_order_acq_rel);
}

bool OverlayState::HasHotkeyConflictLocked(uint32_t slotIdx, uint32_t vkCode, uint32_t mods) const {
    if (vkCode == 0) return false;
    const uint32_t m = mods & kAllModsMask;

    if (config_.panelHotkeyVk != 0 && config_.panelHotkeyVk == vkCode && config_.panelHotkeyMods == m) {
        return true;
    }
    if (config_.cleanShotHotkeyVk != 0 && config_.cleanShotHotkeyVk == vkCode && config_.cleanShotHotkeyMods == m) {
        return true;
    }

    for (size_t i = 1; i < hotkeys_.size(); ++i) {
        if (i == slotIdx) continue;
        const HotkeySlot& other = hotkeys_[i];
        if (!other.alive || other.vkCode == 0) continue;
        if (other.vkCode == vkCode && other.modifiers == m) {
            return true;
        }
    }
    return false;
}

bool OverlayState::HasHotkeyConflict(MhwOverlayHotkeyHandle handle) const {
    if (handle == MHW_OVERLAY_INVALID_HANDLE) return false;
    std::lock_guard<std::mutex> lock(mutex_);

    const uint32_t slotIdx = HandleSlot(handle);
    const uint32_t gen     = HandleGen(handle);
    if (slotIdx == 0 || slotIdx >= hotkeys_.size()) return false;

    const HotkeySlot& s = hotkeys_[slotIdx];
    if (!s.alive || s.generation != gen) return false;

    return HasHotkeyConflictLocked(slotIdx, s.vkCode, s.modifiers);
}

bool OverlayState::HasAnyHotkeyConflict() const {
    std::lock_guard<std::mutex> lock(mutex_);
    if (config_.panelHotkeyVk != 0 &&
        config_.panelHotkeyVk == config_.cleanShotHotkeyVk &&
        config_.panelHotkeyMods == config_.cleanShotHotkeyMods) {
        return true;
    }
    for (size_t i = 1; i < hotkeys_.size(); ++i) {
        const HotkeySlot& s = hotkeys_[i];
        if (!s.alive || s.vkCode == 0) continue;
        if (HasHotkeyConflictLocked(static_cast<uint32_t>(i), s.vkCode, s.modifiers)) {
            return true;
        }
    }
    return false;
}

std::vector<HubHotkeySnapshot> OverlayState::CollectHubHotkeys() const {
    std::vector<HubHotkeySnapshot> out;
    std::lock_guard<std::mutex> lock(mutex_);

    out.reserve(hotkeys_.size());
    for (size_t i = 1; i < hotkeys_.size(); ++i) {
        const HotkeySlot& s = hotkeys_[i];
        if (!s.alive) continue;
        HubHotkeySnapshot item;
        item.handle      = MakeHandle(static_cast<uint32_t>(i), s.generation);
        item.id          = s.id;
        item.ownerMod    = s.ownerMod;
        item.displayName = s.displayName;
        item.vkCode      = s.vkCode;
        item.modifiers   = s.modifiers;
        item.flags       = s.flags;
        item.hasConflict = HasHotkeyConflictLocked(static_cast<uint32_t>(i), s.vkCode, s.modifiers);
        out.push_back(std::move(item));
    }
    return out;
}

bool OverlayState::ProcessKeyDown(uint32_t vkCode, uint32_t modifiers, bool isRepeat, bool typingActive) {
    if (vkCode == 0) return false;
    const uint32_t vk   = vkCode & 0xFFU;
    const uint32_t mods = modifiers & kAllModsMask;

    struct PendingCallback {
        MhwOverlayHotkeyFn     fn;
        MhwOverlayHotkeyHandle handle;
        void*                  userData;
    };
    std::vector<PendingCallback> callbacks;
    bool consumed = false;

    {
        std::lock_guard<std::mutex> lock(mutex_);

        // External UI/console (e.g. mhw_rng console) suppresses overlay hotkeys cleanly.
        if (HasExternalCaptureLocked()) {
            return false;
        }

        // 1. Built-in Unified Panel toggle hotkey (default F10)
        if (!isRepeat && !typingActive &&
            config_.panelHotkeyVk != 0 &&
            vk == config_.panelHotkeyVk && mods == config_.panelHotkeyMods) {
            panelOpen_ = !panelOpen_;
            if (panelOpen_) {
                if (cleanScreenshotMode_) {
                    cleanScreenshotMode_ = false;
                }
                focusPane_            = FocusPane::Sidebar;
                pendingFocusTransfer_ = FocusTransfer::ToSidebar;
            } else {
                focusPane_            = FocusPane::Sidebar;
                pendingFocusTransfer_ = FocusTransfer::None;
            }
            RecomputeActiveWorkLocked();
            return true;
        }

        // 2. Built-in Clean Screenshot toggle hotkey (default ScrollLock)
        if (!isRepeat && !typingActive &&
            config_.cleanShotHotkeyVk != 0 &&
            vk == config_.cleanShotHotkeyVk && mods == config_.cleanShotHotkeyMods) {
            cleanScreenshotMode_ = !cleanScreenshotMode_;
            if (cleanScreenshotMode_) {
                panelOpen_            = false;
                focusPane_            = FocusPane::Sidebar;
                pendingFocusTransfer_ = FocusTransfer::None;
            }
            RecomputeActiveWorkLocked();
            return true;
        }

        // 3. Ctrl+Tab / Ctrl+Shift+Tab switches vertical tabs while panel is open
        if (!typingActive && panelOpen_ && vk == 0x09 /* VK_TAB */ && (mods & kMhwOverlayModCtrl)) {
            StepActiveTabLocked((mods & kMhwOverlayModShift) ? -1 : +1);
            return true;
        }

        // 4. Registered mod hotkeys
        for (size_t i = 1; i < hotkeys_.size(); ++i) {
            HotkeySlot& s = hotkeys_[i];
            if (!s.alive || s.vkCode == 0) continue;
            if (s.vkCode != vk || s.modifiers != mods) continue;
            if (isRepeat && !(s.flags & kMhwOverlayHotkeyFlagAllowRepeat)) continue;
            if (typingActive && (s.flags & kMhwOverlayHotkeyFlagIgnoreWhenTyping)) continue;

            s.pendingCount.fetch_add(1, std::memory_order_acq_rel);
            if (s.flags & kMhwOverlayHotkeyFlagConsumeKey) {
                consumed = true;
            }
            if (s.onTrigger) {
                callbacks.push_back(PendingCallback{
                    s.onTrigger,
                    MakeHandle(static_cast<uint32_t>(i), s.generation),
                    s.userData,
                });
            }
        }
    }

    for (const auto& cb : callbacks) {
        cb.fn(cb.handle, cb.userData);
    }
    return consumed;
}

bool OverlayState::ProcessGamepadEdges(const GamepadState& pad, bool typingActive) {
    if (!pad.connected || typingActive) return false;
    std::lock_guard<std::mutex> lock(mutex_);

    if (HasExternalCaptureLocked()) {
        return false;
    }

    // 1. Toggle unified panel combo (default LB + Back)
    if (config_.gamepadToggleMask != 0 &&
        (pad.buttons & config_.gamepadToggleMask) == config_.gamepadToggleMask &&
        (pad.buttonsPressed & config_.gamepadToggleMask) != 0) {
        panelOpen_ = !panelOpen_;
        if (panelOpen_) {
            if (cleanScreenshotMode_) {
                cleanScreenshotMode_ = false;
            }
            focusPane_            = FocusPane::Sidebar;
            pendingFocusTransfer_ = FocusTransfer::ToSidebar;
        } else {
            focusPane_            = FocusPane::Sidebar;
            pendingFocusTransfer_ = FocusTransfer::None;
        }
        RecomputeActiveWorkLocked();
        return true;
    }

    // 2. When panel is open, LB / RB cycles vertical tabs
    if (panelOpen_ && !cleanScreenshotMode_) {
        if ((pad.buttonsPressed & kMhwOvlPadLB) != 0 && !(pad.buttons & kMhwOvlPadBack)) {
            StepActiveTabLocked(-1);
        } else if ((pad.buttonsPressed & kMhwOvlPadRB) != 0) {
            StepActiveTabLocked(+1);
        }
    }
    return false;
}

// ---- Display Info, Frame Input & IME Caret ----

void OverlayState::UpdateDisplaySnapshot(const DisplaySnapshot& snap) {
    std::lock_guard<std::mutex> lock(mutex_);
    display_ = snap;
}

void OverlayState::GetDisplayInfo(MhwOverlayDisplayInfo* outInfo) const {
    if (!outInfo) return;
    std::lock_guard<std::mutex> lock(mutex_);

    MhwOverlayDisplayInfo info{};
    info.structSize          = static_cast<uint32_t>(sizeof(MhwOverlayDisplayInfo));
    info.width               = display_.width;
    info.height              = display_.height;
    info.clientWidth         = display_.clientWidth;
    info.clientHeight        = display_.clientHeight;
    info.dpiScale            = display_.dpiScale;
    info.uiScale             = display_.uiScale;
    info.hdrWhiteNits        = display_.hdr.effectiveWhiteNits;
    info.deltaSec            = display_.deltaSec;
    info.reserved0           = 0;
    info.frameIndex          = display_.frameIndex;
    info.isDx12              = display_.isDx12 ? 1U : 0U;
    info.isHdr               = (display_.hdr.mode != HdrMode::Sdr) ? 1U : 0U;
    info.hdrMode             = static_cast<uint8_t>(display_.hdr.mode);
    info.panelOpen           = panelOpen_ ? 1U : 0U;
    info.cleanScreenshotMode = cleanScreenshotMode_ ? 1U : 0U;
    info.gamepadConnected    = frameInput_.gamepad.connected ? 1U : 0U;
    info.gameTextInputActive = frameInput_.gameTextInputActive ? 1U : 0U;
    info.reserved1           = 0;
    *outInfo = info;
}

DisplaySnapshot OverlayState::GetDisplaySnapshot() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return display_;
}

void OverlayState::UpdateFrameInput(const FrameInputSnapshot& snap) {
    std::lock_guard<std::mutex> lock(mutex_);
    frameInput_ = snap;
}

FrameInputSnapshot OverlayState::GetFrameInput() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return frameInput_;
}

void OverlayState::SetImeCaretPos(float clientX, float clientY, float lineHeightPx) {
    std::lock_guard<std::mutex> lock(mutex_);
    imeCaret_.valid        = true;
    imeCaret_.clientX      = clientX;
    imeCaret_.clientY      = clientY;
    imeCaret_.lineHeightPx = (lineHeightPx > 1.0f) ? lineHeightPx : 18.0f;
}

bool OverlayState::ConsumeImeCaretState(ImeCaretState& outState) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!imeCaret_.valid) {
        return false;
    }
    outState        = imeCaret_;
    imeCaret_.valid = false;
    return true;
}

void OverlayState::ResetForTests() {
    std::lock_guard<std::mutex> lock(mutex_);

    ready_.store(false, std::memory_order_relaxed);
    hasActiveRenderWork_.store(false, std::memory_order_relaxed);

    tabs_.clear();
    tabs_.emplace_back();
    freeTabSlots_.clear();
    activeTab_       = MHW_OVERLAY_INVALID_HANDLE;
    userPickedTab_   = false;
    nextTabRegOrder_ = 1;

    layers_.clear();
    layers_.emplace_back();
    freeLayerSlots_.clear();
    nextLayerRegOrder_ = 1;

    imguiWantText_ = false;
    externalCaptures_.clear();

    hotkeys_.clear();
    hotkeys_.emplace_back();
    freeHotkeySlots_.clear();

    panelOpen_            = false;
    focusPane_            = FocusPane::Sidebar;
    pendingFocusTransfer_ = FocusTransfer::None;
    cleanScreenshotMode_  = false;
    config_              = OverlayConfig{};
    iniPath_             = "nativePC\\plugins\\mhw_overlay.ini";
    persistedLayers_.clear();

    display_    = DisplaySnapshot{};
    frameInput_ = FrameInputSnapshot{};
    imeCaret_   = ImeCaretState{};
}

OverlayState& GetOverlayState() {
    static OverlayState s_state;
    return s_state;
}

const MhwOverlayLayerApi* GetLayerApiTable() {
    return &g_layerApi;
}

const MhwOverlayInputApi* GetInputApiTable() {
    return &g_inputApi;
}

} // namespace mhw_overlay
