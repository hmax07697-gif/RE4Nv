// DLSS in place of FSR 2's accumulate pass. NGX calls go to whatever answers _nvngx.dll (OptiScaler).
// Passes, inputs and constants as documented by RE4DLSS (MIT).
#pragma once
#include <nvsdk_ngx_defs.h>
#include <nvsdk_ngx_params.h>

namespace dlss {
std::atomic<bool> enabled{false};
std::atomic<bool> forceReset{false};
std::atomic<UINT> lastRw{0}, lastRh{0}, lastOw{0}, lastOh{0};
thread_local bool inNgx = false;  // OptiScaler's own D3D12 calls must not change what is tracked

struct Inputs { ID3D12Resource *color = nullptr, *depth = nullptr, *motion = nullptr, *exposure = nullptr, *reactive = nullptr; };
std::unordered_map<void*, Inputs> inputs;  // command list -> this frame's inputs (bindings::mutex)

// ---- the constant buffer: GPU address -> buffer, and what was copied into it
struct Buffer { UINT64 size; ID3D12Resource* res; };
struct Copy { ID3D12Resource* src; UINT64 srcOffset, bytes; };
std::mutex bufferMutex;
std::map<UINT64, Buffer> buffers;
std::map<std::pair<ID3D12Resource*, UINT64>, Copy> copies;

using CommittedFn = HRESULT(STDMETHODCALLTYPE*)(void*, const D3D12_HEAP_PROPERTIES*, D3D12_HEAP_FLAGS, const D3D12_RESOURCE_DESC*, D3D12_RESOURCE_STATES, const D3D12_CLEAR_VALUE*, REFIID, void**);
using PlacedFn = HRESULT(STDMETHODCALLTYPE*)(void*, ID3D12Heap*, UINT64, const D3D12_RESOURCE_DESC*, D3D12_RESOURCE_STATES, const D3D12_CLEAR_VALUE*, REFIID, void**);
using CopyBufferFn = void(STDMETHODCALLTYPE*)(void*, ID3D12Resource*, UINT64, ID3D12Resource*, UINT64, UINT64);
CommittedFn oCommitted; PlacedFn oPlaced; CopyBufferFn oCopyBuffer;

void Track(const D3D12_RESOURCE_DESC* d, void** out) {
    if (!d || !out || !*out || d->Dimension != D3D12_RESOURCE_DIMENSION_BUFFER) return;
    auto* r = static_cast<ID3D12Resource*>(*out);
    const UINT64 va = r->GetGPUVirtualAddress();
    if (!va) return;
    std::lock_guard<std::mutex> lock(bufferMutex);
    auto it = buffers.lower_bound(va);
    if (it != buffers.begin() && std::prev(it)->first + std::prev(it)->second.size > va) --it;
    while (it != buffers.end() && it->first < va + d->Width) it = buffers.erase(it);  // freed buffers
    buffers[va] = {d->Width, r};
}
HRESULT STDMETHODCALLTYPE Committed(void* self, const D3D12_HEAP_PROPERTIES* h, D3D12_HEAP_FLAGS f, const D3D12_RESOURCE_DESC* d,
                                    D3D12_RESOURCE_STATES s, const D3D12_CLEAR_VALUE* c, REFIID id, void** out) {
    const HRESULT hr = oCommitted(self, h, f, d, s, c, id, out);
    if (hr == S_OK) Track(d, out);
    return hr;
}
HRESULT STDMETHODCALLTYPE Placed(void* self, ID3D12Heap* h, UINT64 at, const D3D12_RESOURCE_DESC* d,
                                 D3D12_RESOURCE_STATES s, const D3D12_CLEAR_VALUE* c, REFIID id, void** out) {
    const HRESULT hr = oPlaced(self, h, at, d, s, c, id, out);
    if (hr == S_OK) Track(d, out);
    return hr;
}
// The newer creation calls. Their descriptions start like D3D12_RESOURCE_DESC, which is all Track reads.
using Committed1Fn = HRESULT(STDMETHODCALLTYPE*)(void*, const void*, int, const D3D12_RESOURCE_DESC*, int, const void*, void*, REFIID, void**);
using Placed1Fn = HRESULT(STDMETHODCALLTYPE*)(void*, void*, UINT64, const D3D12_RESOURCE_DESC*, int, const void*, REFIID, void**);
using Committed3Fn = HRESULT(STDMETHODCALLTYPE*)(void*, const void*, int, const D3D12_RESOURCE_DESC*, int, const void*, void*, UINT, const void*, REFIID, void**);
using Placed2Fn = HRESULT(STDMETHODCALLTYPE*)(void*, void*, UINT64, const D3D12_RESOURCE_DESC*, int, const void*, UINT, const void*, REFIID, void**);
Committed1Fn oCommitted1, oCommitted2; Placed1Fn oPlaced1; Committed3Fn oCommitted3; Placed2Fn oPlaced2;

#define COMMITTED(Name, orig) \
HRESULT STDMETHODCALLTYPE Name(void* self, const void* h, int f, const D3D12_RESOURCE_DESC* d, int s, const void* c, void* p, REFIID id, void** out) { \
    const HRESULT hr = orig(self, h, f, d, s, c, p, id, out); \
    if (hr == S_OK) Track(d, out); \
    return hr; \
}
COMMITTED(Committed1, oCommitted1)
COMMITTED(Committed2, oCommitted2)
HRESULT STDMETHODCALLTYPE Placed1(void* self, void* h, UINT64 at, const D3D12_RESOURCE_DESC* d, int s, const void* c, REFIID id, void** out) {
    const HRESULT hr = oPlaced1(self, h, at, d, s, c, id, out);
    if (hr == S_OK) Track(d, out);
    return hr;
}
HRESULT STDMETHODCALLTYPE Committed3(void* self, const void* h, int f, const D3D12_RESOURCE_DESC* d, int s, const void* c, void* p,
                                     UINT n, const void* formats, REFIID id, void** out) {
    const HRESULT hr = oCommitted3(self, h, f, d, s, c, p, n, formats, id, out);
    if (hr == S_OK) Track(d, out);
    return hr;
}
HRESULT STDMETHODCALLTYPE Placed2(void* self, void* h, UINT64 at, const D3D12_RESOURCE_DESC* d, int s, const void* c, UINT n,
                                  const void* formats, REFIID id, void** out) {
    const HRESULT hr = oPlaced2(self, h, at, d, s, c, n, formats, id, out);
    if (hr == S_OK) Track(d, out);
    return hr;
}

void Copied(ID3D12Resource* dst, UINT64 dstAt, ID3D12Resource* src, UINT64 srcAt, UINT64 n) {
    std::lock_guard<std::mutex> lock(bufferMutex);
    // forget what this copy overwrites
    auto it = copies.lower_bound({dst, dstAt});
    if (it != copies.begin() && std::prev(it)->first.first == dst && std::prev(it)->first.second + std::prev(it)->second.bytes > dstAt) --it;
    while (it != copies.end() && it->first.first == dst && it->first.second < dstAt + n) it = copies.erase(it);
    copies[{dst, dstAt}] = {src, srcAt, n};
}
using CopyResourceFn = void(STDMETHODCALLTYPE*)(void*, ID3D12Resource*, ID3D12Resource*);
CopyResourceFn oCopyResource;
void STDMETHODCALLTYPE CopyResource(void* list, ID3D12Resource* dst, ID3D12Resource* src) {
    if (!inNgx) {
        const D3D12_RESOURCE_DESC d = dst->GetDesc();
        if (d.Dimension == D3D12_RESOURCE_DIMENSION_BUFFER) Copied(dst, 0, src, 0, d.Width);
    }
    oCopyResource(list, dst, src);
}
void STDMETHODCALLTYPE CopyBuffer(void* list, ID3D12Resource* dst, UINT64 dstAt, ID3D12Resource* src, UINT64 srcAt, UINT64 n) {
    if (!inNgx) Copied(dst, dstAt, src, srcAt, n);
    oCopyBuffer(list, dst, dstAt, src, srcAt, n);
}
bool MapRead(ID3D12Resource* r, UINT64 at, void* out, size_t n) {
    D3D12_HEAP_PROPERTIES heap{};
    D3D12_HEAP_FLAGS flags{};
    if (FAILED(r->GetHeapProperties(&heap, &flags)) || heap.Type == D3D12_HEAP_TYPE_DEFAULT) return false;
    const D3D12_RANGE read{SIZE_T(at), SIZE_T(at + n)}, none{0, 0};
    void* p = nullptr;
    if (FAILED(r->Map(0, &read, &p))) return false;
    memcpy(out, static_cast<uint8_t*>(p) + at, n);
    r->Unmap(0, &none);
    return true;
}
// true if read, otherwise false with the reason in why
bool ReadGpu(UINT64 va, void* out, size_t n, std::string& why) {
    std::lock_guard<std::mutex> lock(bufferMutex);
    auto b = buffers.upper_bound(va);
    char buf[160];
    if (b == buffers.begin()) {
        snprintf(buf, sizeof(buf), "buffer not seen (va=%llx, tracked=%zu, before first)", va, buffers.size());
        why = buf;
        return false;
    }
    --b;
    const UINT64 at = va - b->first;
    if (at + n > b->second.size) {
        snprintf(buf, sizeof(buf), "buffer not seen (va=%llx, tracked=%zu, prev=%llx+%llx)", va, buffers.size(), b->first, b->second.size);
        why = buf;
        return false;
    }
    if (MapRead(b->second.res, at, out, n)) return true;
    auto c = copies.upper_bound({b->second.res, at});  // default heap: read what was copied there
    if (c == copies.begin()) { why = "not CPU readable, and no copy into it seen"; return false; }
    --c;
    if (c->first.first != b->second.res || at + n > c->first.second + c->second.bytes) {
        why = "not CPU readable, and no copy into it seen";
        return false;
    }
    if (MapRead(c->second.src, c->second.srcOffset + at - c->first.second, out, n)) return true;
    why = "copy source not CPU readable";
    return false;
}

// ---- NGX
using InitFn = NVSDK_NGX_Result (*)(const char*, NVSDK_NGX_EngineType, const char*, const wchar_t*, ID3D12Device*, NVSDK_NGX_Version, const void*);
using ParamsFn = NVSDK_NGX_Result (*)(NVSDK_NGX_Parameter**);
using CreateFn = NVSDK_NGX_Result (*)(ID3D12GraphicsCommandList*, NVSDK_NGX_Feature, NVSDK_NGX_Parameter*, NVSDK_NGX_Handle**);
using EvalFn = NVSDK_NGX_Result (*)(ID3D12GraphicsCommandList*, const NVSDK_NGX_Handle*, NVSDK_NGX_Parameter*, void*);
CreateFn create; EvalFn evaluate; NVSDK_NGX_Parameter* params;
std::map<std::array<UINT, 5>, NVSDK_NGX_Handle*> features;  // one per size + exposure mode; kept, the GPU may still use them

void Say(const std::string& s) {  // only when it changes
    static std::string last;
    if (s != last) Log("DLSS: %s", (last = s).c_str());
}
bool Init(ID3D12GraphicsCommandList* list) {
    static int state = 0;  // 0 not tried, 1 ready, -1 failed
    if (state) return state > 0;
    state = -1;
    const HMODULE m = LoadLibraryW(L"_nvngx.dll");
    if (!m) { Say("_nvngx.dll not found"); return false; }
    const auto init = reinterpret_cast<InitFn>(GetProcAddress(m, "NVSDK_NGX_D3D12_Init_ProjectID"));
    const auto caps = reinterpret_cast<ParamsFn>(GetProcAddress(m, "NVSDK_NGX_D3D12_GetCapabilityParameters"));
    create = reinterpret_cast<CreateFn>(GetProcAddress(m, "NVSDK_NGX_D3D12_CreateFeature"));
    evaluate = reinterpret_cast<EvalFn>(GetProcAddress(m, "NVSDK_NGX_D3D12_EvaluateFeature"));
    ID3D12Device* dev = nullptr;
    if (!init || !caps || !create || !evaluate || FAILED(list->GetDevice(__uuidof(ID3D12Device), reinterpret_cast<void**>(&dev)))) return false;
    NVSDK_NGX_Result r = init("5b0c1d7e-9a42-4f6b-8c31-2e7d4a9f6b10", NVSDK_NGX_ENGINE_TYPE_CUSTOM, "1.0", g_dir.c_str(), dev, NVSDK_NGX_Version_API, nullptr);
    if (!NVSDK_NGX_FAILED(r)) r = caps(&params);
    dev->Release();
    if (NVSDK_NGX_FAILED(r) || !params) { Say("init failed, result " + std::to_string(unsigned(r))); return false; }
    state = 1;
    return true;
}

// cb is FSR 2's 144-byte constant buffer as 32-bit words.
bool Evaluate(ID3D12GraphicsCommandList* list, const Inputs& in, ID3D12Resource* out, const uint32_t* cb) {
    if (!Init(list)) return false;
    float f[36];
    memcpy(f, cb, sizeof(f));
    const UINT rw = cb[0], rh = cb[1], ow = cb[2], oh = cb[3];
    const D3D12_RESOURCE_DESC od = out->GetDesc();
    if (rw < 64 || rh < 64 || ow != od.Width || oh != od.Height) { Say("FSR 2 constants don't match the output"); return false; }

    // Leave secondary FSR 2 views (e.g. biosensor scope) to FSR 2 so the main DLSS history isn't thrashed.
    static UINT maxOutW = 0;
    if (ow > maxOutW) maxOutW = ow;
    if (maxOutW && ow * 2 <= maxOutW) return false;

    const bool useAutoExposure = !in.exposure;
    ID3D12Resource* reactive = nullptr;
    if (in.reactive) {
        const D3D12_RESOURCE_DESC rd = in.reactive->GetDesc();
        if (rd.Width == rw && rd.Height == rh) reactive = in.reactive;
    }
    const std::array<UINT, 5> key{rw, rh, ow, oh, UINT(useAutoExposure)};
    NVSDK_NGX_Handle*& handle = features[key];
    const bool fresh = !handle;
    if (fresh) {
        const float ratio = float(ow) / float(rw);
        const int quality = ratio < 1.1f ? NVSDK_NGX_PerfQuality_Value_DLAA : ratio < 1.6f ? NVSDK_NGX_PerfQuality_Value_MaxQuality :
                            ratio < 1.85f ? NVSDK_NGX_PerfQuality_Value_Balanced : ratio < 2.5f ? NVSDK_NGX_PerfQuality_Value_MaxPerf :
                            NVSDK_NGX_PerfQuality_Value_UltraPerformance;
        // RE4's pre-tonemap scene color is linear HDR even when the swapchain is SDR (RE4DLSS FINDINGS.md).
        const int flags = NVSDK_NGX_DLSS_Feature_Flags_IsHDR | NVSDK_NGX_DLSS_Feature_Flags_MVLowRes |
                          NVSDK_NGX_DLSS_Feature_Flags_DepthInverted |
                          (useAutoExposure ? NVSDK_NGX_DLSS_Feature_Flags_AutoExposure : 0);
        params->Set(NVSDK_NGX_Parameter_CreationNodeMask, 1u);
        params->Set(NVSDK_NGX_Parameter_VisibilityNodeMask, 1u);
        params->Set(NVSDK_NGX_Parameter_Width, rw);
        params->Set(NVSDK_NGX_Parameter_Height, rh);
        params->Set(NVSDK_NGX_Parameter_OutWidth, ow);
        params->Set(NVSDK_NGX_Parameter_OutHeight, oh);
        params->Set(NVSDK_NGX_Parameter_PerfQualityValue, quality);
        params->Set(NVSDK_NGX_Parameter_DLSS_Feature_Create_Flags, flags);
        const NVSDK_NGX_Result r = create(list, NVSDK_NGX_Feature_SuperSampling, params, &handle);
        if (NVSDK_NGX_FAILED(r) || !handle) {
            features.erase(key);
            Say("create failed, result " + std::to_string(unsigned(r)));
            return false;
        }
    }
    static uint32_t lastFrame = 0;
    const bool reset = fresh || forceReset.exchange(false) || cb[7] == 0 || cb[7] < lastFrame;  // FSR 2 restarts its frame count on cuts
    lastFrame = cb[7];
    params->Set(NVSDK_NGX_Parameter_Color, in.color);
    params->Set(NVSDK_NGX_Parameter_Depth, in.depth);
    params->Set(NVSDK_NGX_Parameter_MotionVectors, in.motion);
    params->Set(NVSDK_NGX_Parameter_Output, out);
    params->Set(NVSDK_NGX_Parameter_ExposureTexture, in.exposure);
    params->Set(NVSDK_NGX_Parameter_DLSS_Input_Bias_Current_Color_Mask, reactive);
    params->Set(NVSDK_NGX_Parameter_Jitter_Offset_X, f[10]);
    params->Set(NVSDK_NGX_Parameter_Jitter_Offset_Y, f[11]);
    params->Set(NVSDK_NGX_Parameter_MV_Scale_X, float(rw));  // the game's motion is in UV units
    params->Set(NVSDK_NGX_Parameter_MV_Scale_Y, float(rh));
    params->Set(NVSDK_NGX_Parameter_Reset, int(reset));
    params->Set(NVSDK_NGX_Parameter_DLSS_Render_Subrect_Dimensions_Width, rw);
    params->Set(NVSDK_NGX_Parameter_DLSS_Render_Subrect_Dimensions_Height, rh);
    params->Set(NVSDK_NGX_Parameter_DLSS_Pre_Exposure, f[28] > 0 ? f[28] : 1.0f);
    params->Set(NVSDK_NGX_Parameter_DLSS_Exposure_Scale, 1.0f);
    const float tanHalf = f[29];
    const float fovY = (tanHalf > 0.01f && tanHalf < 20.0f) ? 2.0f * std::atan(tanHalf) : 1.0f;
    params->Set("FSR.cameraFovAngleVertical", fovY);
    params->Set("FSR.viewSpaceToMetersFactor", 1.0f);
    const NVSDK_NGX_Result r = evaluate(list, handle, params, nullptr);
    if (NVSDK_NGX_FAILED(r)) { Say("evaluate failed, result " + std::to_string(unsigned(r))); return false; }
    lastRw = rw; lastRh = rh; lastOw = ow; lastOh = oh;
    D3D12_RESOURCE_BARRIER b{};
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
    b.UAV.pResource = out;
    list->ResourceBarrier(1, &b);
    Say("running " + std::to_string(rw) + "x" + std::to_string(rh) + " -> " + std::to_string(ow) + "x" + std::to_string(oh) +
        (useAutoExposure ? " (auto exp" : " (game exp") + (reactive ? ", reactive)" : ")"));
    return true;
}
}  // namespace dlss
