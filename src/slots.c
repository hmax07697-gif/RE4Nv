/* Vtable slots taken from the SDK's C declarations, so none is counted by hand. */
#define COBJMACROS
#include <d3d12.h>
#include <stddef.h>
#define SLOT(T, m) (int)(offsetof(T##Vtbl, m) / sizeof(void*))
const int kSlots[] = {
    SLOT(ID3D12Device, CreateComputePipelineState),
    SLOT(ID3D12Device2, CreatePipelineState),
    SLOT(ID3D12PipelineLibrary, LoadComputePipeline),
    SLOT(ID3D12PipelineLibrary1, LoadPipeline),
    SLOT(ID3D12GraphicsCommandList, SetPipelineState),
    SLOT(ID3D12GraphicsCommandList, Dispatch),
    SLOT(ID3D12Device, CreateRootSignature),                        /* 6 */
    SLOT(ID3D12Device, CreateShaderResourceView),
    SLOT(ID3D12Device, CreateUnorderedAccessView),
    SLOT(ID3D12Device, CopyDescriptors),
    SLOT(ID3D12Device, CopyDescriptorsSimple),                      /* 10 */
    SLOT(ID3D12GraphicsCommandList, SetComputeRootSignature),
    SLOT(ID3D12GraphicsCommandList, SetComputeRootDescriptorTable),
    SLOT(ID3D12GraphicsCommandList, SetDescriptorHeaps),            /* 13 */
    SLOT(ID3D12GraphicsCommandList, SetComputeRootConstantBufferView),
    SLOT(ID3D12Device, CreateCommittedResource),                    /* 15 */
    SLOT(ID3D12Device, CreatePlacedResource),
    SLOT(ID3D12GraphicsCommandList, CopyBufferRegion),              /* 17 */
    SLOT(ID3D12GraphicsCommandList, CopyResource),                  /* 18 */
    SLOT(ID3D12Device4, CreateCommittedResource1),                  /* 19 */
    SLOT(ID3D12Device8, CreateCommittedResource2),
    SLOT(ID3D12Device8, CreatePlacedResource1),
    SLOT(ID3D12Device10, CreateCommittedResource3),                 /* 22 */
    SLOT(ID3D12Device10, CreatePlacedResource2),
    SLOT(ID3D12Device, CreateConstantBufferView),                   /* 24 */
};
