# Native presentation slot ring

The existing opt-in VICTORY_PRESENT_QUEUE=1 path has two stand-in textures but previously shared one command allocator and list. It now has two independent allocator/list pairs, one per stand-in. The previous slot's exact fence ticket governs allocator reuse, so the next frame does not wait on the immediately preceding frame's copy solely to reuse the allocator. When the same texture is recycled, the main GPU queue waits on its prior copy's fence only if necessary. No CPU wait is introduced for the texture handoff. Resize and explicit presenter teardown drain the copy queue after the CPU present worker returns. The renderer never treats device-loss fence values as completion.

The new design keeps existing swap-chain ownership, present thread, texture count, fence signal order and default synchronous path. It adds one command allocator/list pair; memory usage and driver overlap need hardware measurement. No frame-generation multiplier, draw dropping, or FPS cap removal is claimed. The optional path is not made the default without hardware qualification.

Previous Windows CI showed the tracked debug scripts dbg2.ps1 and dbg3.ps1 had noncanonical line endings; they are normalized to LF in the Git blobs (the existing attributes still request CRLF checkout). This fixes that specific cause of dirty-check rejection, subject to validation on the next build.

The native D3D12 diagnostic additionally renders 32 offscreen textures using two DIRECT queues, two reused slots, per-slot allocator retirement and exact reverse/forward GPU waits. All 131,072 pixel values are checked against independent per-round readbacks after both queues drain. This tests the native texture handoff pattern, not DXGI presentation or displayed FPS.
