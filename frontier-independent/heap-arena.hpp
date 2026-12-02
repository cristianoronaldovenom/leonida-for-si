// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "native-executor.hpp"
#include <limits>

namespace frontier::native {
// Nonaliasing arena for resources with a common heap type/flag class.
// Monotonic placement means a range is never reused prematurely. The
// owner must outlive every placed resource and its last native fence.
class HeapArena {
    ComPtr<ID3D12Device> device_;
    ComPtr<ID3D12Heap> heap_;
    uint64_t capacity_=0, cursor_=0, allocations_=0;
    static uint64_t aligned(uint64_t value,uint64_t alignment) {
        if(!alignment||(alignment&(alignment-1))||value>UINT64_MAX-(alignment-1))
            throw std::overflow_error("heap alignment");
        return (value+alignment-1)&~(alignment-1);
    }
public:
    HeapArena(ID3D12Device* device,D3D12_HEAP_TYPE type,D3D12_HEAP_FLAGS flags,
              const D3D12_RESOURCE_DESC& prototype,unsigned count) : device_(device) {
        auto info=device_->GetResourceAllocationInfo(0,1,&prototype);
        if(!count||!info.SizeInBytes||info.SizeInBytes==UINT64_MAX||!info.Alignment)
            throw std::invalid_argument("invalid heap prototype");
        const uint64_t heap_alignment=std::max<uint64_t>(
            D3D12_DEFAULT_RESOURCE_PLACEMENT_ALIGNMENT,info.Alignment);
        auto stride=aligned(info.SizeInBytes,heap_alignment);
        if(stride>UINT64_MAX/count) throw std::overflow_error("heap capacity");
        capacity_=stride*count;
        D3D12_HEAP_DESC desc{};
        desc.SizeInBytes=capacity_;
        desc.Alignment=heap_alignment;
        desc.Properties.Type=type;
        desc.Properties.CreationNodeMask=1;
        desc.Properties.VisibleNodeMask=1;
        desc.Flags=flags;
        check(device_->CreateHeap(&desc,IID_PPV_ARGS(&heap_)),"arena heap");
    }
    HeapArena(const HeapArena&)=delete;
    HeapArena& operator=(const HeapArena&)=delete;
    ComPtr<ID3D12Resource> make(const D3D12_RESOURCE_DESC& desc,
                                 D3D12_RESOURCE_STATES state) {
        auto info=device_->GetResourceAllocationInfo(0,1,&desc);
        if(!info.SizeInBytes||info.SizeInBytes==UINT64_MAX||!info.Alignment) return {};
        const auto offset=aligned(cursor_,info.Alignment);
        if(offset>capacity_||info.SizeInBytes>capacity_-offset) return {};
        ComPtr<ID3D12Resource> resource;
        check(device_->CreatePlacedResource(heap_.Get(),offset,&desc,state,nullptr,
              IID_PPV_ARGS(&resource)),"placed resource");
        cursor_=offset+info.SizeInBytes;
        ++allocations_;
        return resource;
    }
    uint64_t capacity() const {return capacity_;}
    uint64_t used() const {return cursor_;}
    uint64_t allocations() const {return allocations_;}
};
}
