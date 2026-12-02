// SPDX-License-Identifier: GPL-3.0-or-later
// Original standalone D3D12 execution fixture; no game code or assets.
#include "heap-arena.hpp"
#include <windows.h>
#include <d3d12.h>
#include <dxgi1_6.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <array>
#include <chrono>
#include <cstring>
#include <iostream>
#include <string_view>
using Microsoft::WRL::ComPtr;
using namespace frontier;
using namespace frontier::native;
constexpr unsigned rounds = 36, side = 128, words = side*side;
constexpr UINT pitch = side*4;
static_assert(pitch % D3D12_TEXTURE_DATA_PITCH_ALIGNMENT == 0);
constexpr uint64_t bytes = uint64_t(words) * 4;
constexpr uint32_t mask = 0x53a17b9d;
D3D12_RESOURCE_DESC buffer_desc(D3D12_RESOURCE_FLAGS flags) {
    D3D12_RESOURCE_DESC desc{};
    desc.Dimension=D3D12_RESOURCE_DIMENSION_BUFFER;
    desc.Width=bytes; desc.Height=1; desc.DepthOrArraySize=1; desc.MipLevels=1;
    desc.SampleDesc.Count=1; desc.Layout=D3D12_TEXTURE_LAYOUT_ROW_MAJOR; desc.Flags=flags;
    return desc;
}
D3D12_RESOURCE_DESC target_desc() {
    D3D12_RESOURCE_DESC desc{};
    desc.Dimension=D3D12_RESOURCE_DIMENSION_TEXTURE2D; desc.Width=side; desc.Height=side;
    desc.DepthOrArraySize=1; desc.MipLevels=1; desc.Format=DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.SampleDesc.Count=1; desc.Layout=D3D12_TEXTURE_LAYOUT_UNKNOWN;
    desc.Flags=D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
    return desc;
}
ComPtr<ID3D12Resource> resource(ID3D12Device* device,D3D12_HEAP_TYPE type,
    const D3D12_RESOURCE_DESC& desc,D3D12_RESOURCE_STATES initial,HeapArena* arena) {
    if(arena) {
        auto result=arena->make(desc,initial);
        if(!result) {std::cerr<<"Arena exhausted\n";std::exit(1);}
        return result;
    }
    D3D12_HEAP_PROPERTIES heap{};
    heap.Type=type; heap.CreationNodeMask=1; heap.VisibleNodeMask=1;
    ComPtr<ID3D12Resource> result;
    check(device->CreateCommittedResource(&heap,D3D12_HEAP_FLAG_NONE,&desc,initial,nullptr,
        IID_PPV_ARGS(&result)),"committed resource");
    return result;
}
void transition(ID3D12GraphicsCommandList* list,ID3D12Resource* buffer,
    D3D12_RESOURCE_STATES before,D3D12_RESOURCE_STATES after) {
    D3D12_RESOURCE_BARRIER b{};
    b.Type=D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition.pResource=buffer; b.Transition.Subresource=D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    b.Transition.StateBefore=before; b.Transition.StateAfter=after;
    list->ResourceBarrier(1,&b);
}
uint32_t pattern(unsigned round,unsigned word) {
    return uint32_t(round)*0x9e3779b9u+uint32_t(word)*0x1020305u;
}
struct Slot {
    ComPtr<ID3D12Resource> upload, input, output, image, readback;
    Resource upload_id{},input_id{},output_id{},image_id{},readback_id{};
    D3D12_CPU_DESCRIPTOR_HANDLE rtv{};
    unsigned round=0;
    std::optional<Ticket> readback_ticket;
};
int main(int argc,char** argv) {
    bool hardware=false, reduce_waits=true, placed=false;
    unsigned batch_size=1;
    for(int i=1;i<argc;++i) {
        auto arg=std::string_view(argv[i]);
        if(arg=="--hardware") hardware=true;
        else if(arg=="--legacy-waits") reduce_waits=false;
        else if(arg=="--batch=3") batch_size=3;
        else if(arg=="--placed") placed=true;
        else return 2;
    }
    ComPtr<IDXGIFactory4> factory;
    check(CreateDXGIFactory2(0,IID_PPV_ARGS(&factory)),"DXGI");
    ComPtr<IDXGIAdapter> warp;
    if(!hardware) check(factory->EnumWarpAdapter(IID_PPV_ARGS(&warp)),"WARP");
    ComPtr<ID3D12Device> device;
    check(D3D12CreateDevice(warp.Get(),D3D_FEATURE_LEVEL_11_0,IID_PPV_ARGS(&device)),"device");
    // Arenas precede the executor so their heap objects outlive all
    // registered resources, including deferred fence-owned references.
    std::optional<HeapArena> uploads_heap,readbacks_heap,buffers_heap,targets_heap;
    if(placed) {
        const auto plain=buffer_desc(D3D12_RESOURCE_FLAG_NONE);
        const auto writable=buffer_desc(D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
        uploads_heap.emplace(device.Get(),D3D12_HEAP_TYPE_UPLOAD,D3D12_HEAP_FLAG_ALLOW_ONLY_BUFFERS,plain,slots);
        readbacks_heap.emplace(device.Get(),D3D12_HEAP_TYPE_READBACK,D3D12_HEAP_FLAG_ALLOW_ONLY_BUFFERS,plain,slots);
        buffers_heap.emplace(device.Get(),D3D12_HEAP_TYPE_DEFAULT,D3D12_HEAP_FLAG_ALLOW_ONLY_BUFFERS,writable,2*slots);
        targets_heap.emplace(device.Get(),D3D12_HEAP_TYPE_DEFAULT,D3D12_HEAP_FLAG_ALLOW_ONLY_RT_DS_TEXTURES,target_desc(),slots);
    }
    auto arena=[](std::optional<HeapArena>& h){return h?&*h:nullptr;};
    Executor executor(device.Get(),16ull<<20,reduce_waits);
    std::array<Slot,slots> resources;
    D3D12_DESCRIPTOR_HEAP_DESC rtv_desc{};
    rtv_desc.Type=D3D12_DESCRIPTOR_HEAP_TYPE_RTV; rtv_desc.NumDescriptors=slots;
    ComPtr<ID3D12DescriptorHeap> rtv_heap;
    check(device->CreateDescriptorHeap(&rtv_desc,IID_PPV_ARGS(&rtv_heap)),"RTV heap");
    const auto rtv_start=rtv_heap->GetCPUDescriptorHandleForHeapStart();
    const auto rtv_stride=device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
    for(unsigned i=0;i<slots;++i) {
        auto& s=resources[i];
        s.upload=resource(device.Get(),D3D12_HEAP_TYPE_UPLOAD,buffer_desc(D3D12_RESOURCE_FLAG_NONE),
            D3D12_RESOURCE_STATE_GENERIC_READ,arena(uploads_heap));
        s.input=resource(device.Get(),D3D12_HEAP_TYPE_DEFAULT,buffer_desc(D3D12_RESOURCE_FLAG_NONE),
            D3D12_RESOURCE_STATE_COMMON,arena(buffers_heap));
        s.output=resource(device.Get(),D3D12_HEAP_TYPE_DEFAULT,buffer_desc(D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS),
            D3D12_RESOURCE_STATE_COMMON,arena(buffers_heap));
        s.readback=resource(device.Get(),D3D12_HEAP_TYPE_READBACK,buffer_desc(D3D12_RESOURCE_FLAG_NONE),
            D3D12_RESOURCE_STATE_COPY_DEST,arena(readbacks_heap));
        s.image=resource(device.Get(),D3D12_HEAP_TYPE_DEFAULT,target_desc(),
            D3D12_RESOURCE_STATE_COMMON,arena(targets_heap));
        s.rtv.ptr=rtv_start.ptr+SIZE_T(i)*rtv_stride;
        device->CreateRenderTargetView(s.image.Get(),nullptr,s.rtv);
        s.upload_id=executor.register_resource(5*i+1,s.upload.Get()).value();
        s.input_id=executor.register_resource(5*i+2,s.input.Get()).value();
        s.output_id=executor.register_resource(5*i+3,s.output.Get()).value();
        s.image_id=executor.register_resource(5*i+4,s.image.Get()).value();
        s.readback_id=executor.register_resource(5*i+5,s.readback.Get()).value();
        if(executor.register_resource(100+i,s.input.Get())) return 1;
    }
    if(executor.bytes()<slots*5*bytes) return 1;
    if(placed) {
        // Refuse an extra allocation without changing the arena cursor.
        auto before=uploads_heap->used();
        if(uploads_heap->make(buffer_desc(D3D12_RESOURCE_FLAG_NONE),D3D12_RESOURCE_STATE_GENERIC_READ)||
           uploads_heap->used()!=before) return 1;
        if(uploads_heap->allocations()+readbacks_heap->allocations()+
           buffers_heap->allocations()+targets_heap->allocations()!=slots*5) return 1;
        std::cout<<"Placed arenas: 4 native heaps, "<<slots*5<<" resources, "
            <<uploads_heap->capacity()+readbacks_heap->capacity()+buffers_heap->capacity()+targets_heap->capacity()
            <<" reserved bytes\n";
    }
    D3D12_ROOT_PARAMETER params[2]{};
    params[0].ParameterType=D3D12_ROOT_PARAMETER_TYPE_SRV;
    params[1].ParameterType=D3D12_ROOT_PARAMETER_TYPE_UAV;
    for(auto& param:params) param.ShaderVisibility=D3D12_SHADER_VISIBILITY_ALL;
    D3D12_ROOT_SIGNATURE_DESC root_desc{};
    root_desc.NumParameters=2; root_desc.pParameters=params;
    ComPtr<ID3DBlob> root_blob,error;
    check(D3D12SerializeRootSignature(&root_desc,D3D_ROOT_SIGNATURE_VERSION_1,&root_blob,&error),"root serialization");
    ComPtr<ID3D12RootSignature> root;
    check(device->CreateRootSignature(0,root_blob->GetBufferPointer(),root_blob->GetBufferSize(),IID_PPV_ARGS(&root)),"root signature");
    constexpr char shader[]=R"(
ByteAddressBuffer input : register(t0);
RWByteAddressBuffer output : register(u0);
[numthreads(64,1,1)]
void main(uint3 id : SV_DispatchThreadID) {
    output.Store(id.x*4,input.Load(id.x*4)^0x53a17b9du);
}
)";
    ComPtr<ID3DBlob> code;
    check(D3DCompile(shader,sizeof(shader)-1,nullptr,nullptr,nullptr,"main","cs_5_0",
        D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&code,nullptr),"shader compilation");
    D3D12_COMPUTE_PIPELINE_STATE_DESC pso_desc{};
    pso_desc.pRootSignature=root.Get();
    pso_desc.CS={code->GetBufferPointer(),code->GetBufferSize()};
    ComPtr<ID3D12PipelineState> pso;
    check(device->CreateComputePipelineState(&pso_desc,IID_PPV_ARGS(&pso)),"PSO");
    // The DIRECT lane consumes the compute output through a real pixel
    // shader, draws a full-screen triangle and copies the rendered image.
    D3D12_ROOT_PARAMETER graphics_param{};
    graphics_param.ParameterType=D3D12_ROOT_PARAMETER_TYPE_SRV;
    graphics_param.ShaderVisibility=D3D12_SHADER_VISIBILITY_PIXEL;
    D3D12_ROOT_SIGNATURE_DESC graphics_desc{};
    graphics_desc.NumParameters=1; graphics_desc.pParameters=&graphics_param;
    ComPtr<ID3DBlob> graphics_blob;
    check(D3D12SerializeRootSignature(&graphics_desc,D3D_ROOT_SIGNATURE_VERSION_1,
        &graphics_blob,nullptr),"graphics root serialization");
    ComPtr<ID3D12RootSignature> graphics_root;
    check(device->CreateRootSignature(0,graphics_blob->GetBufferPointer(),
        graphics_blob->GetBufferSize(),IID_PPV_ARGS(&graphics_root)),"graphics root");
    constexpr char graphics_shader[]=R"(
ByteAddressBuffer data : register(t0);
float4 vertex(uint id : SV_VertexID) : SV_Position {
    return float4(id == 1 ? 3.0 : -1.0, id == 2 ? -3.0 : 1.0, 0.0, 1.0);
}
float4 pixel(float4 pos : SV_Position) : SV_Target {
    uint offset = (uint(pos.y)*128u + uint(pos.x))*4u;
    uint word = data.Load(offset);
    return float4(word & 255u, (word >> 8u) & 255u,
                  (word >> 16u) & 255u, word >> 24u) / 255.0;
}
)";
    ComPtr<ID3DBlob> vs,ps;
    check(D3DCompile(graphics_shader,sizeof(graphics_shader)-1,nullptr,nullptr,nullptr,
        "vertex","vs_5_0",D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&vs,nullptr),"VS compile");
    check(D3DCompile(graphics_shader,sizeof(graphics_shader)-1,nullptr,nullptr,nullptr,
        "pixel","ps_5_0",D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&ps,nullptr),"PS compile");
    D3D12_GRAPHICS_PIPELINE_STATE_DESC graphics_pso_desc{};
    graphics_pso_desc.pRootSignature=graphics_root.Get();
    graphics_pso_desc.VS={vs->GetBufferPointer(),vs->GetBufferSize()};
    graphics_pso_desc.PS={ps->GetBufferPointer(),ps->GetBufferSize()};
    graphics_pso_desc.BlendState.RenderTarget[0].SrcBlend=D3D12_BLEND_ONE;
    graphics_pso_desc.BlendState.RenderTarget[0].DestBlend=D3D12_BLEND_ZERO;
    graphics_pso_desc.BlendState.RenderTarget[0].BlendOp=D3D12_BLEND_OP_ADD;
    graphics_pso_desc.BlendState.RenderTarget[0].SrcBlendAlpha=D3D12_BLEND_ONE;
    graphics_pso_desc.BlendState.RenderTarget[0].DestBlendAlpha=D3D12_BLEND_ZERO;
    graphics_pso_desc.BlendState.RenderTarget[0].BlendOpAlpha=D3D12_BLEND_OP_ADD;
    graphics_pso_desc.BlendState.RenderTarget[0].LogicOp=D3D12_LOGIC_OP_NOOP;
    graphics_pso_desc.BlendState.RenderTarget[0].RenderTargetWriteMask=D3D12_COLOR_WRITE_ENABLE_ALL;
    graphics_pso_desc.SampleMask=UINT_MAX;
    graphics_pso_desc.RasterizerState.FillMode=D3D12_FILL_MODE_SOLID;
    graphics_pso_desc.RasterizerState.CullMode=D3D12_CULL_MODE_NONE;
    graphics_pso_desc.RasterizerState.DepthClipEnable=TRUE;
    graphics_pso_desc.DepthStencilState.DepthWriteMask=D3D12_DEPTH_WRITE_MASK_ZERO;
    graphics_pso_desc.DepthStencilState.DepthFunc=D3D12_COMPARISON_FUNC_ALWAYS;
    graphics_pso_desc.DepthStencilState.FrontFace={D3D12_STENCIL_OP_KEEP,D3D12_STENCIL_OP_KEEP,D3D12_STENCIL_OP_KEEP,D3D12_COMPARISON_FUNC_ALWAYS};
    graphics_pso_desc.DepthStencilState.BackFace=graphics_pso_desc.DepthStencilState.FrontFace;
    graphics_pso_desc.PrimitiveTopologyType=D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    graphics_pso_desc.NumRenderTargets=1;
    graphics_pso_desc.RTVFormats[0]=DXGI_FORMAT_R8G8B8A8_UNORM;
    graphics_pso_desc.SampleDesc.Count=1;
    ComPtr<ID3D12PipelineState> graphics_pso;
    check(device->CreateGraphicsPipelineState(&graphics_pso_desc,IID_PPV_ARGS(&graphics_pso)),"graphics PSO");
    auto verify=[&](Slot& s) {
        if(!s.round) return;
        D3D12_RANGE read{0,static_cast<SIZE_T>(bytes)};
        void* ptr=nullptr;
        check(s.readback->Map(0,&read,&ptr),"readback map");
        auto* got=static_cast<const uint32_t*>(ptr);
        for(unsigned i=0;i<words;++i) if(got[i]!=(pattern(s.round,i)^mask)) {
            std::cerr<<"Mismatch round "<<s.round<<" word "<<i<<"\n"; std::exit(1);
        }
        D3D12_RANGE written{};
        s.readback->Unmap(0,&written);
    };
    // Invalid batches must not record any work or advance a native fence.
    bool invalid_recorded=false;
    const Use invalid_use{{UINT64_MAX,1},Access::read};
    const std::span<const Use> invalid_task[]={std::span(&invalid_use,1)};
    auto rejected=executor.submit_batch(Queue::direct,invalid_task,{},[&](auto*,size_t){
        invalid_recorded=true;
    });
    if(rejected.result!=Result::invalid||invalid_recorded||executor.sent()!=Values{}) return 1;
    auto submit=[&](Queue q,auto& uses,unsigned count,auto&& record,
                    std::span<const Ticket> deps={}) {
        std::array<std::span<const Use>,slots> tasks{};
        for(unsigned i=0;i<count;++i) tasks[i]=uses[i];
        auto out=executor.submit_batch(q,std::span(tasks.data(),count),deps,
                                     std::forward<decltype(record)>(record));
        if(out.result!=Result::submitted) {std::cerr<<"Unexpected scheduler refusal\n";std::exit(1);}
        return out.plan->signal;
    };
    auto began=std::chrono::steady_clock::now();
    for(unsigned first=1;first<=rounds;first+=batch_size) {
        const unsigned count=std::min(batch_size,rounds-first+1);
        std::array<Slot*,slots> batch{};
        std::array<std::array<Use,2>,slots> uploads{}, computes{};
        std::array<std::array<Use,3>,slots> draws{};
        for(unsigned j=0;j<count;++j) {
            const unsigned round=first+j;
            auto& s=resources[(round-1)%slots];
            batch[j]=&s;
            if(s.readback_ticket) executor.wait(*s.readback_ticket);
            verify(s);
            D3D12_RANGE read{};
            void* ptr=nullptr;
            check(s.upload->Map(0,&read,&ptr),"upload map");
            auto* data=static_cast<uint32_t*>(ptr);
            for(unsigned k=0;k<words;++k) data[k]=pattern(round,k);
            D3D12_RANGE written{0,static_cast<SIZE_T>(bytes)};
            s.upload->Unmap(0,&written); s.round=round;
            uploads[j]={Use{s.upload_id,Access::read},Use{s.input_id,Access::write}};
            computes[j]={Use{s.input_id,Access::read},Use{s.output_id,Access::write}};
            draws[j]={Use{s.output_id,Access::read},Use{s.image_id,Access::write},
                      Use{s.readback_id,Access::write}};
        }
        const auto uploaded=submit(Queue::copy,uploads,count,[&](auto* copy,size_t j) {
            auto& s=*batch[j];
            transition(copy,s.input.Get(),D3D12_RESOURCE_STATE_COMMON,D3D12_RESOURCE_STATE_COPY_DEST);
            copy->CopyBufferRegion(s.input.Get(),0,s.upload.Get(),0,bytes);
            transition(copy,s.input.Get(),D3D12_RESOURCE_STATE_COPY_DEST,D3D12_RESOURCE_STATE_COMMON);
        });
        submit(Queue::compute,computes,count,[&](auto* compute,size_t j) {
            auto& s=*batch[j];
            transition(compute,s.input.Get(),D3D12_RESOURCE_STATE_COMMON,D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
            transition(compute,s.output.Get(),D3D12_RESOURCE_STATE_COMMON,D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
            compute->SetPipelineState(pso.Get()); compute->SetComputeRootSignature(root.Get());
            compute->SetComputeRootShaderResourceView(0,s.input->GetGPUVirtualAddress());
            compute->SetComputeRootUnorderedAccessView(1,s.output->GetGPUVirtualAddress());
            compute->Dispatch(words/64,1,1);
            transition(compute,s.output.Get(),D3D12_RESOURCE_STATE_UNORDERED_ACCESS,D3D12_RESOURCE_STATE_COMMON);
            transition(compute,s.input.Get(),D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,D3D12_RESOURCE_STATE_COMMON);
        });
        auto rendered=submit(Queue::direct,draws,count,[&](auto* direct,size_t j) {
            auto& s=*batch[j];
            transition(direct,s.output.Get(),D3D12_RESOURCE_STATE_COMMON,D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
            transition(direct,s.image.Get(),D3D12_RESOURCE_STATE_COMMON,D3D12_RESOURCE_STATE_RENDER_TARGET);
            direct->SetPipelineState(graphics_pso.Get());
            direct->SetGraphicsRootSignature(graphics_root.Get());
            direct->SetGraphicsRootShaderResourceView(0,s.output->GetGPUVirtualAddress());
            const D3D12_VIEWPORT viewport{0,0,float(side),float(side),0,1};
            const D3D12_RECT scissor{0,0,LONG(side),LONG(side)};
            direct->RSSetViewports(1,&viewport); direct->RSSetScissorRects(1,&scissor);
            direct->OMSetRenderTargets(1,&s.rtv,FALSE,nullptr);
            direct->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            direct->DrawInstanced(3,1,0,0);
            transition(direct,s.image.Get(),D3D12_RESOURCE_STATE_RENDER_TARGET,D3D12_RESOURCE_STATE_COPY_SOURCE);
            D3D12_TEXTURE_COPY_LOCATION dst{},src{};
            dst.pResource=s.readback.Get(); dst.Type=D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
            dst.PlacedFootprint.Footprint={DXGI_FORMAT_R8G8B8A8_UNORM,side,side,1,pitch};
            src.pResource=s.image.Get(); src.Type=D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
            src.SubresourceIndex=0;
            direct->CopyTextureRegion(&dst,0,0,0,&src,nullptr);
            transition(direct,s.image.Get(),D3D12_RESOURCE_STATE_COPY_SOURCE,D3D12_RESOURCE_STATE_COMMON);
            transition(direct,s.output.Get(),D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,D3D12_RESOURCE_STATE_COMMON);
        },std::span(&uploaded,1));
        for(unsigned j=0;j<count;++j) {
            auto& s=*batch[j];
            s.readback_ticket=rendered;
            if(s.round>rounds-slots) {
                if(!executor.defer_retire(s.upload_id)||!executor.defer_retire(s.input_id)||
                   !executor.defer_retire(s.output_id)||!executor.defer_retire(s.image_id)) return 1;
                s.upload.Reset(); s.input.Reset(); s.output.Reset(); s.image.Reset();
            }
        }
    }
    const uint64_t expected_calls=3*((rounds+batch_size-1)/batch_size);
    if(executor.execute_calls()!=expected_calls||executor.recorded_tasks()!=rounds*3) return 1;
    executor.drain();
    if(executor.pending_retirements()!=0) return 1;
    for(auto& s:resources) {
        verify(s);
        if(!executor.retire(s.readback_id)) return 1;
    }
    if(executor.bytes()!=0) return 1;
    check(device->GetDeviceRemovedReason(),"device status");
    auto ms=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-began).count();
    std::cout<<(hardware?"Hardware":"WARP")<<(reduce_waits?" reduced":" legacy")
        <<": "<<executor.execute_calls()<<" native queue submissions, "
        <<executor.recorded_tasks()<<" recorded tasks, batch "<<batch_size<<", "
        <<rounds*words<<" verified rendered pixels, "<<ms<<" ms, "<<executor.gpu_waits()
        <<" GPU waits, "<<executor.slot_waits()<<" allocator waits (fixture, not FPS)\n";
}
