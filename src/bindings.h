// Which textures are bound to a compute dispatch: root signature -> table -> descriptor -> resource.
#pragma once
namespace bindings {
struct Range { UINT param, offset, count, reg; bool uav; };
struct List { void* root = nullptr; ID3D12DescriptorHeap* heap = nullptr; std::unordered_map<UINT, UINT64> tables, cbvs;
              std::vector<ID3D12DescriptorHeap*> heaps; };

std::mutex mutex;
std::unordered_map<void*, std::vector<Range>> roots;
struct B0 { bool table; UINT param, offset; };
std::unordered_map<void*, B0> b0;                 // root signature -> where b0 is bound
std::unordered_map<void*, std::string> layouts;   // root signature -> its parameters, for the log
std::unordered_map<SIZE_T, UINT64> cbvViews;      // CPU descriptor -> constant buffer address
std::unordered_map<SIZE_T, ID3D12Resource*> views;  // CPU descriptor -> resource
std::unordered_map<void*, List> lists;
UINT step = 0;

using RootFn = HRESULT(STDMETHODCALLTYPE*)(void*, UINT, const void*, SIZE_T, REFIID, void**);
using SrvFn = void(STDMETHODCALLTYPE*)(void*, ID3D12Resource*, const D3D12_SHADER_RESOURCE_VIEW_DESC*, D3D12_CPU_DESCRIPTOR_HANDLE);
using UavFn = void(STDMETHODCALLTYPE*)(void*, ID3D12Resource*, ID3D12Resource*, const D3D12_UNORDERED_ACCESS_VIEW_DESC*, D3D12_CPU_DESCRIPTOR_HANDLE);
using CopyFn = void(STDMETHODCALLTYPE*)(void*, UINT, const D3D12_CPU_DESCRIPTOR_HANDLE*, const UINT*, UINT, const D3D12_CPU_DESCRIPTOR_HANDLE*, const UINT*, D3D12_DESCRIPTOR_HEAP_TYPE);
using SimpleFn = void(STDMETHODCALLTYPE*)(void*, UINT, D3D12_CPU_DESCRIPTOR_HANDLE, D3D12_CPU_DESCRIPTOR_HANDLE, D3D12_DESCRIPTOR_HEAP_TYPE);
using SetRootFn = void(STDMETHODCALLTYPE*)(void*, ID3D12RootSignature*);
using SetTableFn = void(STDMETHODCALLTYPE*)(void*, UINT, D3D12_GPU_DESCRIPTOR_HANDLE);
using SetHeapsFn = void(STDMETHODCALLTYPE*)(void*, UINT, ID3D12DescriptorHeap* const*);
RootFn oRoot; SrvFn oSrv; UavFn oUav; CopyFn oCopy; SimpleFn oSimple; SetRootFn oSetRoot; SetTableFn oSetTable; SetHeapsFn oSetHeaps;

HRESULT STDMETHODCALLTYPE Root(void* self, UINT node, const void* blob, SIZE_T size, REFIID id, void** out) {
    const HRESULT hr = oRoot(self, node, blob, size, id, out);
    if (dlss::inNgx) return hr;
    if (self && !reflex::device.load(std::memory_order_relaxed))
        reflex::device.store(static_cast<ID3D12Device*>(self), std::memory_order_relaxed);
    static const auto make = reinterpret_cast<PFN_D3D12_CREATE_VERSIONED_ROOT_SIGNATURE_DESERIALIZER>(
        GetProcAddress(GetModuleHandleW(L"d3d12.dll"), "D3D12CreateVersionedRootSignatureDeserializer"));
    ID3D12VersionedRootSignatureDeserializer* des = nullptr;
    const D3D12_VERSIONED_ROOT_SIGNATURE_DESC* d = nullptr;
    if (FAILED(hr) || !out || !make || FAILED(make(blob, size, __uuidof(ID3D12VersionedRootSignatureDeserializer), reinterpret_cast<void**>(&des)))) return hr;
    if (SUCCEEDED(des->GetRootSignatureDescAtVersion(D3D_ROOT_SIGNATURE_VERSION_1_1, &d))) {
        std::vector<Range> ranges;
        std::string layout;
        B0 found{};
        bool has = false;
        for (UINT p = 0; p < d->Desc_1_1.NumParameters; ++p) {
            const auto& param = d->Desc_1_1.pParameters[p];
            layout += " " + std::to_string(p) + ":";
            if (param.ParameterType == D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS)
                layout += "constants(b" + std::to_string(param.Constants.ShaderRegister) + ",space" + std::to_string(param.Constants.RegisterSpace) + ")";
            else if (param.ParameterType != D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE) {
                layout += std::string(param.ParameterType == D3D12_ROOT_PARAMETER_TYPE_CBV ? "cbv" : "srv/uav") + "(" +
                          std::to_string(param.Descriptor.ShaderRegister) + ",space" + std::to_string(param.Descriptor.RegisterSpace) + ")";
                if (param.ParameterType == D3D12_ROOT_PARAMETER_TYPE_CBV && !param.Descriptor.ShaderRegister && !param.Descriptor.RegisterSpace)
                    found = {false, p, 0}, has = true;
            }
            if (param.ParameterType != D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE) continue;
            UINT next = 0;
            for (UINT i = 0; i < param.DescriptorTable.NumDescriptorRanges; ++i) {
                const auto& r = param.DescriptorTable.pDescriptorRanges[i];
                const UINT offset = r.OffsetInDescriptorsFromTableStart == D3D12_DESCRIPTOR_RANGE_OFFSET_APPEND ? next : r.OffsetInDescriptorsFromTableStart;
                next = offset + r.NumDescriptors;
                const bool uav = r.RangeType == D3D12_DESCRIPTOR_RANGE_TYPE_UAV;
                layout += std::string(r.RangeType == D3D12_DESCRIPTOR_RANGE_TYPE_CBV ? "[b" : uav ? "[u" : r.RangeType == D3D12_DESCRIPTOR_RANGE_TYPE_SRV ? "[t" : "[s") +
                          std::to_string(r.BaseShaderRegister) + ",space" + std::to_string(r.RegisterSpace) + "]";
                if (r.RangeType == D3D12_DESCRIPTOR_RANGE_TYPE_CBV && !r.BaseShaderRegister && !r.RegisterSpace && !has)
                    found = {true, p, offset}, has = true;
                if (!r.RegisterSpace && (uav || r.RangeType == D3D12_DESCRIPTOR_RANGE_TYPE_SRV))
                    ranges.push_back({p, offset, r.NumDescriptors, r.BaseShaderRegister, uav});
            }
        }
        std::lock_guard<std::mutex> lock(mutex);
        roots[*out] = std::move(ranges);
        layouts[*out] = std::move(layout);
        if (has) b0[*out] = found;
        else b0.erase(*out);
    }
    des->Release();
    return hr;
}
void STDMETHODCALLTYPE Srv(void* self, ID3D12Resource* r, const D3D12_SHADER_RESOURCE_VIEW_DESC* d, D3D12_CPU_DESCRIPTOR_HANDLE h) {
    if (!dlss::inNgx) { std::lock_guard<std::mutex> lock(mutex); views[h.ptr] = r; cbvViews.erase(h.ptr); }
    oSrv(self, r, d, h);
}
void STDMETHODCALLTYPE Uav(void* self, ID3D12Resource* r, ID3D12Resource* counter, const D3D12_UNORDERED_ACCESS_VIEW_DESC* d, D3D12_CPU_DESCRIPTOR_HANDLE h) {
    if (!dlss::inNgx) { std::lock_guard<std::mutex> lock(mutex); views[h.ptr] = r; cbvViews.erase(h.ptr); }
    oUav(self, r, counter, d, h);
}
using CbvFn = void(STDMETHODCALLTYPE*)(void*, const D3D12_CONSTANT_BUFFER_VIEW_DESC*, D3D12_CPU_DESCRIPTOR_HANDLE);
CbvFn oCbv;
void STDMETHODCALLTYPE Cbv(void* self, const D3D12_CONSTANT_BUFFER_VIEW_DESC* d, D3D12_CPU_DESCRIPTOR_HANDLE h) {
    if (!dlss::inNgx) {
        std::lock_guard<std::mutex> lock(mutex);
        views.erase(h.ptr);
        if (d && d->BufferLocation) cbvViews[h.ptr] = d->BufferLocation;
        else cbvViews.erase(h.ptr);
    }
    oCbv(self, d, h);
}
void CopyOne(SIZE_T dst, SIZE_T src) {  // mutex held
    const auto s = views.find(src);
    if (s != views.end()) { ID3D12Resource* r = s->second; views[dst] = r; }
    else views.erase(dst);
    const auto c = cbvViews.find(src);
    if (c != cbvViews.end()) { const UINT64 va = c->second; cbvViews[dst] = va; }
    else cbvViews.erase(dst);
}
void STDMETHODCALLTYPE Simple(void* self, UINT n, D3D12_CPU_DESCRIPTOR_HANDLE dst, D3D12_CPU_DESCRIPTOR_HANDLE src, D3D12_DESCRIPTOR_HEAP_TYPE type) {
    if (!dlss::inNgx && type == D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV) {
        std::lock_guard<std::mutex> lock(mutex);
        for (UINT i = 0; i < n; ++i) CopyOne(dst.ptr + SIZE_T(i) * step, src.ptr + SIZE_T(i) * step);
    }
    oSimple(self, n, dst, src, type);
}
void STDMETHODCALLTYPE Copy(void* self, UINT nd, const D3D12_CPU_DESCRIPTOR_HANDLE* ds, const UINT* dn, UINT ns,
                            const D3D12_CPU_DESCRIPTOR_HANDLE* ss, const UINT* sn, D3D12_DESCRIPTOR_HEAP_TYPE type) {
    if (!dlss::inNgx && type == D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV) {
        std::lock_guard<std::mutex> lock(mutex);
        for (UINT d = 0, s = 0, i = 0, j = 0; d < nd && s < ns;) {
            CopyOne(ds[d].ptr + SIZE_T(i) * step, ss[s].ptr + SIZE_T(j) * step);
            if (++i >= (dn ? dn[d] : 1)) ++d, i = 0;
            if (++j >= (sn ? sn[s] : 1)) ++s, j = 0;
        }
    }
    oCopy(self, nd, ds, dn, ns, ss, sn, type);
}
void STDMETHODCALLTYPE SetRoot(void* list, ID3D12RootSignature* root) {
    if (!dlss::inNgx) { std::lock_guard<std::mutex> lock(mutex); List& l = lists[list]; if (l.root != root) l.tables.clear(), l.cbvs.clear(); l.root = root; }
    oSetRoot(list, root);
}
void STDMETHODCALLTYPE SetTable(void* list, UINT param, D3D12_GPU_DESCRIPTOR_HANDLE h) {
    if (!dlss::inNgx) { std::lock_guard<std::mutex> lock(mutex); lists[list].tables[param] = h.ptr; }
    oSetTable(list, param, h);
}
void STDMETHODCALLTYPE SetHeaps(void* list, UINT n, ID3D12DescriptorHeap* const* heaps) {
    if (!dlss::inNgx) {
        std::lock_guard<std::mutex> lock(mutex);
        List& l = lists[list];
        l.heaps.assign(heaps, heaps + n);
        for (UINT i = 0; i < n; ++i)
            if (heaps[i] && heaps[i]->GetDesc().Type == D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV)
                l.heap = heaps[i];
    }
    oSetHeaps(list, n, heaps);
}

using SetCbvFn = void(STDMETHODCALLTYPE*)(void*, UINT, D3D12_GPU_VIRTUAL_ADDRESS);
SetCbvFn oSetCbv;
void STDMETHODCALLTYPE SetCbv(void* list, UINT param, D3D12_GPU_VIRTUAL_ADDRESS va) {
    if (!dlss::inNgx) { std::lock_guard<std::mutex> lock(mutex); lists[list].cbvs[param] = va; }
    oSetCbv(list, param, va);
}

// The resource at t<reg> or u<reg> of what is bound now. mutex held.
ID3D12Resource* Find(const List& l, bool uav, UINT reg) {
    const auto root = roots.find(l.root);
    if (!l.heap || root == roots.end()) return nullptr;
    for (const Range& r : root->second) {
        const auto table = l.tables.find(r.param);
        if (r.uav != uav || reg < r.reg || reg - r.reg >= r.count || table == l.tables.end()) continue;
        const UINT64 gpu = l.heap->GetGPUDescriptorHandleForHeapStart().ptr;
        const SIZE_T cpu = l.heap->GetCPUDescriptorHandleForHeapStart().ptr;
        const auto view = views.find(cpu + SIZE_T(table->second - gpu) + SIZE_T(r.offset + reg - r.reg) * step);
        return view == views.end() ? nullptr : view->second;
    }
    return nullptr;
}

// GPU address of the constant buffer at b0; 0 with the reason in why. mutex held.
UINT64 FindB0(List& l, std::string& why) {
    const auto at = b0.find(l.root);
    if (at == b0.end()) why = "no CBV b0 in the root signature:" + layouts[l.root];
    else if (!at->second.table) {
        if (l.cbvs[at->second.param]) return l.cbvs[at->second.param];
        why = "root CBV b0 not seen being set:" + layouts[l.root];
    } else {
        const auto table = l.tables.find(at->second.param);
        if (l.heap && table != l.tables.end()) {
            const SIZE_T cpu = l.heap->GetCPUDescriptorHandleForHeapStart().ptr +
                               SIZE_T(table->second - l.heap->GetGPUDescriptorHandleForHeapStart().ptr) + SIZE_T(at->second.offset) * step;
            const auto view = cbvViews.find(cpu);
            if (view != cbvViews.end()) return view->second;
        }
        why = "table CBV b0 not seen being created:" + layouts[l.root];
    }
    return 0;
}
}  // namespace bindings
