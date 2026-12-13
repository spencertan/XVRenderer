---
status: proposed
date: 2026-12-13
decision-makers: XVRenderer maintainer
consulted: —
informed: XV engine consumers
---

# ADR-005: Shading language, SPIR-V compilation workflow & resource binding model

## Context and Problem Statement

The RHI needs shaders that target SPIR-V (Vulkan) now, and MSL (Metal) and DXIL (DX12) later. Pipeline layouts and bind-group layouts must be derived from the shaders, not hand-written in two places. The binding model must also fit within the macOS and Metal argument-buffer limits recorded in ADR‑003. Which language, which build-time workflow, and which binding model?

## Decision Drivers

* One shader source for SPIR-V, MSL and DXIL, with no lossy multi-hop translation.
* Reflection as the single source of truth for layouts, checked at build time.
* Offline compilation for v1: deterministic, no runtime compiler dependency, and fast start-up.
* A binding model that works on every Tier‑1 platform without the bindless tier, and can adopt bindless when the device supports it.
* Debuggable: source-level shader debugging in RenderDoc.

## Considered Options

* **Language:** (L1) **Slang** · (L2) HLSL + DXC (+ SPIRV-Cross for MSL) · (L3) GLSL + glslang (+ SPIRV-Cross)
* **Compilation:** (C1) **offline at build time** · (C2) at runtime with caching
* **Binding:** (B1) **frequency-based bind groups (descriptor sets)** · (B2) bindless-only · (B3) push descriptors / per-draw descriptor writes

## Decision Outcome

Chosen: **L1 Slang + C1 offline + B1 frequency-based bind groups, with an optional bindless material tier.**

### Shading language: Slang

* Native SPIR-V, Metal (MSL) and DXIL code generation from one source. A Khronos-hosted project that ships in the Vulkan SDK (`slangc`).
* `ParameterBlock<T>` maps 1:1 onto an RHI bind group (one descriptor set in Vulkan, one argument buffer in Metal, one descriptor table in DX12).
* Modules (`import`) and generics replace preprocessor-heavy GLSL includes.
* **Coding conventions:** matrices are **column-major** (Slang `-matrix-layout-column-major`). This matches GLM's memory layout, so CPU matrices are uploaded with no transpose. Row-major was rejected because it needs a transpose at every upload site. Clip space is Y-up with depth 0..1 (ADR‑003 / audit §3). Reverse-Z is the default for perspective passes.

### Compilation workflow (offline, CMake-driven)

```text
shaders/**/*.slang
   │  xv_add_shaders(target SOURCES … ENTRY_POINTS …)          (cmake/Shaders.cmake)
   ▼
slangc -target spirv -profile spirv_1_6 -fvk-use-entrypoint-name
       -matrix-layout-column-major -O2 [-g -O0 in Debug]
       -o build/shaders/<name>.spv  -reflection-json build/shaders/<name>.refl.json
   │
   ├─► spirv-val --target-env vulkan1.3               (fail build on error)
   ├─► forbidden-capability check (ADR-003)          (spirv-dis | grep)
   ├─► xv_shader_reflect  → generated/<name>.layout.hpp  (constexpr BindGroupLayoutDesc[],
   │                                                       push-constant size, vertex inputs,
   │                                                       static_assert(sizeof(CppStruct)==…))
   └─► xv_embed           → generated/<name>.spv.cpp     (constexpr std::array<u32, N>)
(future) -target metal  → .metal / .metallib     -target dxil → .dxil   (same reflection JSON)
```

* `slangc` is located through `find_program(... HINTS $ENV{VULKAN_SDK}/bin)`. Otherwise a pinned Slang release is downloaded per host OS (with a SHA256 check). The minimum Slang version is pinned in `cmake/Versions.cmake`.
* Dependency scanning: `slangc -depfile` feeds `add_custom_command(DEPFILE …)`, so editing an imported module rebuilds its dependents (Ninja and Makefiles; on Visual Studio generators this needs CMake ≥ 3.21).
* **Runtime compilation is out of scope for v1.** Hot reload, linking `libslang` in Debug only, is a post-M5 candidate.

### Binding model: frequency-based bind groups

| Set / bind group | Frequency | Contents (typical) | Allocation |
|---|---|---|---|
| **0 — Frame** | Once per frame | Camera, time, lights UBO, shadow maps, global samplers (immutable) | Per-frame arena, reset at `BeginFrame` |
| **1 — Pass** | Once per render pass | Pass constants, G-buffer/attachment inputs | Per-frame arena |
| **2 — Material** | Per material (persistent) | Albedo/normal/MR textures, material UBO | Persistent pool; created at load, deferred-destroyed |
| **3 — Draw / Object** | Per draw (optional) | Dynamic-offset UBO slice into the upload ring | One `BindGroup` with a dynamic offset |
| **Push constants** | Per draw | ≤ 128 B: object index, material index, flags | `PushConstants()` |

* **Descriptor management (Vulkan):** per-frame `VkDescriptorPool` arenas with a growable list of pools sized from the reflected layouts. They are reset wholesale on frame reuse, so there is no per-set free. Persistent bind groups (set 2) come from a separate pool list with `FREE_DESCRIPTOR_SET_BIT`, and are freed through the deletion queue.
* **Layouts** come from reflection. `Device::CreateGraphicsPipeline` takes the generated `BindGroupLayoutDesc[]`. Layouts are **hash-consed** (deduplicated by content hash), so pipelines that share set 0 and 1 share `VkDescriptorSetLayout` objects and stay compatible for set binding across pipeline switches.
* **Immutable samplers** for common states (linear/clamp, linear/repeat, aniso/repeat, point/clamp, shadow compare). They stay within the ADR‑003 budget of 16 samplers per stage.
* **Bindless tier (optional, `Tier::Bindless`, post-M4):** set 2 is replaced by a global `Texture2D[]` heap (update-after-bind, partially bound, ≤ 16 384 entries) plus a material SSBO. Materials then use a push-constant index. Slang code selects the path through a `#if XV_BINDLESS` specialisation constant or module variant, and the reflection manifest records both layouts.
* **Metal mapping:** each set maps to an argument buffer at `[[buffer(n)]]` with Tier-2 argument buffers. Push constants map to `setVertexBytes`/`setFragmentBytes`. **DX12:** each set maps to a root descriptor table, and push constants map to root constants.

### Consequences

* Good, because one language reaches all three backends with first-party code generation, and reflection removes hand-maintained layouts.
* Good, because frequency-based sets minimise rebinding, map to all target APIs, and fit within macOS limits without bindless.
* Good, because the offline build catches shader errors, invalid SPIR-V and forbidden capabilities at compile time.
* Bad, because Slang is younger than glslang and DXC. Mitigation: pin the version, run `spirv-val` on every output, and keep the shader corpus small. GLSL can be adopted later through Slang's partial GLSL compatibility if needed.
* Bad, because offline compilation slows the shader iteration loop. This is mitigated later by hot reload.

### Confirmation

* Build fails on: `slangc` errors, `spirv-val` errors, forbidden SPIR-V capabilities, or a reflected-size mismatch with a C++ struct (`static_assert`).
* A render test (M3) draws with a non-symmetric translation matrix uploaded from GLM and checks the pixel position. Matrix-layout flag semantics differ between Slang, HLSL and GLSL, so the convention is verified on the GPU, not assumed.
* Null-backend tests assert that `CreateGraphicsPipeline` rejects layouts that exceed the ADR‑003 budget.
* RenderDoc capture in M5 shows Slang source for the triangle and scene shaders in Debug builds.

## Pros and Cons of the Options

### L2 HLSL + DXC

* Good, because it is the industry-standard language and the best DX12 path.
* Bad, because MSL needs SPIRV-Cross (a two-hop translation). Vulkan binding annotations are verbose, and reflection must be reconciled across two tools.

### L3 GLSL + glslang

* Good, because it is the most mature Vulkan toolchain.
* Bad, because there is no native MSL or DXIL output, and the GL heritage conflicts with the clean-break spirit.

### C2 runtime compilation

* Good, because of fast iteration.
* Bad, because it is a large runtime dependency, start-up hitches, and errors at run time instead of build time. Deferred to a debug-only feature.

### B2 bindless-only

* Good, because it is the simplest CPU path and the most flexible.
* Bad, because it is not guaranteed on all Tier-1 targets and needs careful Metal limits. It remains an optional tier.

### B3 push descriptors / per-draw writes

* Good, because it is simple.
* Bad, because `VK_KHR_push_descriptor` is only core in 1.4, and it has a per-draw CPU cost.

## More Information

* Slang user guide: "Parameter blocks", "Reflection API", "SPIR-V target specific".
* Revisit when the Metal backend begins, to validate argument-buffer mapping of sets 0–3, and when shader hot reload is requested.
