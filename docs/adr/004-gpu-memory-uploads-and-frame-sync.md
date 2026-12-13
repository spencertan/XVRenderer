---
status: proposed
date: 2026-12-13
decision-makers: XVRenderer maintainer
consulted: —
informed: XV engine consumers
---

# ADR-004: GPU memory management (VMA), staging/upload ring buffers & frames-in-flight synchronisation

## Context and Problem Statement

The Vulkan backend must allocate device memory, upload data from the CPU, recycle per-frame resources, and destroy resources safely while the GPU may still use them. All of this must also map onto a future Metal backend (`MTLHeap`, `MTLSharedEvent`) and a DX12 backend (D3D12MA, `ID3D12Fence`). Which allocator, upload strategy and CPU↔GPU synchronisation model should the RHI use?

## Decision Drivers

* Correct by construction: no use-after-free on the GPU, and no CPU overwrite of in-flight data.
* Simple: one synchronisation primitive and one counter concept across all backends.
* Fast enough for a scene renderer without micro-tuning: no per-draw allocations, and batched uploads.
* Debuggable: allocations are named, budgets are visible, and leaks are reported at shutdown.

## Considered Options

* **Allocator:** (A1) VMA · (A2) a custom sub-allocator · (A3) one `vkAllocateMemory` per resource
* **Sync:** (S1) a single per-queue **timeline semaphore** with `u64` tickets · (S2) binary fences per frame-in-flight
* **Uploads:** (U1) a per-frame **linear upload ring** + dedicated staging for large uploads · (U2) a staging buffer per upload · (U3) ReBAR/host-visible device-local only

## Decision Outcome

Chosen: **A1 + S1 + U1**.

### Memory: Vulkan Memory Allocator (VMA ≥ 3.1)

* One `VmaAllocator` per `VulkanDevice`, created with `VMA_ALLOCATOR_CREATE_EXT_MEMORY_BUDGET_BIT` (when `memoryBudget` is available), the Vulkan 1.3 function pointers taken from volk (`VmaVulkanFunctions` filled through `vmaImportVulkanFunctionsFromVolk`), and `BUFFER_DEVICE_ADDRESS_BIT` when that capability is enabled.
* The RHI `MemoryUsage` maps to VMA as follows:

| `RHI::MemoryUsage` | VMA | Typical use |
|---|---|---|
| `GpuOnly` | `AUTO_PREFER_DEVICE` | Textures, static vertex and index buffers, render targets (`DEDICATED_MEMORY_BIT` for RTs ≥ 16 MB) |
| `Upload` | `AUTO` + `HOST_ACCESS_SEQUENTIAL_WRITE_BIT` + `MAPPED_BIT` | Upload ring, staging, per-frame uniforms |
| `Readback` | `AUTO` + `HOST_ACCESS_RANDOM_BIT` + `MAPPED_BIT` | Screenshots, render-test capture, GPU timestamps |
| `Dynamic` | `AUTO` + `HOST_ACCESS_SEQUENTIAL_WRITE_BIT` + `HOST_ACCESS_ALLOW_TRANSFER_INSTEAD_BIT` | Frequently updated buffers. They take a ReBAR/UMA fast path where available, which includes Apple Silicon, where all memory is unified. |

* Every allocation gets `vmaSetAllocationName` and `VkDebugUtilsObjectNameInfoEXT` from `desc.debugName`.
* At shutdown: `vmaBuildStatsString` is logged at debug level, and **any live allocation fails tests** (leak gate, M5).
* Metal mapping later: `MTLHeap` + `MTLResourceStorageMode{Private,Shared}`. DX12 later: D3D12MA, which has the same author lineage and API style as VMA.

### Synchronisation: timeline semaphores & frame tickets

```
            CPU frame N (records)          GPU executes
  ticket:   ─────────────┬────────────────────────────────────────►
                     submit → signal graphicsTimeline = N+1
  BeginFrame(N+F):  wait  graphicsTimeline ≥ (N+F) − F + 1  (i.e. frame N done)
```

* Each queue owns one `VkSemaphore` of type `TIMELINE`, and one CPU-side counter `m_nextSignal`. Every `Submit` signals `++m_nextSignal` and returns a `SubmitTicket{queue, value}`.
* **Frames in flight `F` = 2** (configurable 1–3). `FrameContext[F]` holds the command pools, the upload-ring segment, descriptor/bind-group arenas and the retire ticket. `BeginFrame` waits on the CPU (`vkWaitSemaphores`) until the slot's previous ticket completes, then resets that slot's pools and arenas.
* **Swapchain** acquire and present still require **binary semaphores**: one `imageAvailable[F]` per frame slot, and one `renderFinished[imageCount]` **per swapchain image**. The latter avoids the known reuse hazard when presentation finishes out of order. `vkQueueSubmit2` waits on `imageAvailable` (stage `COLOR_ATTACHMENT_OUTPUT`), signals `renderFinished[imageIndex]` plus the timeline value.
* Where `VK_EXT_swapchain_maintenance1` is available, use present fences to recycle `renderFinished` semaphores. Otherwise use the per-image scheme.
* **Out of date or suboptimal**, and a framebuffer resize: `WaitIdle` on the graphics queue, recreate the swapchain with `oldSwapchain`, and push the old one to the deletion queue. Minimised windows (0×0 extent) skip `BeginFrame` and return `FrameStatus::Skipped`.
* Metal mapping: `MTLSharedEvent` with `signaledValue` gives the same `u64` semantics. DX12: `ID3D12Fence`, also with `u64` semantics.

### Deferred destruction (deletion queues)

* `Device::Destroy(h)` invalidates the handle's generation **immediately**, so further use asserts. It then pushes `{nativeObject(s), retireTicket = lastSubmittedTicket(queue) + 1}` onto a **deletion queue** (one per queue type, a `std::deque` under a mutex).
* `BeginFrame` (and `WaitIdle`) drain every entry whose `retireTicket ≤ completedValue(queue)` (`vkGetSemaphoreCounterValue`). Because tickets are monotonic, the queue is FIFO-ordered, so draining stops at the first incomplete entry.
* Cross-queue use (transfer → graphics): the destroy records the max of the tickets of the queues that touched the resource. Each `ResourcePool` slot tracks a `lastUsedTicket` per queue, updated on `Submit`.
* Device shutdown: `vkDeviceWaitIdle`, drain everything, then destroy the VMA allocator and assert zero live allocations.

### Uploads: per-frame linear ring + staging

| Path | When | Mechanism |
|---|---|---|
| **Upload ring** | ≤ 256 KiB per request (uniforms, small buffers, ImGui vertex and index data) | One persistently mapped `Upload` buffer of `F × 8 MiB` (configurable). Each frame owns a segment, with bump allocation and alignment to `max(minUniformBufferOffsetAlignment, optimalBufferCopyOffsetAlignment, 16)`. It returns `{BufferHandle, offset, std::span<std::byte> cpu}`. When a segment is exhausted, a transient overflow buffer is allocated and retired with the frame ticket, and a warning is logged once. |
| **Staging upload** | Large or one-off (textures, meshes at load) | `UploadContext` batches `CopyBufferToTexture`/`CopyBuffer` into one command list on the **transfer queue** if one exists, otherwise on graphics. It returns a `SubmitTicket`. The graphics queue waits on that ticket through the timeline value in `SubmitDesc::waits` (no binary semaphores). Staging buffers are destroyed through the deletion queue. |
| **Queue ownership** | Dedicated transfer queue | Release/acquire barrier pairs are recorded automatically by `UploadContext`. Resources default to `VK_SHARING_MODE_EXCLUSIVE`. Fallback: single-queue mode, where no ownership transfer is needed. |
| **Direct write** | `Dynamic` memory on UMA or ReBAR | `Map()` → write → no copy. Only for per-frame data that is fully rewritten each frame. |

### Consequences

* Good, because one `u64` ticket concept drives frames in flight, deletion, uploads and cross-queue waits, and it maps 1:1 onto Metal and DX12.
* Good, because VMA removes a whole class of memory-type and alignment bugs, and provides budget and leak reporting.
* Good, because the upload ring makes per-frame uniform and ImGui data allocation free (a pointer bump).
* Bad, because destruction latency is `F` frames plus the submission delay. Memory is reclaimed later than with an immediate free. This is acceptable.
* Bad, because binary semaphores for the swapchain remain a special case. They are isolated inside `VulkanSwapchain`.

### Confirmation

* Null-backend unit tests: deletion-queue ordering, the generation bump on `Destroy`, ring wrap-around and overflow, and ticket monotonicity under concurrent `Submit` (TSan job).
* The Vulkan render test "resize storm" (100 swapchain recreations), plus validation with sync validation: zero messages.
* The shutdown leak gate: zero live VMA allocations and zero live handles in every pool.

### Implementation notes (M2, 2026-12-13)

The decision stands. M2 implements it with these refinements, which are recorded here so later backends can match them:

* **Memory classes.** `Upload`, `Readback` and `Dynamic` *require* `HOST_VISIBLE | HOST_COHERENT` and are persistently mapped. The RHI has no `Flush`/`Invalidate`, so coherence is part of the contract. `Readback` prefers `HOST_CACHED`. `Dynamic` uses `AUTO_PREFER_DEVICE` (ReBAR/UMA when present) instead of `ALLOW_TRANSFER_INSTEAD`, because a transfer fallback would need the upload ring (M5). VMA gets `vkGetInstanceProcAddr`/`vkGetDeviceProcAddr` from volk and loads the rest itself (`VMA_DYNAMIC_VULKAN_FUNCTIONS`).
* **Attachments** (render targets, depth) always get `DEDICATED_MEMORY`, not only those ≥ 16 MB. This follows VMA's guidance and keeps resize churn out of the shared blocks.
* **Host visibility of GPU writes.** When a command list copies into a host-visible buffer, `End()` appends a `TRANSFER_WRITE → HOST_READ` barrier, so `MapBuffer` reads are valid once the ticket completes. Callers never write host barriers.
* **One queue in M2.** Every `QueueType` maps to the graphics queue. A dedicated transfer queue, ownership transfers and `UploadContext` arrive with the upload ring (M5). Initial data for `GpuOnly` buffers goes through a staging buffer and a copy on the graphics queue, followed by a global barrier. The staging buffer is retired through the deletion queue.
* **Acquire wait stage.** The frame's first `Submit` waits on `imageAvailable` at `COLOR_ATTACHMENT_OUTPUT | ALL_TRANSFER`, so a frame may also clear or copy into the backbuffer. The `Undefined`/`Present` → X barrier uses `ALL_COMMANDS` with no access as its source scope, which chains with that wait.
* **`renderFinished` is signalled by `EndFrame`** through an extra empty submit (it also bumps the timeline), not by the last user `Submit`. The application never has to declare which submit is last. If an acquire is never consumed by a submit, `EndFrame` waits on it with an empty submit, so the semaphore is never left signalled.
* **Swapchain recreation** idles the device (`vkDeviceWaitIdle`), builds with `oldSwapchain`, then destroys the old swapchain and its `renderFinished` semaphores at once. Because the device is idle they need no deletion queue. The cost is one stall per resize, which is acceptable. Tested with 200 recreations under sync validation. `VK_EXT_swapchain_maintenance1` present fences are still the planned upgrade.
* **Headless swapchain.** `SwapchainDesc::window = nullopt` uses `VK_EXT_headless_surface` when the instance offers it (Mesa does). The swapchain then runs on CI without a display. When the surface offers no sRGB format (Mesa's headless WSI exposes only UNORM), the backend falls back to an RHI-describable UNORM format and reports it at `Info`.

## Pros and Cons of the Options

### A2 custom sub-allocator / A3 one allocation per resource

* A2: Good for learning, bad because it means months of work to reach VMA's robustness.
* A3: Bad, because it quickly exceeds `maxMemoryAllocationCount` (often 4096) and is slow.

### S2 per-frame binary fences

* Good, because it is the familiar tutorial pattern.
* Bad, because it needs separate fences per frame and per upload, and cannot express "wait for upload N" across queues as cheaply. It does not map as cleanly to Metal and DX12 `u64` fences.

### U2 staging per upload / U3 host-visible only

* U2: Bad, because it means many small allocations and submits.
* U3: Bad, because ReBAR is not universal, and lavapipe and discrete GPUs without ReBAR would pay large penalties.

## More Information

* VMA docs: "Recommended usage patterns", "Choosing memory type".
* Vulkan guide: "Swapchain semaphore reuse" (the per-image `renderFinished` rationale).
* Revisit when async compute is added (third timeline), or when the bindless tier introduces update-after-bind arenas.
