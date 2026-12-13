---
status: proposed
date: 2026-12-13
decision-makers: XVRenderer maintainer
consulted: —
informed: XV engine consumers
---

# ADR-001: Multi-backend RHI architecture over a Vulkan-only renderer

## Context and Problem Statement

XVRenderer is the rendering library of the XV engine. The locked constraints require Windows, Linux and macOS support, Vulkan 1.3 first, and later portability to Metal and DirectX 12. The current code base has no renderer: `Renderer.h` is empty, and the only public type (`Window`) leaks GLFW and Vulkan headers (audit C1–C5).

How should rendering code be structured so that a Vulkan backend can ship first without locking the engine to Vulkan? The structure must stay small enough for one maintainer.

## Decision Drivers

* **Portability:** Metal and DX12 must be addable without rewriting renderer or application code.
* **Small surface:** one maintainer. Every abstraction must pay for itself.
* **Testability:** CI must run unit tests with no GPU.
* **Debuggability:** use-after-free and wrong-state bugs should be caught at the RHI boundary, before they reach the validation layers.
* **Modern explicit APIs:** the abstraction should look like Vulkan 1.3, Metal and D3D12 (explicit passes, PSOs, barriers), not like OpenGL.

## Considered Options

1. **Vulkan-only renderer** (direct `vk*` calls from the renderer, perhaps with Vulkan-Hpp RAII)
2. **Thin multi-backend RHI**: typed generational handles, a virtual `Device`/`CommandList`, explicit barriers, pass-scoped encoders
3. **Adopt an existing RHI** (NVRHI, Diligent, bgfx or SDL3 GPU) as a dependency
4. **Heavy RHI with automatic state tracking and a mandatory render graph**

## Decision Outcome

Chosen option: **"2 — Thin multi-backend RHI"**, because it is the only option that satisfies the portability constraint and keeps a GPU-free test path (Null backend), without importing a large third-party API surface or an opinionated frame model.

### Design summary

| Aspect | Decision |
|---|---|
| **Abstraction granularity** | About Vulkan 1.3 / Metal 3 / D3D12 level: `Buffer`, `Texture`, `TextureView` (implicit default view), `Sampler`, `Shader`, `GraphicsPipeline`/`ComputePipeline` (full PSOs), `BindGroupLayout`/`BindGroup`, `Swapchain`, `CommandList`, `Device`. *No* GL-style mutable state, *no* `VkRenderPass`/framebuffer objects (dynamic rendering), and *no* implicit transitions. |
| **Resource identity** | `Handle<Tag>{u32 index; u32 generation}`: POD, 8 bytes, typed per resource kind. Backends store native objects in a `ResourcePool<T>` (slot map). A stale handle fails the generation check. |
| **Handle lifetime** | Created by `Device::Create*` (returns `std::expected<Handle, Error>`) and released by `Device::Destroy(handle)`. **Destruction is deferred** until the GPU timeline passes the submission that last used the handle (ADR‑004). The optional `RHI::Unique<H>` RAII wrapper is move-only and calls `Destroy` in its destructor. |
| **Backend dispatch** | Runtime-selected `Backend` enum → `CreateDevice(desc)` factory. `Device` and `CommandList` are abstract classes, and each backend implements them as `final` classes. Virtual calls happen per command, never per resource. CMake options decide which backends are *compiled*. `Null` is always compiled. |
| **Command recording** | One `CommandList` per thread per frame, from per-frame pools owned by the device. Render, compute and copy work happens within **pass scopes** (`BeginRenderPass`/`EndRenderPass`). Barriers are only legal *between* passes, which is the strictest mapping that works on Metal. |
| **State transitions** | **Explicit** `Barrier(bufferBarriers, textureBarriers)` with a coarse `ResourceState` bitmask (sync2-shaped). Debug builds track the last known state and assert that `before` matches. A future render graph in `xv_renderer` derives barriers automatically, *above* the RHI. |
| **Errors** | `std::expected<T, RHI::Error>` on creation. Recording APIs are `noexcept` with debug asserts. Device-lost surfaces as `Error::DeviceLost` from `BeginFrame`/`Submit`. |
| **Header hygiene** | `include/xv/rhi/*.hpp` must not include any backend or platform headers. CI enforces this with a header-isolation test that compiles each public header alone, with no Vulkan include paths. |
| **Threading** | `Device` creation, destruction and submission are thread-safe (internal mutex on pools and the deletion queue). `CommandList` recording is single-threaded per list. Swapchain operations happen on the main thread only. |

### Consequences

* Good, because renderer, ImGui and app code depend only on `xv_rhi`, so Metal and DX12 become additive backends.
* Good, because the Null backend gives fast, deterministic unit tests of renderer logic and RHI usage rules, with no GPU in CI.
* Good, because generational handles catch use-after-free bugs cheaply and make deferred destruction trivial.
* Good, because explicit barriers keep performance predictable and match how all three target APIs work.
* Bad, because the RHI must be designed and maintained in-house: about 3–5 k LOC for the core and the Vulkan backend.
* Bad, because explicit barriers add burden to renderer authors until the render graph exists. Debug state tracking reduces the risk.
* Bad, because the virtual dispatch adds a small per-command cost. It is negligible next to driver cost, and devirtualised by `final` + LTO in single-backend builds.

### Confirmation

* A CI header-isolation target: every `include/xv/rhi/*.hpp` compiles standalone with no Vulkan or GLFW include directories.
* A CMake dependency check: `xv_renderer` links `xv_rhi` only, and must not link `xv_rhi_vulkan` (asserted in `tests/cmake/LinkGraph.cmake`).
* The same renderer test suite passes on the Null backend (always) and on Vulkan with lavapipe (Linux CI).
* Code review checklist item: "no `vk*`/`Vk*` identifiers outside `src/rhi_vulkan/`" (a grep gate in CI).

## Pros and Cons of the Options

### 1. Vulkan-only renderer

* Good, because there is no abstraction cost and the fastest first triangle.
* Bad, because it violates the locked constraint (Metal and DX12 portability). Adding Metal later means rewriting every renderer call site.
* Bad, because it cannot unit-test renderer logic without a GPU.

### 2. Thin multi-backend RHI (chosen)

* Good, because of the portability, testability and debug benefits above.
* Neutral, because it needs upfront API design. This is mitigated by copying proven shapes (NVRHI binding layouts, Wicked's explicit barriers, bgfx-style handles).
* Bad, because of the in-house maintenance cost.

### 3. Adopt an existing RHI

* Good, because it is mature and already multi-backend.
* Bad, because NVRHI has no Metal backend, Diligent is very large with a GL heritage, bgfx's implicit submission model fights explicit control, and SDL3 GPU hides barriers and has its own shader-format expectations. Each would also displace the learning goal stated in the README.
* Bad, because of the third-party API churn risk at the core of the engine.

### 4. Heavy RHI with automatic tracking and a mandatory render graph

* Good, because it is the most ergonomic for renderer authors.
* Bad, because it is the largest implementation and hides costs. The render graph is better added later as an optional layer on top of option 2.

## More Information

* Research and API sketches: `docs/research/RHI_REFERENCE_ARCHITECTURE.md` §2.
* Revisit when the Metal backend starts (M6+). Confirm that the pass-scoped encoder and barrier rules held up without special cases.
