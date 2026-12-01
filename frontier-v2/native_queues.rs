// SPDX-License-Identifier: GPL-3.0-or-later
//! Native three-queue qualification on an isolated device, not guest execution.
use windows::Win32::Foundation::WAIT_OBJECT_0;
use windows::Win32::Graphics::Direct3D::D3D_FEATURE_LEVEL_12_0;
use windows::Win32::Graphics::Direct3D12::*;
use windows::Win32::Graphics::Dxgi::Common::*;
use windows::Win32::Graphics::Dxgi::*;
use windows::Win32::System::Threading::{CreateEventW, WaitForSingleObject};
use windows::core::{Interface, Owned, s};

const WORDS: usize = 16384;
const BYTES: u64 = (WORDS * size_of::<u32>()) as u64;
const ROUNDS: u64 = 64;
const WINDOW: usize = 4;
const SOURCE: &str = r#"
#define RS "UAV(u0), RootConstants(num32BitConstants=1, b0)"
RWByteAddressBuffer values : register(u0);
cbuffer Params : register(b0) { uint salt; }
[RootSignature(RS)]
[numthreads(64, 1, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    uint at = id.x * 4u;
    values.Store(at, (values.Load(at) ^ salt) * 1664525u + 1013904223u);
}
"#;

struct Lane {
    allocator: ID3D12CommandAllocator,
    list: ID3D12GraphicsCommandList,
}
impl Lane {
    fn new(device: &ID3D12Device, kind: D3D12_COMMAND_LIST_TYPE) -> windows::core::Result<Self> {
        // SAFETY: all objects are of the same device, with matching queue/list types.
        unsafe {
            let allocator: ID3D12CommandAllocator = device.CreateCommandAllocator(kind)?;
            let list: ID3D12GraphicsCommandList = device.CreateCommandList(0, kind, &allocator, None)?;
            list.Close()?;
            Ok(Self { allocator, list })
        }
    }
    fn reset(&self) -> windows::core::Result<()> {
        // SAFETY: caller confirmed the preceding round's final DIRECT fence,
        // which transitively waits on both other lanes.
        unsafe {
            self.allocator.Reset()?;
            self.list.Reset(&self.allocator, None)
        }
    }
}

// Each queue has one timeline. A slot owns all command allocators and
// memory it references; reusing it requires the final DIRECT fence.
struct Timeline {
    queue: ID3D12CommandQueue,
    fence: ID3D12Fence,
}
impl Timeline {
    fn new(device: &ID3D12Device, kind: D3D12_COMMAND_LIST_TYPE) -> windows::core::Result<Self> {
        // SAFETY: isolated device and matching queue type.
        unsafe {
            Ok(Self {
                queue: device.CreateCommandQueue(&D3D12_COMMAND_QUEUE_DESC { Type: kind, ..Default::default() })?,
                fence: device.CreateFence(0, D3D12_FENCE_FLAG_NONE)?,
            })
        }
    }
}

struct Slot {
    copy: Lane,
    compute: Lane,
    direct: Lane,
    upload: ID3D12Resource,
    data: ID3D12Resource,
    readback: ID3D12Resource,
    round: u64,
    salt: u32,
}
impl Slot {
    fn new(device: &ID3D12Device) -> windows::core::Result<Self> {
        Ok(Self {
            copy: Lane::new(device, D3D12_COMMAND_LIST_TYPE_COPY)?,
            compute: Lane::new(device, D3D12_COMMAND_LIST_TYPE_COMPUTE)?,
            direct: Lane::new(device, D3D12_COMMAND_LIST_TYPE_DIRECT)?,
            upload: buffer(device, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_GENERIC_READ)?,
            data: buffer(device, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COMMON)?,
            readback: buffer(device, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_COPY_DEST)?,
            round: 0,
            salt: 0,
        })
    }
    fn retire(&mut self, lanes: [&Timeline; 3], event: windows::Win32::Foundation::HANDLE) {
        let round = self.round;
        if round == 0 { return; }
        // SAFETY: exclusive slot, event and timelines outlive every submission.
        unsafe {
            let direct = lanes[2];
            submitted(direct.fence.SetEventOnCompletion(round, event), "DIRECT event");
            let status = WaitForSingleObject(event, 30_000);
            if status != WAIT_OBJECT_0 || lanes.iter().any(|lane| {
                let value = lane.fence.GetCompletedValue();
                value == u64::MAX || value < round
            }) {
                eprintln!("frontier queue qualification: round {round} did not complete: {status:?}");
                std::process::exit(1);
            }
            let mut ptr = std::ptr::null_mut();
            submitted(self.readback.Map(0, None, Some(&mut ptr)), "readback map");
            let actual = std::slice::from_raw_parts(ptr.cast::<u32>(), WORDS);
            let mismatch = actual.iter().enumerate().find_map(|(i, &v)| {
                let expected = (input(round, i) ^ self.salt).wrapping_mul(1664525).wrapping_add(1013904223);
                (v != expected).then_some((i, v, expected))
            });
            self.readback.Unmap(0, None);
            if let Some((i, got, expected)) = mismatch {
                eprintln!("round {round}, word {i}: {got:#x} != {expected:#x}");
                std::process::exit(1);
            }
        }
        self.round = 0;
    }
}

// Do not unwind resources referenced by an outstanding submission.
// This dedicated standalone diagnostic exits on a post-submit driver error.
fn submitted<T>(result: windows::core::Result<T>, operation: &str) -> T {
    match result {
        Ok(value) => value,
        Err(e) => {
            eprintln!("frontier queue qualification: {operation}: {e}");
            std::process::exit(1);
        }
    }
}

fn buffer(device: &ID3D12Device, heap: D3D12_HEAP_TYPE, flags: D3D12_RESOURCE_FLAGS,
          state: D3D12_RESOURCE_STATES) -> windows::core::Result<ID3D12Resource> {
    let mut out: Option<ID3D12Resource> = None;
    // SAFETY: committed resources, no deferred residency or aliasing.
    unsafe {
        device.CreateCommittedResource(
            &D3D12_HEAP_PROPERTIES { Type: heap, ..Default::default() },
            D3D12_HEAP_FLAG_NONE,
            &D3D12_RESOURCE_DESC {
                Dimension: D3D12_RESOURCE_DIMENSION_BUFFER,
                Width: BYTES, Height: 1, DepthOrArraySize: 1, MipLevels: 1,
                SampleDesc: DXGI_SAMPLE_DESC { Count: 1, Quality: 0 },
                Layout: D3D12_TEXTURE_LAYOUT_ROW_MAJOR, Flags: flags,
                ..Default::default()
            },
            state, None, &mut out,
        )?;
    }
    out.ok_or_else(windows::core::Error::empty)
}

fn input(round: u64, index: usize) -> u32 {
    (index as u32).wrapping_mul(2654435761).wrapping_add(round as u32)
}

/// Runs real COPY -> COMPUTE -> DIRECT commands on a separate D3D12 device.
/// With warp=true the adapter must be software WARP; the default adapter is
/// not necessarily hardware. Intended only for the standalone diagnostic.
pub fn frontier_queue_smoke(warp: bool) -> anyhow::Result<usize> {
    // SAFETY: isolated device, exclusively owned buffers. All referenced
    // objects outlive the confirmed fences.
    unsafe {
        let factory: IDXGIFactory4 = CreateDXGIFactory2(DXGI_CREATE_FACTORY_FLAGS(0))?;
        let mut device: Option<ID3D12Device> = None;
        if warp {
            let adapter: IDXGIAdapter1 = factory.EnumWarpAdapter()?;
            anyhow::ensure!(adapter.GetDesc1()?.Flags & DXGI_ADAPTER_FLAG_SOFTWARE.0 as u32 != 0, "WARP adapter was not software");
            D3D12CreateDevice(&adapter, D3D_FEATURE_LEVEL_12_0, &mut device)?;
        } else {
            D3D12CreateDevice(None, D3D_FEATURE_LEVEL_12_0, &mut device)?;
        }
        let device = device.ok_or_else(|| anyhow::anyhow!("no D3D12 device"))?;
        let copy_t = Timeline::new(&device, D3D12_COMMAND_LIST_TYPE_COPY)?;
        let compute_t = Timeline::new(&device, D3D12_COMMAND_LIST_TYPE_COMPUTE)?;
        let direct_t = Timeline::new(&device, D3D12_COMMAND_LIST_TYPE_DIRECT)?;
        let lanes = [&copy_t, &compute_t, &direct_t];
        let event = Owned::new(CreateEventW(None, false, false, None)?);
        let mut slots = (0..WINDOW).map(|_| Slot::new(&device)).collect::<windows::core::Result<Vec<_>>>()?;
        let code = crate::host::compile(SOURCE, s!("main"), s!("cs_5_1"))?;
        let root: ID3D12RootSignature = device.CreateRootSignature(0, &code)?;
        let pso: ID3D12PipelineState = device.CreateComputePipelineState(&D3D12_COMPUTE_PIPELINE_STATE_DESC {
            pRootSignature: std::mem::transmute_copy(&root),
            CS: D3D12_SHADER_BYTECODE { pShaderBytecode: code.as_ptr().cast(), BytecodeLength: code.len() },
            ..Default::default()
        })?;
        let started = std::time::Instant::now();
        for round in 1..=ROUNDS {
            let slot = &mut slots[(round as usize - 1) % WINDOW];
            slot.retire(lanes, *event);
            let (copy, compute, direct) = (&slot.copy, &slot.compute, &slot.direct);
            let (upload, data, readback) = (&slot.upload, &slot.data, &slot.readback);
            let salt = 0x9e37_79b9u32.wrapping_mul(round as u32);
            // Other slots may be live. No fallible early return after the
            // first submission: failures terminate this isolated process.
            slot.salt = salt;
            let mut ptr = std::ptr::null_mut();
            submitted(upload.Map(0, None, Some(&mut ptr)), "upload map");
            let words = std::slice::from_raw_parts_mut(ptr.cast::<u32>(), WORDS);
            for (i, word) in words.iter_mut().enumerate() { *word = input(round, i); }
            upload.Unmap(0, None);
            // COPY buffers decay to COMMON at the ExecuteCommandLists boundary.
            submitted(copy.reset(), "copy reset");
            copy.list.CopyBufferRegion(data, 0, upload, 0, BYTES);
            submitted(copy.list.Close(), "copy close");
            submitted(compute.reset(), "compute reset");
            compute.list.ResourceBarrier(&[crate::host::transition(data, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_UNORDERED_ACCESS)]);
            compute.list.SetComputeRootSignature(&root);
            compute.list.SetPipelineState(&pso);
            compute.list.SetComputeRootUnorderedAccessView(0, data.GetGPUVirtualAddress());
            compute.list.SetComputeRoot32BitConstant(1, salt, 0);
            compute.list.Dispatch((WORDS / 64) as u32, 1, 1);
            compute.list.ResourceBarrier(&[crate::host::transition(data, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COMMON)]);
            submitted(compute.list.Close(), "compute close");
            submitted(direct.reset(), "direct reset");
            direct.list.ResourceBarrier(&[crate::host::transition(data, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_SOURCE)]);
            direct.list.CopyBufferRegion(readback, 0, data, 0, BYTES);
            direct.list.ResourceBarrier(&[crate::host::transition(data, D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_COMMON)]);
            submitted(direct.list.Close(), "direct close");
            let a = submitted(copy.list.cast::<ID3D12CommandList>(), "copy list cast");
            let b = submitted(compute.list.cast::<ID3D12CommandList>(), "compute list cast");
            let c = submitted(direct.list.cast::<ID3D12CommandList>(), "direct list cast");
            copy_t.queue.ExecuteCommandLists(&[Some(a)]);
            submitted(copy_t.queue.Signal(&copy_t.fence, round), "COPY signal");
            submitted(compute_t.queue.Wait(&copy_t.fence, round), "COMPUTE waits COPY");
            compute_t.queue.ExecuteCommandLists(&[Some(b)]);
            submitted(compute_t.queue.Signal(&compute_t.fence, round), "COMPUTE signal");
            submitted(direct_t.queue.Wait(&compute_t.fence, round), "DIRECT waits COMPUTE");
            direct_t.queue.ExecuteCommandLists(&[Some(c)]);
            submitted(direct_t.queue.Signal(&direct_t.fence, round), "DIRECT signal");
            slot.round = round;
        }
        for slot in &mut slots { slot.retire(lanes, *event); }
        println!("native queue window={WINDOW}, rounds={ROUNDS}, elapsed_ms={:.3}", started.elapsed().as_secs_f64() * 1000.0);
        Ok(WORDS * ROUNDS as usize)
    }
}
