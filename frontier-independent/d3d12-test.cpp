// SPDX-License-Identifier: GPL-3.0-or-later
// Original standalone D3D12 execution fixture; no game code or assets.
#include "scheduler.hpp"
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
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
constexpr unsigned slots = 3, rounds = 36, words = 16384;
constexpr uint64_t bytes = uint64_t(words) * 4;
constexpr uint32_t mask = 0x53a17b9d;
constexpr D3D12_COMMAND_LIST_TYPE types[] = {
    D3D12_COMMAND_LIST_TYPE_DIRECT, D3D12_COMMAND_LIST_TYPE_COMPUTE, D3D12_COMMAND_LIST_TYPE_COPY
};
void check(HRESULT hr, const char* where) {
    if (FAILED(hr)) {
        std::cerr << where << " HRESULT=0x" << std::hex << static_cast<uint32_t>(hr) << "\n";
        // Never unwind GPU-owned allocations on an ambiguous submission failure.
        std::exit(1);
    }
}
struct Event {
    HANDLE handle = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    Event() { if (!handle) std::exit(1); }
    ~Event() { CloseHandle(handle); }
    Event(const Event&) = delete;
    Event& operator=(const Event&) = delete;
};
struct Lane {
    ComPtr<ID3D12CommandQueue> queue;
    ComPtr<ID3D12Fence> fence;
    std::array<ComPtr<ID3D12CommandAllocator>,slots> allocator;
    std::array<ComPtr<ID3D12GraphicsCommandList>,slots> list;
    std::array<uint64_t,slots> last{};
    void init(ID3D12Device* device, D3D12_COMMAND_LIST_TYPE type) {
        D3D12_COMMAND_QUEUE_DESC desc{};
        desc.Type = type;
        check(device->CreateCommandQueue(&desc,IID_PPV_ARGS(&queue)), "queue");
        check(device->CreateFence(0,D3D12_FENCE_FLAG_NONE,IID_PPV_ARGS(&fence)), "fence");
        for (unsigned i=0;i<slots;++i) {
            check(device->CreateCommandAllocator(type,IID_PPV_ARGS(&allocator[i])), "allocator");
            check(device->CreateCommandList(0,type,allocator[i].Get(),nullptr,IID_PPV_ARGS(&list[i])), "list");
            check(list[i]->Close(),"initial close");
        }
    }
    uint64_t completed() const { return fence->GetCompletedValue(); }
    void wait(uint64_t value, Event& event) {
        if (!value) return;
        auto done=completed();
        if (done!=UINT64_MAX && done<value) {
            check(fence->SetEventOnCompletion(value,event.handle),"fence event");
            if (WaitForSingleObject(event.handle,30000)!=WAIT_OBJECT_0) {
                std::cerr<<"Fence timeout\n"; std::exit(1);
            }
        }
        done=completed();
        if (done==UINT64_MAX || done<value) {
            std::cerr<<"Fence incomplete or device lost\n"; std::exit(1);
        }
    }
    ID3D12GraphicsCommandList* reset(unsigned slot) {
        check(allocator[slot]->Reset(),"allocator reset");
        check(list[slot]->Reset(allocator[slot].Get(),nullptr),"list reset");
        return list[slot].Get();
    }
};
ComPtr<ID3D12Resource> buffer(ID3D12Device* device,D3D12_HEAP_TYPE type,
    D3D12_RESOURCE_FLAGS flags,D3D12_RESOURCE_STATES initial) {
    D3D12_HEAP_PROPERTIES heap{};
    heap.Type=type; heap.CreationNodeMask=1; heap.VisibleNodeMask=1;
    D3D12_RESOURCE_DESC desc{};
    desc.Dimension=D3D12_RESOURCE_DIMENSION_BUFFER;
    desc.Width=bytes; desc.Height=1; desc.DepthOrArraySize=1; desc.MipLevels=1;
    desc.SampleDesc.Count=1; desc.Layout=D3D12_TEXTURE_LAYOUT_ROW_MAJOR; desc.Flags=flags;
    ComPtr<ID3D12Resource> result;
    check(device->CreateCommittedResource(&heap,D3D12_HEAP_FLAG_NONE,&desc,initial,nullptr,
        IID_PPV_ARGS(&result)),"buffer");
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
    ComPtr<ID3D12Resource> upload, input, output, readback;
    Resource input_id{}, output_id{};
    unsigned round=0;
};
int main(int argc,char** argv) {
    const bool hardware=argc==2 && std::string_view(argv[1])=="--hardware";
    if(argc>2 || (argc==2 && !hardware)) return 2;
    ComPtr<IDXGIFactory4> factory;
    check(CreateDXGIFactory2(0,IID_PPV_ARGS(&factory)),"DXGI");
    ComPtr<IDXGIAdapter> warp;
    if(!hardware) check(factory->EnumWarpAdapter(IID_PPV_ARGS(&warp)),"WARP");
    ComPtr<ID3D12Device> device;
    check(D3D12CreateDevice(warp.Get(),D3D_FEATURE_LEVEL_11_0,IID_PPV_ARGS(&device)),"device");
    std::array<Lane,queues> lanes;
    for(unsigned q=0;q<queues;++q) lanes[q].init(device.Get(),types[q]);
    Event event;
    Scheduler scheduler({slots,slots,slots},slots*2*bytes);
    std::array<Slot,slots> resources;
    for(unsigned i=0;i<slots;++i) {
        auto& s=resources[i];
        s.upload=buffer(device.Get(),D3D12_HEAP_TYPE_UPLOAD,D3D12_RESOURCE_FLAG_NONE,D3D12_RESOURCE_STATE_GENERIC_READ);
        s.input=buffer(device.Get(),D3D12_HEAP_TYPE_DEFAULT,D3D12_RESOURCE_FLAG_NONE,D3D12_RESOURCE_STATE_COMMON);
        s.output=buffer(device.Get(),D3D12_HEAP_TYPE_DEFAULT,D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS,D3D12_RESOURCE_STATE_COMMON);
        s.readback=buffer(device.Get(),D3D12_HEAP_TYPE_READBACK,D3D12_RESOURCE_FLAG_NONE,D3D12_RESOURCE_STATE_COPY_DEST);
        s.input_id=scheduler.register_resource(2*i+1,bytes).value();
        s.output_id=scheduler.register_resource(2*i+2,bytes).value();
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
    auto observe=[&] {
        Values done{};
        for(unsigned q=0;q<queues;++q) done[q]=lanes[q].completed();
        if(!scheduler.observe(done)) { std::cerr<<"Invalid fence snapshot\n"; std::exit(1); }
    };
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
    auto submit=[&](Queue q,unsigned slot,std::initializer_list<Use> uses) {
        auto& lane=lanes[index(q)];
        check(lane.list[slot]->Close(),"list close");
        observe();
        auto out=scheduler.submit(q,{uses.begin(),uses.size()},{},[&](const Plan& plan) {
            for(unsigned p=0;p<queues;++p) if(plan.waits[p])
                check(lane.queue->Wait(lanes[p].fence.Get(),plan.waits[p]),"GPU cross-queue wait");
            ID3D12CommandList* lists[]={lane.list[slot].Get()};
            lane.queue->ExecuteCommandLists(1,lists);
            check(lane.queue->Signal(lane.fence.Get(),plan.signal.value),"queue signal");
            return true;
        });
        if(out.result!=Result::submitted) {std::cerr<<"Unexpected scheduler refusal\n";std::exit(1);}
        lane.last[slot]=out.plan->signal.value;
    };
    auto began=std::chrono::steady_clock::now();
    for(unsigned round=1;round<=rounds;++round) {
        const unsigned i=(round-1)%slots;
        auto& s=resources[i];
        // CPU waits only when recycling a slot, not between queue stages.
        for(auto& lane:lanes) lane.wait(lane.last[i],event);
        observe(); verify(s);
        D3D12_RANGE read{};
        void* ptr=nullptr;
        check(s.upload->Map(0,&read,&ptr),"upload map");
        auto* data=static_cast<uint32_t*>(ptr);
        for(unsigned k=0;k<words;++k) data[k]=pattern(round,k);
        D3D12_RANGE written{0,static_cast<SIZE_T>(bytes)};
        s.upload->Unmap(0,&written); s.round=round;
        auto* copy=lanes[index(Queue::copy)].reset(i);
        transition(copy,s.input.Get(),D3D12_RESOURCE_STATE_COMMON,D3D12_RESOURCE_STATE_COPY_DEST);
        copy->CopyBufferRegion(s.input.Get(),0,s.upload.Get(),0,bytes);
        transition(copy,s.input.Get(),D3D12_RESOURCE_STATE_COPY_DEST,D3D12_RESOURCE_STATE_COMMON);
        submit(Queue::copy,i,{{s.input_id,Access::write}});
        auto* compute=lanes[index(Queue::compute)].reset(i);
        transition(compute,s.input.Get(),D3D12_RESOURCE_STATE_COMMON,D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        transition(compute,s.output.Get(),D3D12_RESOURCE_STATE_COMMON,D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        compute->SetPipelineState(pso.Get()); compute->SetComputeRootSignature(root.Get());
        compute->SetComputeRootShaderResourceView(0,s.input->GetGPUVirtualAddress());
        compute->SetComputeRootUnorderedAccessView(1,s.output->GetGPUVirtualAddress());
        compute->Dispatch(words/64,1,1);
        transition(compute,s.output.Get(),D3D12_RESOURCE_STATE_UNORDERED_ACCESS,D3D12_RESOURCE_STATE_COMMON);
        transition(compute,s.input.Get(),D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,D3D12_RESOURCE_STATE_COMMON);
        submit(Queue::compute,i,{{s.input_id,Access::read},{s.output_id,Access::write}});
        auto* direct=lanes[index(Queue::direct)].reset(i);
        transition(direct,s.output.Get(),D3D12_RESOURCE_STATE_COMMON,D3D12_RESOURCE_STATE_COPY_SOURCE);
        direct->CopyBufferRegion(s.readback.Get(),0,s.output.Get(),0,bytes);
        transition(direct,s.output.Get(),D3D12_RESOURCE_STATE_COPY_SOURCE,D3D12_RESOURCE_STATE_COMMON);
        submit(Queue::direct,i,{{s.output_id,Access::read}});
    }
    for(unsigned q=0;q<queues;++q) lanes[q].wait(scheduler.sent()[q],event);
    observe();
    for(auto& s:resources) {
        verify(s);
        if(!scheduler.retire(s.input_id)||!scheduler.retire(s.output_id)) return 1;
    }
    if(scheduler.bytes()!=0) return 1;
    check(device->GetDeviceRemovedReason(),"device status");
    auto ms=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-began).count();
    std::cout<<(hardware?"Hardware":"WARP")<<": "<<rounds*3<<" native queue submissions, "
        <<rounds*words<<" verified words, "<<ms<<" ms (fixture, not FPS)\n";
}
