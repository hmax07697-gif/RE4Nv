// NVIDIA Reflex via nvapi64.dll (real NvAPI on NVIDIA, intercepted by OptiScaler's fakenvapi on AMD/Intel).
#pragma once

namespace reflex {
enum Mode : int { Off = 0, On = 1, Boost = 2 };

std::atomic<int> mode{Off};
std::atomic<int> appliedMode{-1};
std::atomic<ID3D12Device*> device{nullptr};
std::atomic<uint64_t> frameId{0};
std::atomic<uint64_t> renderFrameId{0};
std::atomic<uint64_t> lastRenderEndId{0};
std::atomic<uint64_t> lastPresentId{0};
std::atomic<uint64_t> lastHidTick{0};
std::atomic<uint64_t> sleepCalls{0};
std::atomic<bool> inited{false};
std::atomic<bool> available{false};

std::mutex statusMutex;
std::string status = "off";

void SetStatus(const std::string& s) {
    {
        std::lock_guard<std::mutex> lock(statusMutex);
        if (s == status) return;
        status = s;
    }
    Log("Reflex: %s", s.c_str());
}

std::string Status() {
    std::lock_guard<std::mutex> lock(statusMutex);
    return status;
}

const char* ModeName(int m) {
    return m == Boost ? "On + Boost" : m == On ? "On" : "Off";
}

#pragma pack(push, 4)
struct SetSleepModeParams {
    uint32_t version;
    uint8_t bLowLatencyMode;
    uint8_t bLowLatencyBoost;
    uint8_t _pad0[2];
    uint32_t minimumIntervalUs;
    uint8_t bUseMarkersToOptimize;
    uint8_t bUseMinQueueTime;
    uint8_t rsvd[30];
};
#pragma pack(pop)
static_assert(sizeof(SetSleepModeParams) == 44, "NV_SET_SLEEP_MODE_PARAMS_V1 size mismatch");

#pragma pack(push, 8)
struct LatencyMarkerParams {
    uint32_t version;
    uint64_t frameID;
    uint32_t markerType;
    uint64_t rsvd0;
    uint8_t rsvd[56];
};
#pragma pack(pop)
static_assert(sizeof(LatencyMarkerParams) == 88, "NV_LATENCY_MARKER_PARAMS_V1 size mismatch");

enum MarkerType : uint32_t {
    SIMULATION_START = 0,
    SIMULATION_END = 1,
    RENDERSUBMIT_START = 2,
    RENDERSUBMIT_END = 3,
    PRESENT_START = 4,
    PRESENT_END = 5,
    INPUT_SAMPLE = 6,
};

using QueryInterfaceFn = void* (*)(uint32_t);
using InitFn = int (*)();
using SetSleepModeFn = int (*)(IUnknown*, SetSleepModeParams*);
using SleepFn = int (*)(IUnknown*);
using SetMarkerFn = int (*)(IUnknown*, LatencyMarkerParams*);

SetSleepModeFn fnSetSleepMode = nullptr;
SleepFn fnSleep = nullptr;
SetMarkerFn fnSetMarker = nullptr;

bool EnsureInit() {
    if (inited.load()) return available.load();
    static std::mutex initMutex;
    std::lock_guard<std::mutex> lock(initMutex);
    if (inited.load()) return available.load();

    HMODULE m = LoadLibraryW(L"nvapi64.dll");
    if (!m) {
        inited = true;
        SetStatus("unavailable (nvapi64.dll not loaded)");
        return false;
    }
    const auto qi = reinterpret_cast<QueryInterfaceFn>(GetProcAddress(m, "nvapi_QueryInterface"));
    const auto init = qi ? reinterpret_cast<InitFn>(qi(0x0150e828u)) : nullptr;
    fnSetSleepMode = qi ? reinterpret_cast<SetSleepModeFn>(qi(0xac1ca9e0u)) : nullptr;
    fnSleep = qi ? reinterpret_cast<SleepFn>(qi(0x852cd1d2u)) : nullptr;
    fnSetMarker = qi ? reinterpret_cast<SetMarkerFn>(qi(0xd9984c05u)) : nullptr;
    if (!init || !fnSetSleepMode || !fnSleep || !fnSetMarker) {
        inited = true;
        SetStatus("unavailable (Reflex exports missing)");
        return false;
    }
    const int r = init();
    if (r != 0) {
        inited = true;
        SetStatus("init failed (" + std::to_string(r) + ")");
        return false;
    }
    available = true;
    inited = true;
    wchar_t path[MAX_PATH]{};
    GetModuleFileNameW(m, path, MAX_PATH);
    Log("Reflex: nvapi64.dll loaded from %ls", path);
    return true;
}

void ApplyModeIfNeeded(ID3D12Device* dev) {
    const int want = mode.load();
    if (want == appliedMode.load()) return;
    if (want == Off && !inited.load()) {
        appliedMode = Off;
        SetStatus("off");
        return;
    }
    if (!dev) return;
    if (!EnsureInit()) {
        appliedMode = want;
        return;
    }
    SetSleepModeParams p{};
    p.version = uint32_t(sizeof(p) | (1u << 16));
    p.bLowLatencyMode = want != Off ? 1 : 0;
    p.bLowLatencyBoost = want == Boost ? 1 : 0;
    p.minimumIntervalUs = 0;
    // NVSDK_NGX / fakenvapi: keep markers off on Off, enable markers on On/Boost
    p.bUseMarkersToOptimize = want != Off ? 1 : 0;
    const int r = fnSetSleepMode(dev, &p);
    if (r == 0) {
        appliedMode = want;
        SetStatus(want == Off ? "off" : (want == Boost ? "On + Boost" : "On"));
    } else {
        appliedMode = want;
        SetStatus("SetSleepMode failed (" + std::to_string(r) + ")");
    }
}

void Marker(ID3D12Device* dev, uint64_t id, MarkerType type) {
    if (!available.load() || !dev || !id) return;
    LatencyMarkerParams p{};
    p.version = uint32_t(sizeof(p) | (1u << 16));
    p.frameID = id;
    p.markerType = type;
    fnSetMarker(dev, &p);
}

void BeginFrame(ID3D12Device* dev) {
    ApplyModeIfNeeded(dev);
    if (!available.load() || mode.load() == Off || !dev) return;
    const uint64_t id = ++frameId;
    fnSleep(dev);
    ++sleepCalls;
    Marker(dev, id, SIMULATION_START);
}

// Pre-UpdateHID callback (game thread, before RE4 reads input).
void OnGameFrameStart() {
    lastHidTick = GetTickCount64();
    BeginFrame(device.load());
}

// Post-UpdateHID callback (game thread, right after RE4 reads input).
void OnInputRead() {
    if (mode.load() == Off) return;
    Marker(device.load(), frameId.load(), INPUT_SAMPLE);
}

// Pre-BeginRendering callback (game thread, end of sim / start of render submit).
void OnBeginRendering() {
    if (mode.load() == Off) return;
    ID3D12Device* dev = device.load();
    const uint64_t id = frameId.load();
    if (!dev || !id || id == lastRenderEndId.load()) return;
    lastRenderEndId = id;
    Marker(dev, id, SIMULATION_END);
    Marker(dev, id, RENDERSUBMIT_START);
    renderFrameId = id;
}

// Render thread Present callback. Also acts as fallback if UpdateHID hasn't run recently.
void OnPresent() {
    ID3D12Device* dev = device.load();
    ApplyModeIfNeeded(dev);
    if (!available.load() || mode.load() == Off || !dev) return;
    const uint64_t id = renderFrameId.load();
    if (id && id != lastPresentId.load()) {
        lastPresentId = id;
        Marker(dev, id, RENDERSUBMIT_END);
        Marker(dev, id, PRESENT_START);
        Marker(dev, id, PRESENT_END);
    }
    if (GetTickCount64() - lastHidTick.load() > 100) BeginFrame(dev);
}
}  // namespace reflex
