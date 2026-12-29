// Minimal REFramework plugin: DLSS upscaling in place of FSR 2, internal resolution scale, and NVIDIA Reflex.
// Shader IDs, passes, and inputs as documented by RE4DLSS (MIT).
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <d3d12.h>
#include <dxgi.h>
#include <MinHook.h>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

extern "C" const int kSlots[];

namespace {
std::mutex g_mutex;
std::wstring g_dir;
std::unordered_map<void*, uint32_t> g_pso;      // compute PSO -> shader id
std::unordered_map<void*, void*> g_current;     // command list -> PSO

void InitDir() {
    static std::once_flag once;
    std::call_once(once, [] {
        wchar_t exe[MAX_PATH]{};
        GetModuleFileNameW(nullptr, exe, MAX_PATH);
        g_dir = exe;
        g_dir.resize(g_dir.find_last_of(L'\\') + 1);
    });
}

void Log(const char* fmt, ...) {
    InitDir();
    static std::mutex m;
    std::lock_guard<std::mutex> lock(m);
    static FILE* f = _wfopen((g_dir + L"RE4Nv.log").c_str(), L"w");
    if (!f) return;
    va_list a;
    va_start(a, fmt);
    vfprintf(f, fmt, a);
    va_end(a);
    fputc('\n', f);
    fflush(f);
}

}  // namespace
#include "dlss.h"
#include "reflex.h"
#include "res.h"
#include "bindings.h"
#include "ui.h"
namespace {
void Remember(void* pso, const void* code, size_t size) {
    if (!pso || !code || !size) return;
    const uint8_t* p = static_cast<const uint8_t*>(code);
    uint32_t id = 2166136261u;
    for (size_t i = 0; i < size; ++i) id = (id ^ p[i]) * 16777619u;
    std::lock_guard<std::mutex> lock(g_mutex);
    g_pso[pso] = id;
    if (id == 0x226d3330 || id == 0xfda0b956 || id == 0x1cfde08a) {
        static uint32_t logged = 0;
        const uint32_t bit = id == 0x226d3330 ? 1u : id == 0xfda0b956 ? 2u : 4u;
        if (!(logged & bit)) {
            logged |= bit;
            Log("FSR 2 shader %08x created (%zu bytes)", id, size);
        }
    }
}

// A pipeline stream holds pointer-aligned {type, data}. Find the compute shader by its DXBC header.
bool FindCs(const D3D12_PIPELINE_STATE_STREAM_DESC* d, D3D12_SHADER_BYTECODE& out) {
    const uint8_t* p = static_cast<const uint8_t*>(d->pPipelineStateSubobjectStream);
    for (size_t at = 0; at + 8 + sizeof(out) <= d->SizeInBytes; at += sizeof(void*)) {
        if (*reinterpret_cast<const uint32_t*>(p + at) != D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_CS) continue;
        memcpy(&out, p + at + 8, sizeof(out));
        if (out.BytecodeLength < 32 || !out.pShaderBytecode) continue;
#ifdef _MSC_VER
        __try {
#endif
            const uint8_t* c = static_cast<const uint8_t*>(out.pShaderBytecode);
            if (!memcmp(c, "DXBC", 4) && *reinterpret_cast<const uint32_t*>(c + 24) == out.BytecodeLength) return true;
#ifdef _MSC_VER
        } __except (EXCEPTION_EXECUTE_HANDLER) {}
#endif
    }
    return false;
}

using CreateCsFn = HRESULT(STDMETHODCALLTYPE*)(void*, const D3D12_COMPUTE_PIPELINE_STATE_DESC*, REFIID, void**);
using CreatePsoFn = HRESULT(STDMETHODCALLTYPE*)(void*, const D3D12_PIPELINE_STATE_STREAM_DESC*, REFIID, void**);
using LoadCsFn = HRESULT(STDMETHODCALLTYPE*)(void*, LPCWSTR, const D3D12_COMPUTE_PIPELINE_STATE_DESC*, REFIID, void**);
using LoadPsoFn = HRESULT(STDMETHODCALLTYPE*)(void*, LPCWSTR, const D3D12_PIPELINE_STATE_STREAM_DESC*, REFIID, void**);
using SetPsoFn = void(STDMETHODCALLTYPE*)(void*, void*);
using DispatchFn = void(STDMETHODCALLTYPE*)(void*, UINT, UINT, UINT);
CreateCsFn oCreateCs;
CreatePsoFn oCreatePso;
LoadCsFn oLoadCs;
LoadPsoFn oLoadPso;
SetPsoFn oSetPso;
DispatchFn oDispatch;

HRESULT STDMETHODCALLTYPE CreateCs(void* self, const D3D12_COMPUTE_PIPELINE_STATE_DESC* d, REFIID id, void** out) {
    const HRESULT hr = oCreateCs(self, d, id, out);
    if (SUCCEEDED(hr) && d && out) Remember(*out, d->CS.pShaderBytecode, d->CS.BytecodeLength);
    return hr;
}
HRESULT STDMETHODCALLTYPE CreatePso(void* self, const D3D12_PIPELINE_STATE_STREAM_DESC* d, REFIID id, void** out) {
    const HRESULT hr = oCreatePso(self, d, id, out);
    D3D12_SHADER_BYTECODE cs{};
    if (SUCCEEDED(hr) && d && out && FindCs(d, cs)) Remember(*out, cs.pShaderBytecode, cs.BytecodeLength);
    return hr;
}
HRESULT STDMETHODCALLTYPE LoadCs(void* self, LPCWSTR n, const D3D12_COMPUTE_PIPELINE_STATE_DESC* d, REFIID id, void** out) {
    const HRESULT hr = oLoadCs(self, n, d, id, out);
    if (SUCCEEDED(hr) && d && out) Remember(*out, d->CS.pShaderBytecode, d->CS.BytecodeLength);
    return hr;
}
HRESULT STDMETHODCALLTYPE LoadPso(void* self, LPCWSTR n, const D3D12_PIPELINE_STATE_STREAM_DESC* d, REFIID id, void** out) {
    const HRESULT hr = oLoadPso(self, n, d, id, out);
    D3D12_SHADER_BYTECODE cs{};
    if (SUCCEEDED(hr) && d && out && FindCs(d, cs)) Remember(*out, cs.pShaderBytecode, cs.BytecodeLength);
    return hr;
}
void STDMETHODCALLTYPE SetPso(void* list, void* pso) {
    if (!dlss::inNgx) {
        std::lock_guard<std::mutex> lock(g_mutex);
        g_current[list] = pso;
    }
    oSetPso(list, pso);
}
// Notes the DLSS inputs as the FSR 2 passes run; true if DLSS took the accumulate pass's place.
bool Upscale(void* list, uint32_t id, void* pso) {
    const bool accumulate = id == 0xfda0b956 || id == 0x226d3330;
    if (!accumulate && id != 0x1e379886 && id != 0xd2efdab0 && id != 0x5469503e && id != 0x26f116ba) return false;
    bindings::List state;
    dlss::Inputs in;
    ID3D12Resource* out = nullptr;
    UINT64 cbv = 0;
    std::string noCbv;
    {
        std::lock_guard<std::mutex> lock(bindings::mutex);
        state = bindings::lists[list];
        dlss::Inputs& seen = dlss::inputs[list];
        if (id == 0x1e379886) {
            seen = {};
            seen.reactive = bindings::Find(state, true, 0);
        }
        if (id == 0xd2efdab0) seen.depth = bindings::Find(state, true, 0);
        if (id == 0x5469503e) seen.motion = bindings::Find(state, true, 0);
        if (id == 0x26f116ba) seen.color = bindings::Find(state, false, 0);
        if (!accumulate) return false;
        in = seen;
        seen = {};
        // without sharpening, accumulate writes the final image to u2; with it, RCAS reads u0
        out = bindings::Find(state, true, id == 0xfda0b956 ? 2 : 0);
        // FSR 2's exposure (t0 of accumulate: 1x1 rg32f), matching RE4DLSS
        ID3D12Resource* exp = bindings::Find(state, false, 0);
        if (exp) {
            const D3D12_RESOURCE_DESC ed = exp->GetDesc();
            if (ed.Width == 1 && ed.Height == 1) in.exposure = exp;
        }
        cbv = bindings::FindB0(state, noCbv);
    }
    if (!dlss::enabled) return false;
    uint32_t cb[36];
    if (!in.color || !in.depth || !in.motion || !out) { dlss::Say("inputs not found, FSR 2 kept"); return false; }
    std::string why;
    if (!cbv) { dlss::Say("constants not readable (" + noCbv + "), FSR 2 kept"); return false; }
    if (!dlss::ReadGpu(cbv, cb, sizeof(cb), why)) { dlss::Say("constants not readable (" + why + "), FSR 2 kept"); return false; }
    auto* cl = static_cast<ID3D12GraphicsCommandList*>(list);
    dlss::inNgx = true;
    const bool done = dlss::Evaluate(cl, in, out, cb);
    // put the game's state back
    if (!state.heaps.empty()) cl->SetDescriptorHeaps(UINT(state.heaps.size()), state.heaps.data());
    if (state.root) cl->SetComputeRootSignature(static_cast<ID3D12RootSignature*>(state.root));
    for (const auto& t : state.tables) cl->SetComputeRootDescriptorTable(t.first, D3D12_GPU_DESCRIPTOR_HANDLE{t.second});
    for (const auto& c : state.cbvs) cl->SetComputeRootConstantBufferView(c.first, c.second);
    if (pso) cl->SetPipelineState(static_cast<ID3D12PipelineState*>(pso));
    dlss::inNgx = false;
    return done;
}

void STDMETHODCALLTYPE Dispatch(void* list, UINT x, UINT y, UINT z) {
    if (!dlss::inNgx) {
        uint32_t id = 0;
        void* pso = nullptr;
        {
            std::lock_guard<std::mutex> lock(g_mutex);
            const auto c = g_current.find(list);
            if (c != g_current.end()) pso = c->second;
            const auto s = g_pso.find(pso);
            if (s != g_pso.end()) id = s->second;
        }
        if (id && Upscale(list, id, pso)) return;
    }
    oDispatch(list, x, y, z);
}

template <class T>
void Hook(void* obj, int slot, T hook, T& orig) {
    void* target = (*static_cast<void***>(obj))[kSlots[slot]];
    const MH_STATUS s = MH_CreateHook(target, reinterpret_cast<void*>(hook), reinterpret_cast<void**>(&orig));
    if (s != MH_OK) Log("hook %d failed: %s", slot, MH_StatusToString(s));
}

void LogAdapter() {
    using Fn = HRESULT(WINAPI*)(REFIID, void**);
    const HMODULE dxgi = LoadLibraryW(L"dxgi.dll");
    wchar_t path[MAX_PATH]{};
    GetModuleFileNameW(dxgi, path, MAX_PATH);
    Log("dxgi.dll: %ls", path);
    const auto make = reinterpret_cast<Fn>(GetProcAddress(dxgi, "CreateDXGIFactory1"));
    IDXGIFactory1* f = nullptr;
    IDXGIAdapter1* a = nullptr;
    if (make && SUCCEEDED(make(__uuidof(IDXGIFactory1), reinterpret_cast<void**>(&f))) && SUCCEEDED(f->EnumAdapters1(0, &a))) {
        DXGI_ADAPTER_DESC1 d{};
        a->GetDesc1(&d);
        Log("adapter 0 as this plugin sees it: %ls (vendor %04x)", d.Description, d.VendorId);
        a->Release();
    }
    if (f) f->Release();
}

void Install() {
    const HMODULE d3d12 = LoadLibraryW(L"d3d12.dll");
    const auto create = reinterpret_cast<PFN_D3D12_CREATE_DEVICE>(GetProcAddress(d3d12, "D3D12CreateDevice"));
    ID3D12Device* dev = nullptr;
    if (!create || FAILED(create(nullptr, D3D_FEATURE_LEVEL_11_0, __uuidof(ID3D12Device), reinterpret_cast<void**>(&dev)))) {
        Log("no D3D12 device");
        return;
    }
    MH_Initialize();
    // Hook buffer creation first so we don't miss RE4's initial constant buffer allocation.
    Hook(dev, 15, &dlss::Committed, dlss::oCommitted);
    Hook(dev, 16, &dlss::Placed, dlss::oPlaced);
    ID3D12Device4* dev4 = nullptr;
    if (SUCCEEDED(dev->QueryInterface(__uuidof(ID3D12Device4), reinterpret_cast<void**>(&dev4)))) {
        Hook(dev4, 19, &dlss::Committed1, dlss::oCommitted1);
        dev4->Release();
    }
    ID3D12Device8* dev8 = nullptr;
    if (SUCCEEDED(dev->QueryInterface(__uuidof(ID3D12Device8), reinterpret_cast<void**>(&dev8)))) {
        Hook(dev8, 20, &dlss::Committed2, dlss::oCommitted2);
        Hook(dev8, 21, &dlss::Placed1, dlss::oPlaced1);
        dev8->Release();
    }
    ID3D12Device10* dev10 = nullptr;
    if (SUCCEEDED(dev->QueryInterface(__uuidof(ID3D12Device10), reinterpret_cast<void**>(&dev10)))) {
        Hook(dev10, 22, &dlss::Committed3, dlss::oCommitted3);
        Hook(dev10, 23, &dlss::Placed2, dlss::oPlaced2);
        dev10->Release();
    }
    bindings::step = dev->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    Hook(dev, 6, &bindings::Root, bindings::oRoot);
    Hook(dev, 7, &bindings::Srv, bindings::oSrv);
    Hook(dev, 8, &bindings::Uav, bindings::oUav);
    Hook(dev, 9, &bindings::Copy, bindings::oCopy);
    Hook(dev, 10, &bindings::Simple, bindings::oSimple);
    Hook(dev, 24, &bindings::Cbv, bindings::oCbv);
    Hook(dev, 0, &CreateCs, oCreateCs);
    ID3D12Device2* dev2 = nullptr;
    if (SUCCEEDED(dev->QueryInterface(__uuidof(ID3D12Device2), reinterpret_cast<void**>(&dev2)))) {
        Hook(dev2, 1, &CreatePso, oCreatePso);
        ID3D12PipelineLibrary1* lib = nullptr;
        if (SUCCEEDED(dev2->CreatePipelineLibrary(nullptr, 0, __uuidof(ID3D12PipelineLibrary1), reinterpret_cast<void**>(&lib)))) {
            Hook(lib, 2, &LoadCs, oLoadCs);
            Hook(lib, 3, &LoadPso, oLoadPso);
            lib->Release();
        }
        dev2->Release();
    }
    ID3D12CommandAllocator* alloc = nullptr;
    ID3D12GraphicsCommandList* list = nullptr;
    if (SUCCEEDED(dev->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, __uuidof(ID3D12CommandAllocator), reinterpret_cast<void**>(&alloc))) &&
        SUCCEEDED(dev->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, alloc, nullptr, __uuidof(ID3D12GraphicsCommandList), reinterpret_cast<void**>(&list)))) {
        Hook(list, 4, &SetPso, oSetPso);
        Hook(list, 5, &Dispatch, oDispatch);
        Hook(list, 11, &bindings::SetRoot, bindings::oSetRoot);
        Hook(list, 12, &bindings::SetTable, bindings::oSetTable);
        Hook(list, 13, &bindings::SetHeaps, bindings::oSetHeaps);
        Hook(list, 14, &bindings::SetCbv, bindings::oSetCbv);
        Hook(list, 17, &dlss::CopyBuffer, dlss::oCopyBuffer);
        Hook(list, 18, &dlss::CopyResource, dlss::oCopyResource);
        list->Release();
    }
    if (alloc) alloc->Release();
    const MH_STATUS en = MH_EnableHook(MH_ALL_HOOKS);
    if (en != MH_OK) Log("enable hooks failed: %s", MH_StatusToString(en));
    dev->Release();
    Log("hooks installed. F9 switches DLSS on and off.");
}

std::wstring ConfigPath() { return g_dir + L"RE4Nv.ini"; }

void LoadConfig() {
    const std::wstring p = ConfigPath();
    dlss::enabled = GetPrivateProfileIntW(L"RE4Nv", L"DLSS", 0, p.c_str()) != 0;
    const int r = GetPrivateProfileIntW(L"RE4Nv", L"Reflex", 0, p.c_str());
    reflex::mode = (r >= 0 && r <= 2) ? r : 0;
    const int q = static_cast<int>(GetPrivateProfileIntW(L"RE4Nv", L"Quality", UINT(-1), p.c_str()));
    res::wanted = (q >= -1 && q <= 4) ? q : -1;
}

void SaveConfig() {
    if (g_dir.empty()) return;
    const std::wstring p = ConfigPath();
    WritePrivateProfileStringW(L"RE4Nv", L"DLSS", dlss::enabled.load() ? L"1" : L"0", p.c_str());
    wchar_t buf[16];
    swprintf(buf, 16, L"%d", reflex::mode.load());
    WritePrivateProfileStringW(L"RE4Nv", L"Reflex", buf, p.c_str());
    swprintf(buf, 16, L"%d", res::wanted.load());
    WritePrivateProfileStringW(L"RE4Nv", L"Quality", buf, p.c_str());
}

DWORD WINAPI Main(void*) {
    InitDir();
    LoadConfig();
    Log("RE4Nv 1.0 (config: DLSS=%d, Reflex=%s, Quality=%s)",
        int(dlss::enabled.load()), reflex::ModeName(reflex::mode.load()), res::Name(res::wanted.load()));
    Install();
    LogAdapter();
    for (bool was9 = false;; Sleep(20)) {
        const bool f9 = (GetAsyncKeyState(VK_F9) & 0x8000) != 0;
        if (f9 && !was9) {
            const bool on = !dlss::enabled;
            if (on) dlss::forceReset = true;
            dlss::enabled = on;
            SaveConfig();
            Log("F9: DLSS %s", on ? "on" : "off");
        }
        was9 = f9;
    }
}
}  // namespace

struct PluginVersion { int major, minor, patch; const char* game_name; };
using EntryCb = void (*)();
using OnEntryFn = bool (*)(const char*, EntryCb);
using LogFn = void (*)(const char*, ...);
struct PluginFunctions {
    void* on_lua_state_created;
    void* on_lua_state_destroyed;
    bool (*on_present)(EntryCb);
    OnEntryFn on_pre_application_entry;
    OnEntryFn on_post_application_entry;
    void* lock_lua;
    void* unlock_lua;
    bool (*on_device_reset)(EntryCb);
    void* on_message;
    LogFn log_error;
    LogFn log_warn;
    LogFn log_info;
    void* is_drawing_ui;
    void* create_script_state;
    void* delete_script_state;
    bool (*on_imgui_frame)(void (*)(void*));
    bool (*on_imgui_draw_ui)(void (*)(void*));
};
struct InitializeParam {
    void* reframework_module;
    const PluginVersion* version;
    const PluginFunctions* functions;
    const void* renderer_data;
    const void* sdk;
};

namespace {
void* g_refw = nullptr;
void OnDrawUi(void*) { ui::Draw(g_refw, &SaveConfig); }
void OnBeginRendering() {
    res::Hold();
    reflex::OnBeginRendering();
}
}  // namespace

extern "C" __declspec(dllexport) void reframework_plugin_required_version(PluginVersion* v) { v->major = 1, v->minor = 0, v->patch = 0; }
extern "C" __declspec(dllexport) bool reframework_plugin_initialize(const InitializeParam* param) {
    if (!param || !param->functions) return false;
    g_refw = param->reframework_module;
    res::Init(param->sdk);
    const bool pre = param->functions->on_pre_application_entry &&
                     param->functions->on_pre_application_entry("UpdateHID", &reflex::OnGameFrameStart);
    const bool post = param->functions->on_post_application_entry &&
                      param->functions->on_post_application_entry("UpdateHID", &reflex::OnInputRead);
    const bool renderPre = param->functions->on_pre_application_entry &&
                           param->functions->on_pre_application_entry("BeginRendering", &OnBeginRendering);
    const bool present = param->functions->on_present && param->functions->on_present(&reflex::OnPresent);
    bool uiOk = false;
    if (param->version && param->version->major == 1 && param->version->minor >= 10 && param->functions->on_imgui_draw_ui)
        uiOk = param->functions->on_imgui_draw_ui(&OnDrawUi);
    if (param->functions->log_info)
        param->functions->log_info("[RE4Nv] UpdateHID pre=%d post=%d BeginRendering=%d present=%d menu=%d (API %d.%d)",
                                   int(pre), int(post), int(renderPre), int(present), int(uiOk),
                                   param->version ? param->version->major : 0, param->version ? param->version->minor : 0);
    Log("REFramework: UpdateHID pre=%d post=%d BeginRendering=%d present=%d menu=%d (API %d.%d)",
        int(pre), int(post), int(renderPre), int(present), int(uiOk),
        param->version ? param->version->major : 0, param->version ? param->version->minor : 0);
    return true;
}

BOOL WINAPI DllMain(HINSTANCE h, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(h);
        if (HANDLE t = CreateThread(nullptr, 0, Main, nullptr, 0, nullptr)) CloseHandle(t);
    }
    return TRUE;
}
