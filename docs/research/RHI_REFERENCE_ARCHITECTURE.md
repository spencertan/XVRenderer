# Reference Architecture & Ecosystem Research

This document surveys proven C++ RHI and Vulkan designs and derives the shape of **`XV::RHI`**: a lightweight, idiomatic C++23 RHI sized for a hobby-to-engine renderer, not for a commercial middleware product. The ADRs in `docs/adr/` record the decisions that follow from it.

> **Currency note.** Ecosystem facts (driver conformance, SDK contents, compiler support) are as understood in Dec 2026. Anything marked ⚠ *verify* must be checked against the current release notes before it is locked into CI.

---

## 1. Survey of reference RHIs

| Project | Resource model | Command recording | Barriers / state | Binding model | What we take | What we leave |
|---|---|---|---|---|---|---|
| **NVRHI** (NVIDIA) | Ref-counted interface pointers (`nvrhi::TextureHandle` = `RefCountPtr<ITexture>`) | Virtual `ICommandList`, immediate translation to native calls | **Automatic state tracking** per command list (`setTextureState`, `commitBarriers`), with explicit mode available | Binding layouts + binding sets (≈ descriptor set layouts + sets). Bindless layouts. | Binding *layout* vs *set* split. Thin virtual command list. Explicit-mode barriers. | Ref-counted COM-style pointers (atomic inc/dec on every bind, and ownership is hard to reason about). Implicit tracking as the default. |
| **Diligent Engine** | Ref-counted `IObject` (COM-like), `RefCntAutoPtr` | Device context (immediate + deferred) | `RESOURCE_STATE_TRANSITION_MODE_{TRANSITION,VERIFY,NONE}` | Shader Resource Binding objects, and variables classified **static / mutable / dynamic** by update frequency | Classify bindings by update frequency (→ set 0/1/2/3). A "verify" mode for debug builds. | A huge API surface, a GL/GLES heritage, and its own shader converter stack. |
| **Wicked Engine** | Value-type `GPUBuffer`/`Texture` holding `shared_ptr<void> internal_state` | `CommandList` is a tiny handle. Device methods take `CommandList cmd`. | Explicit `GPUBarrier` arrays, close to D3D12 | **Bindless-first** (descriptor indexing with resource and sampler heaps), plus a slot-based fallback | Explicit barrier arrays as the *primary* API. A bindless heap for materials and textures (later phase). | `shared_ptr` internal state. |
| **bgfx** | **Opaque 16-bit handles** (`TextureHandle{idx}`) | Encoder → sorted draw keys → backend replays | Fully implicit | Uniform and sampler slots, GL-style | Handles as the public currency. Cheap, POD, safe to store in ECS components. | A submission-sorting model that hides passes. Implicit everything, which fights explicit APIs. |
| **The Forge / Granite / SDL3 GPU** | Mixed. SDL_GPU uses opaque pointers with explicit release. | Pass-scoped encoders (render, compute, copy) | SDL_GPU: implicit, per pass "cycle" semantics | Fixed set-index convention per stage (SDL_GPU) | **Pass-scoped encoders** map cleanly onto Metal (`MTLRenderCommandEncoder`), DX12 and Vulkan dynamic rendering. Fixed set-index conventions. | — |
| **vk-bootstrap** | — | — | — | — | Instance and device selection with feature-struct chaining, queue discovery, initial swapchain creation. Removes about 1 k LOC of boilerplate. | Using it for the *steady-state* swapchain recreation path. We own that logic. |
| **VMA** | — | — | — | — | `vmaCreateBuffer`/`Image`, `VMA_MEMORY_USAGE_AUTO` + `HOST_ACCESS_*` flags, dedicated allocations for render targets, budget query (`VK_EXT_memory_budget`), defragmentation later | Its custom pools until profiling shows a need |

### 1.1 Vulkan 1.3 core features that make a modern RHI small

| Feature | Core since | Why it matters |
|---|---|---|
| **Dynamic rendering** (`vkCmdBeginRendering`) | 1.3 | No `VkRenderPass`/`VkFramebuffer` objects. The RHI's `BeginRenderPass(RenderPassDesc)` maps 1:1 to Vulkan, Metal (`MTLRenderPassDescriptor`) and D3D12 (`BeginRenderPass`). PSOs only need attachment *formats*. |
| **Synchronization2** (`vkCmdPipelineBarrier2`, `vkQueueSubmit2`) | 1.3 | Stage and access masks per barrier, a cleaner layout model (`ATTACHMENT_OPTIMAL`, `READ_ONLY_OPTIMAL`), and 64-bit flags. Almost a 1:1 model for D3D12 Enhanced Barriers. |
| **Timeline semaphores** | 1.2 | A single monotonically increasing `u64` per queue replaces per-frame fences. It drives the deletion queue and frames-in-flight (ADR‑004). |
| **Buffer device address** | 1.2 | GPU pointers. Optional in v1; enables bindless vertex pulling later. |
| **Descriptor indexing** (partial) | 1.2 (feature bits optional) | Bindless texture arrays. Gated by capability (ADR‑005). |
| **Maintenance4**, `LocalReadDynamicRendering` (1.4) | 1.3 / 1.4 | `maintenance4` gives `vkGetDeviceBufferMemoryRequirements` without creating an object. 1.4 features are **not** in the baseline. |

---

## 2. `XV::RHI` API design

### 2.1 Handle-based vs pointer-based resources: **generational handles**

```cpp
namespace XV::RHI {

// 64-bit typed handle: 32-bit slot index | 32-bit generation. POD, hashable, trivially copyable.
template <typename Tag>
struct Handle {
  u32 index      = u32_max;
  u32 generation = 0;
  [[nodiscard]] constexpr bool IsValid() const noexcept { return index != u32_max; }
  constexpr auto operator<=>(const Handle&) const = default;
};

using BufferHandle   = Handle<struct BufferTag>;
using TextureHandle  = Handle<struct TextureTag>;
using SamplerHandle  = Handle<struct SamplerTag>;
using ShaderHandle   = Handle<struct ShaderTag>;
using PipelineHandle = Handle<struct PipelineTag>;
using BindGroupHandle       = Handle<struct BindGroupTag>;
using BindGroupLayoutHandle = Handle<struct BindGroupLayoutTag>;

} // namespace XV::RHI
```

**Why handles over pointers?**

1. **Use-after-free detection:** a stale handle's generation mismatches in the backend's `ResourcePool<T>`, which raises a debug assert and returns a typed error in release. Dangling pointers give no such signal.
2. **Deferred destruction:** `Destroy(h)` only enqueues the handle (ADR‑004). The native object lives until the GPU timeline passes its retire value. With handles, the "who still references it" question goes away.
3. **Backend-neutral and serialisable:** handles fit in ECS components, render-graph nodes, and are safe to cross threads by value.
4. **No virtual calls per resource:** only the device and command list are polymorphic.

An opt-in RAII owner is provided for application code that wants scope-bound lifetimes:

```cpp
template <typename H>
class Unique {                // move-only, calls device.Destroy(h) in its destructor
  Device* m_device{}; H m_handle{};
public: /* … */ [[nodiscard]] H Get() const noexcept; H Release() noexcept;
};
```

### 2.2 Device & backend dispatch: **runtime-selected, virtual at coarse granularity**

```cpp
enum class Backend : u8 { Null, Vulkan, Metal /*future*/, D3D12 /*future*/ };

struct DeviceDesc {
  Backend backend = Backend::Vulkan;
  bool    enableValidation = XV_RHI_DEBUG_DEFAULT;
  bool    enableGpuMarkers = true;
  u32     framesInFlight   = 2;
  std::optional<NativeWindowHandle> window; // nullopt → headless/offscreen
};

[[nodiscard]] std::expected<std::unique_ptr<Device>, Error> CreateDevice(const DeviceDesc&);

class Device {                  // abstract; one concrete class per backend, marked `final`
public:
  virtual ~Device() = default;
  virtual std::expected<BufferHandle,  Error> CreateBuffer (const BufferDesc&,  std::span<const std::byte> initial = {}) = 0;
  virtual std::expected<TextureHandle, Error> CreateTexture(const TextureDesc&, std::span<const SubresourceData> initial = {}) = 0;
  virtual std::expected<PipelineHandle,Error> CreateGraphicsPipeline(const GraphicsPipelineDesc&) = 0;
  // … samplers, shaders, bind groups, swapchain
  virtual void Destroy(BufferHandle) = 0;   // deferred – see ADR-004
  // …
  virtual CommandList& BeginCommandList(QueueType = QueueType::Graphics) = 0;
  virtual SubmitTicket Submit(std::span<CommandList* const>, const SubmitDesc& = {}) = 0;
  virtual FrameContext BeginFrame(SwapchainHandle) = 0;
  virtual void EndFrame(SwapchainHandle) = 0;            // present
  virtual void WaitIdle() = 0;
  [[nodiscard]] virtual const Capabilities& GetCapabilities() const noexcept = 0;
};
```

* **Virtual dispatch** at the `Device`/`CommandList` level was chosen over templates/CRTP or link-time selection. Reasons: one binary can carry Null + Vulkan (+ Metal on Apple), tests can inject `NullDevice`, and the cost (an indirect call per command, about 1–2 ns) is noise next to driver work. Concrete classes are `final`, so LTO can devirtualise single-backend builds.
* **Compile-time availability** comes from CMake options `XV_RHI_ENABLE_{VULKAN,METAL,D3D12}`. `Backend::Null` is always built.
* **Errors:** `std::expected<T, RHI::Error>` on fallible creation paths. Recording commands is infallible (debug-asserts only). No exceptions cross the RHI boundary.

### 2.3 Command recording: **pass-scoped encoders on a thin virtual command list**

```cpp
class CommandList {
public:
  virtual void Barrier(std::span<const BufferBarrier>, std::span<const TextureBarrier>) = 0;

  virtual void BeginRenderPass(const RenderPassDesc&) = 0;   // → vkCmdBeginRendering / MTLRenderCommandEncoder / D3D12 BeginRenderPass
  virtual void EndRenderPass() = 0;
  virtual void SetPipeline(PipelineHandle) = 0;
  virtual void SetBindGroup(u32 set, BindGroupHandle, std::span<const u32> dynamicOffsets = {}) = 0;
  virtual void PushConstants(std::span<const std::byte>) = 0; // ≤ 128 B, see ADR-005
  virtual void SetViewport(const Viewport&) = 0;
  virtual void SetScissor(const Rect2D&) = 0;
  virtual void SetVertexBuffers(u32 first, std::span<const BufferBinding>) = 0;
  virtual void SetIndexBuffer(BufferBinding, IndexType) = 0;
  virtual void Draw(const DrawArgs&) = 0;
  virtual void DrawIndexed(const DrawIndexedArgs&) = 0;
  virtual void Dispatch(u32 x, u32 y, u32 z) = 0;
  virtual void CopyBuffer(BufferHandle src, BufferHandle dst, std::span<const BufferCopy>) = 0;
  virtual void CopyBufferToTexture(/*…*/) = 0;

  virtual void BeginDebugLabel(std::string_view, std::array<f32,4> color = {}) = 0;
  virtual void EndDebugLabel() = 0;
protected:
  ~CommandList() = default;     // owned by the Device's per-frame pool
};

// RAII helpers on top (non-virtual):
class [[nodiscard]] ScopedRenderPass { /* EndRenderPass in dtor */ };
class [[nodiscard]] ScopedDebugLabel { /* EndDebugLabel in dtor */ };
```

The design rules come straight from the Metal constraint: **draw, dispatch and copy calls are only legal inside their pass type.** Barriers are only legal *outside* render passes. These rules map cleanly onto Vulkan, which allows more, and onto Metal and D3D12, which allow less. The Null backend validates them in tests.

### 2.4 Explicit resource states & barriers: **sync2-shaped, coarse states**

```cpp
enum class ResourceState : u32 {        // a bitmask; usage flags at creation restrict legal states
  Undefined = 0, Common = 1<<0,
  VertexBuffer = 1<<1, IndexBuffer = 1<<2, UniformBuffer = 1<<3, IndirectArgument = 1<<4,
  ShaderResource = 1<<5, UnorderedAccess = 1<<6,
  RenderTarget = 1<<7, DepthWrite = 1<<8, DepthRead = 1<<9,
  CopySrc = 1<<10, CopyDst = 1<<11, Present = 1<<12,
};
struct TextureBarrier {
  TextureHandle texture; ResourceState before, after;
  SubresourceRange range = SubresourceRange::All();
  ShaderStageMask stagesBefore = ShaderStageMask::All, stagesAfter = ShaderStageMask::All; // narrow when known
};
```

* **Vulkan:** a table-driven `ResourceState → {VkPipelineStageFlags2, VkAccessFlags2, VkImageLayout}` mapping, then batched into one `vkCmdPipelineBarrier2`.
* **D3D12:** the same table maps onto Enhanced Barriers (`D3D12_BARRIER_SYNC/ACCESS/LAYOUT`), or legacy `D3D12_RESOURCE_STATES`.
* **Metal:** resources are hazard-tracked by default, so barriers are mostly no-ops. Untracked heap resources map to `memoryBarrier(scope:after:before:)` and fences between encoders.
* **Debug validation:** in `XV_RHI_DEBUG` builds the backend records each resource's last known state per command list, and asserts that `before` matches. This is Diligent's "verify mode", without the automatic transitions.
* **Later:** a small **render graph** in `xv_renderer` (not in the RHI) derives barriers automatically. The RHI stays explicit, so the graph is an optional layer, not a requirement.

### 2.5 Module boundaries

```
xv_platform      Window (GLFW), NativeWindowHandle, input events          (no graphics headers)
xv_rhi           Public API: handles, descriptors, Device, CommandList     (no backend headers, ever)
xv_rhi_null      Headless backend: validates usage, records a command log  (always built)
xv_rhi_vulkan    Vulkan 1.3 backend: volk, vk-bootstrap, VMA               (private headers only)
xv_rhi_metal     (future) Metal backend, Objective-C++ / metal-cpp
xv_shaders       Build-time Slang → SPIR-V (+MSL/DXIL later) + reflection codegen
xv_renderer      Scene renderer, ImGui renderer, render graph – uses xv_rhi only
apps/sandbox     Example application
tests/           Unit tests (Null backend) + render tests (Vulkan, lavapipe)
```

---

## 3. macOS compatibility

### 3.1 Driver landscape

| Driver | What it is | Status | Notes |
|---|---|---|---|
| **MoltenVK** | Khronos layered Vulkan-on-Metal translation. Ships in the LunarG macOS SDK. | Mature. Reports Vulkan 1.3 in recent SDKs ⚠ *verify per SDK*. A **portability** (non-conformant) implementation, so it requires `VK_KHR_portability_subset`. | Runs on Intel and Apple Silicon. Argument-buffer-backed descriptors (`MVK_CONFIG_USE_METAL_ARGUMENT_BUFFERS`). |
| **KosmicKrisp** | LunarG's Mesa-based Vulkan-on-Metal driver | Newer. Targets **Apple Silicon** and conformant Vulkan 1.3 ⚠ *verify minimum macOS version and SDK inclusion*. | It is a driver, not a layer, so behaviour is closer to native Vulkan. Treat it as the preferred driver where available, and MoltenVK as the fallback. |

**Engineering rule:** the code must be correct on *both* drivers, and it never branches on driver identity, only on queried capabilities. The instance always enables `VK_KHR_portability_enumeration` and sets `VK_INSTANCE_CREATE_ENUMERATE_PORTABILITY_BIT_KHR`. If the device advertises `VK_KHR_portability_subset`, the device enables it (spec-mandated) and records its feature struct in `Capabilities`.

### 3.2 Portable feature profile (summary; normative list in ADR‑003)

**Required:** Vulkan 1.3 core with `dynamicRendering`, `synchronization2`, `timelineSemaphore`, `maintenance4`, plus `VK_KHR_swapchain`.
**Forbidden in the baseline:** geometry shaders, tessellation, `shaderFloat64`, transform feedback, sparse resources, `wideLines`, `fillModeNonSolid`-dependent features. Also triangle fans, which `portability_subset.triangleFans` may lack. Also `imageViewFormatSwizzle`-dependent paths, and `events` (`vkCmdSetEvent`), which `portability_subset.events` may lack.
**Capability-gated (feature tiers):** descriptor indexing / bindless (`Tier::Bindless`), buffer device address, `shaderDrawParameters`, multi-draw-indirect counts, BC vs ASTC texture compression.

### 3.3 Descriptor limits & Metal argument buffers

Metal binds through **argument buffers**. MoltenVK maps each Vulkan descriptor set to one argument buffer, and its limits differ by tier and GPU family. The RHI therefore adopts a **budget below every target's minimum**, and the Vulkan backend asserts on device creation that the device meets it:

| Limit | XV budget | Rationale |
|---|---:|---|
| Bind groups (descriptor sets) per pipeline | **4** | Also matches WebGPU's default and Metal-backend layouts |
| Samplers per stage | **16** | Metal's classic per-stage sampler limit. Use immutable/static samplers for common cases. |
| Sampled textures per stage (non-bindless) | **128** | Metal per-stage texture slot limit (Apple GPUs) |
| Storage buffers per stage | **31** | Metal buffer-slot budget, minus vertex-buffer slots |
| Push constants | **128 B** | The Vulkan spec's guaranteed minimum. Maps to Metal `setBytes` and D3D12 root constants. |
| Bindless texture array (Tier::Bindless only) | **≤ 16 384**, runtime-clamped to `maxDescriptorSetUpdateAfterBindSampledImages` | Stays within Metal Tier‑2 argument-buffer resource limits with headroom |
| Vertex buffer bindings | **8** | Metal shares buffer slots with vertex buffers |

### 3.4 How a native Metal backend plugs in later

* `xv_rhi_metal` (Objective-C++ `.mm`, or `metal-cpp`) implements `Device` and `CommandList` as `final` classes. CMake enables it only `if(APPLE)`.
* **Surface:** `NativeWindowHandle::Cocoa{ NSWindow* }`. The backend attaches a `CAMetalLayer` to the window's `contentView`. This is why the platform layer must expose native handles (audit C7).
* **Shaders:** the same `.slang` sources compile to **MSL** (or the Metal IR library) offline. Reflection gives `[[buffer(n)]]`/`[[texture(n)]]` indices that match the bind-group layout (ADR‑005).
* **Barriers:** mostly no-ops, as above. **Render passes:** `BeginRenderPass` → `MTLRenderCommandEncoder`. **Copies:** `MTLBlitCommandEncoder`. The pass-scoped encoder rule (§2.3) guarantees the mapping exists.
* **Frames in flight:** `MTLSharedEvent` stands in for the timeline semaphore, with the same `u64` ticket semantics (ADR‑004).

---

## 4. Shader pipeline

| Option | SPIR-V | MSL | DXIL | Reflection | Verdict |
|---|---|---|---|---|---|
| GLSL + glslang (+ SPIRV-Cross for MSL) | ✅ | via SPIRV-Cross | via SPIRV-Cross → HLSL → DXC (lossy) | SPIRV-Reflect / SPIRV-Cross | Most mature for Vulkan, worst for DX12. GL-flavoured syntax. |
| HLSL + DXC (`-spirv`) (+ SPIRV-Cross for MSL) | ✅ | via SPIRV-Cross | ✅ native | DXC reflection / SPIRV-Reflect | Strong option for DX12. The SPIR-V path has some binding-annotation friction (`[[vk::binding]]`). |
| **Slang** (`slangc`, Khronos-hosted since 2024) | ✅ | ✅ native | ✅ native | ✅ rich API (parameter blocks, layouts) | **Selected.** One language, all three targets. Modules and generics. `ParameterBlock<T>` maps naturally onto bind groups. Ships in the Vulkan SDK. |

**Workflow (detail in ADR‑005):**

1. Shaders live in `shaders/*.slang`. One file can hold several entry points.
2. A CMake function `xv_add_shaders(TARGET … SOURCES …)` runs `slangc -target spirv -profile spirv_1_6 -fvk-use-entrypoint-name -O2 -g` (debug info in Debug builds, for RenderDoc source stepping). Later it also runs `-target metal` and `-target dxil` when those backends are enabled.
3. The **reflection step** (a small host tool, `xv_shader_reflect`, linked against the `slang` library) emits a JSON manifest per entry point: bind groups, bindings, types, push-constant ranges, vertex inputs and workgroup size. It also emits a generated C++ header with `constexpr` layout descriptors and `static_assert`-checked uniform struct sizes.
4. Artefacts are embedded as `constexpr std::array<u32,…>` with a generated `.cpp` for v1, which needs no runtime file I/O. A content-addressed on-disk cache comes later for hot reload.
5. **Runtime compilation** is out of scope for v1. A `ShaderHotReload` dev feature, linking `libslang` in Debug only, is a post-M5 candidate.

---

## 5. Cross-compiler & CI hygiene

### 5.1 Toolchain floor

| Compiler | Minimum | C++23 flag (CMake `CXX_STANDARD 23`, `CXX_EXTENSIONS OFF`) | Notes |
|---|---|---|---|
| GCC | **13** | `-std=c++23` | `std::expected` ✅, `std::to_underlying` ✅, `std::print` needs GCC 14 |
| Clang (libstdc++ or libc++) | **17** | `-std=c++23` | Older Clang only accepts `-std=c++2b`. CMake handles this. **With libstdc++ ≤ 14, `std::expected` needs Clang ≥ 19** (libstdc++ checks `__cpp_concepts >= 202002L`). Clang 17/18 must use libc++. |
| Apple Clang | **Xcode 16 (Apple Clang 16)** | `-std=c++23` / `-std=c++2b` (CMake picks) | libc++: `std::expected` ✅. Avoid `std::print`, `std::move_only_function`, `std::generator`, and C++20 modules. |
| MSVC | **VS 2022 17.10 (19.40)** | `/std:c++latest` (CMake's mapping), or `/std:c++23preview` on 17.13+ | Always add `/permissive- /Zc:__cplusplus /Zc:preprocessor /utf-8 /EHsc` |

**Portable C++23 subset allowed in the codebase:** `std::expected`, `std::span`, `std::to_underlying`, `std::byteswap`, `std::unreachable`, `if consteval`, `[[assume]]` (through a macro), `std::ranges` (excluding `std::views::zip`/`enumerate` until Apple libc++ catches up), `<bit>`, and `<format>` (`std::format`, which needs Apple Clang 15+). `std::flat_map`, `std::print` and `std::mdspan` are **disallowed** until all four standard libraries ship them. Deducing `this` is **disallowed** until the Apple Clang floor supports it uniformly. Clang-tidy and a CI matrix enforce this.

### 5.2 Warning sets

| Toolchain | Flags (Debug & Release; `-Werror`/`/WX` in CI only) |
|---|---|
| GCC / Clang / Apple Clang | `-Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wsign-conversion -Wnon-virtual-dtor -Wold-style-cast -Wcast-align -Woverloaded-virtual -Wnull-dereference -Wdouble-promotion -Wimplicit-fallthrough -Wformat=2` ; GCC adds `-Wduplicated-cond -Wduplicated-branches -Wlogical-op -Wuseless-cast` |
| MSVC | `/W4 /permissive- /w14242 /w14254 /w14263 /w14265 /w14287 /we4289 /w14296 /w14311 /w14545 /w14546 /w14547 /w14549 /w14555 /w14619 /w14640 /w14826 /w14905 /w14906 /w14928 /external:anglebrackets /external:W0` |

Third-party code is always included as `SYSTEM` (`/external:` on MSVC), so `-Werror` applies only to our code.

### 5.3 Sanitizers

| Sanitizer | Linux GCC/Clang | macOS Apple Clang | Windows MSVC | Notes |
|---|---|---|---|---|
| ASan + UBSan | ✅ CI | ✅ CI | ASan ✅ (`/fsanitize=address`), no UBSan | Vulkan ICDs (lavapipe) produce LSan noise. Ship `tools/sanitizers/lsan.supp` and suppress only `libvulkan_lvp`, `libLLVM` and `libvulkan`. |
| TSan | ✅ nightly (Null backend tests only) | ⚠ optional | ✗ | Drivers are not TSan-instrumented. Restrict to RHI-internal concurrency (deletion queue, upload ring). |
| MSan | ✗ (needs an instrumented libc++ and drivers) | ✗ | ✗ | Not worth the cost |

### 5.4 Vulkan SDK discovery

* `find_package(Vulkan 1.3 REQUIRED COMPONENTS glslangValidator)` (CMake ≥ 3.24 for components). It honours `VULKAN_SDK` on all platforms. On macOS, point `VULKAN_SDK` at `<sdk>/macOS`.
* `slangc` is found with `find_program(SLANGC slangc HINTS $ENV{VULKAN_SDK}/bin)`. If it is missing, `FetchContent` downloads a pinned Slang release archive for the host. The SHA256 is pinned.
* At runtime, volk loads `vulkan-1.dll`, `libvulkan.so.1` or `libvulkan.1.dylib`. On macOS the sandbox app ships the loader and the MoltenVK or KosmicKrisp ICD JSON in its bundle for distribution. In development it relies on the SDK's `setup-env.sh`.
* Linux CI does not need the LunarG SDK. It uses distro packages (`libvulkan-dev`, `vulkan-validationlayers`, `mesa-vulkan-drivers` for lavapipe, `glslang-tools`) plus the Slang release archive.
