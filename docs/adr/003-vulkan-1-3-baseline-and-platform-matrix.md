---
status: proposed
date: 2026-12-13
decision-makers: XVRenderer maintainer
consulted: —
informed: XV engine consumers
---

# ADR-003: Minimum Vulkan 1.3 baseline, extension requirements & cross-platform support matrix

## Context and Problem Statement

The Vulkan backend must run on Windows, Linux and macOS. On macOS, Vulkan is available only through translation to Metal, either **MoltenVK** (a portability-subset layered implementation) or LunarG's **KosmicKrisp** (a Mesa-based driver for Apple Silicon). Both differ from desktop drivers in features and limits. Which API version, features, extensions and limits are *required*, which are *optional* behind capability tiers, and which are *forbidden*?

## Decision Drivers

* The first triangle must work on all three OSes (M3 exit criterion).
* Use the Vulkan 1.3 core features that make the RHI small (dynamic rendering, sync2, timeline semaphores).
* Do not depend on anything Metal cannot express (geometry and tessellation shaders, some primitive topologies, events).
* Headless CI needs a software implementation (Mesa **lavapipe**, which is Vulkan 1.3 conformant).
* Keep a credible path to the Metal and DX12 backends (feature parity across backends).

## Considered Options

1. **Vulkan 1.3 core + a small required set + capability-gated tiers** (no 1.4 requirement)
2. **Vulkan 1.2 + extensions** (`KHR_dynamic_rendering`, `KHR_synchronization2` as extensions)
3. **Vulkan 1.4 baseline**

## Decision Outcome

Chosen option: **"1 — Vulkan 1.3 core baseline with capability tiers"**. It is the newest version that every target driver (recent NVIDIA, AMD and Intel desktop drivers, Mesa RADV, ANV and lavapipe, MoltenVK and KosmicKrisp) exposes. It also folds the essential extensions into core.

### Instance requirements

| Item | Required | Notes |
|---|---|---|
| `apiVersion` | `VK_API_VERSION_1_3` | Device selection rejects devices that report < 1.3 |
| `VK_KHR_surface` + the platform surface extension | When a window is present | Through `glfwGetRequiredInstanceExtensions`. Skipped for headless devices. |
| `VK_KHR_portability_enumeration` + `VK_INSTANCE_CREATE_ENUMERATE_PORTABILITY_BIT_KHR` | **When available** (always on macOS) | Required to enumerate MoltenVK |
| `VK_EXT_debug_utils` | Debug builds, and whenever validation or markers are enabled | Messenger → `XV::Log`, object names, labels |
| `VK_LAYER_KHRONOS_validation` | Debug builds + CI | Settings in §"Validation" |
| `VK_KHR_get_surface_capabilities2`, `VK_EXT_surface_maintenance1` | Optional | Better present-mode switching and resize handling where available |

### Device requirements (hard fail if missing)

| Feature / extension | Source |
|---|---|
| `dynamicRendering` | 1.3 core |
| `synchronization2` | 1.3 core |
| `timelineSemaphore` | 1.2 core |
| `maintenance4` | 1.3 core |
| `shaderDrawParameters` | 1.1 core feature. Needed for `SV_VertexID`/`BaseInstance` semantics from Slang. |
| `samplerAnisotropy` | 1.0 feature |
| `VK_KHR_swapchain` | When a window is present |
| `VK_KHR_portability_subset` | **Must be enabled if the device advertises it** (spec requirement). Its features are recorded into `Capabilities::portability`. |
| Graphics + present queue | A compute-capable graphics queue. A dedicated transfer queue is optional. |
| Limits ≥ XV budget | `maxBoundDescriptorSets ≥ 4`, `maxPerStageDescriptorSamplers ≥ 16`, `maxPerStageDescriptorSampledImages ≥ 128`, `maxPerStageDescriptorStorageBuffers ≥ 31`, `maxPushConstantsSize ≥ 128`, `maxVertexInputBindings ≥ 8`, `maxColorAttachments ≥ 8` |

### Capability tiers (optional, queried, never assumed)

| Tier / capability | Vulkan feature(s) | Used for | Fallback |
|---|---|---|---|
| `Tier::Bindless` | `descriptorIndexing` features: `runtimeDescriptorArray`, `descriptorBindingPartiallyBound`, `descriptorBindingSampledImageUpdateAfterBind`, `shaderSampledImageArrayNonUniformIndexing` | Material texture heap (post-M4) | Per-material bind groups (set 2) |
| `Capabilities::bufferDeviceAddress` | `bufferDeviceAddress` | GPU-driven vertex pulling (post-M5) | Classic vertex buffers |
| `Capabilities::drawIndirectCount` | `drawIndirectCount` | GPU culling | CPU culling |
| `Capabilities::textureCompressionBC` / `…ASTC_LDR` | `textureCompressionBC` / `textureCompressionASTC_LDR` | Compressed textures (libktx transcodes to the supported family) | RGBA8 |
| `Capabilities::memoryBudget` | `VK_EXT_memory_budget` | VMA budget and stats overlay | Heap size heuristics |
| `Capabilities::calibratedTimestamps` | `VK_KHR_calibrated_timestamps` | Tracy GPU zones | Timestamp queries only |

### Forbidden (in the RHI API and all shaders)

Geometry shaders · tessellation shaders · transform feedback · sparse binding/residency · `shaderFloat64` · `wideLines` · `largePoints` · `TRIANGLE_FAN` topology (`portability_subset.triangleFans`) · `vkCmdSetEvent`/`WaitEvents` (`portability_subset.events`; use sync2 pipeline barriers) · non-`IDENTITY` component swizzles on image views (`portability_subset.imageViewFormatSwizzle`) · separate stencil reference values for front and back faces (`portability_subset.separateStencilMaskRef`) · `samplerMipLodBias` · point-polygon fill mode. Where Slang can emit these, a CI check (`spirv-dis` + grep for `OpCapability Geometry|Tessellation|Float64`) fails the build.

### Cross-platform support matrix

| Platform | Arch | Driver(s) | Window system | CI role | Status target |
|---|---|---|---|---|---|
| **Windows 10 22H2+ / 11** | x64 | NVIDIA, AMD, Intel ICDs | Win32 (`VK_KHR_win32_surface`) | Build (MSVC + clang-cl), unit tests, Null backend, Vulkan smoke test (best effort, no GPU on hosted runners) | **Tier 1** |
| **Linux** (Ubuntu 24.04+, glibc 2.39) | x64 (+arm64 best-effort) | Mesa RADV, ANV, NVK; NVIDIA proprietary; **lavapipe in CI** | X11 + Wayland (GLFW 3.4 runtime selection) | Build (GCC + Clang), unit tests, **Vulkan render tests on lavapipe with validation (gating)**, sanitizers | **Tier 1** |
| **macOS 14+** | arm64 (Apple Silicon) | **KosmicKrisp** (preferred) ⚠ verify the minimum macOS; **MoltenVK** (fallback) | Cocoa / `CAMetalLayer` (`VK_EXT_metal_surface`) | Build (Apple Clang), unit tests, Vulkan smoke test on the hosted arm64 runner (paravirtual Metal, best effort) | **Tier 1 (build + tests), Tier 2 (GPU CI)** |
| macOS 13 / Intel Macs | x64 | MoltenVK only | Cocoa | Not in CI | **Tier 3: community** |
| Android / iOS | — | — | — | — | Out of scope |

**Tier 1:** a CI gate on every PR. **Tier 2:** CI runs, and a failure files an issue but does not block. **Tier 3:** expected to work, not tested.

### Validation configuration (Debug and CI)

* `VK_LAYER_KHRONOS_validation` with: core checks; **synchronization validation** (`validate_sync = true`); best-practices for vendor `ALL` in nightly runs only; GPU-assisted validation (`gpuav_enable = true`) in nightly runs on lavapipe only, because of its cost.
* Messages above `INFO` go to `XV::Log`. In CI the messenger callback **increments a counter**, and the test harness fails if the counter is non-zero at shutdown (zero-tolerance gate, M5).
* Settings ship as `tools/vk_layer_settings.txt`, and CI points `VK_LAYER_SETTINGS_PATH` at it.

### Consequences

* Good, because the RHI can rely on dynamic rendering, sync2 and timeline semaphores everywhere, which simplifies ADR‑001 and ADR‑004.
* Good, because the forbidden list keeps the Metal backend feasible and avoids portability-subset traps on macOS.
* Bad, because GPUs and drivers without Vulkan 1.3 are excluded (roughly pre-2016 hardware, and some old Android-class GPUs, which are out of scope anyway).
* Bad, because GPU-backed CI on Windows and macOS is best effort until self-hosted GPU runners exist.

### Confirmation

* `DeviceSelector` unit tests with fake `VkPhysicalDevice*Properties`, using a mock dispatch table: they verify the rejection reasons for each missing requirement.
* The Linux lavapipe job runs the full render-test suite with validation and sync validation, and must report zero messages.
* The SPIR-V capability check runs in the shader build step.

## Pros and Cons of the Options

### 1. Vulkan 1.3 core + tiers (chosen)

* Good, because it is the broadest baseline that still has the modern core features.
* Neutral, because 1.3 core still leaves descriptor indexing feature bits optional, so the bindless tier is needed.

### 2. Vulkan 1.2 + extensions

* Good, because it covers marginally more old drivers.
* Bad, because of more feature-chain plumbing and extension-vs-core divergence in code, for devices that are out of scope anyway.

### 3. Vulkan 1.4 baseline

* Good, because of push descriptors, `dynamicRenderingLocalRead` and maintenance5/6 in core.
* Bad, because it is not yet uniformly available on macOS translation layers and older desktop drivers ⚠ *verify*. Revisit in 2027.

## More Information

* Revisit this ADR when (a) KosmicKrisp and MoltenVK both report 1.4, or (b) the native Metal backend lands, so that MoltenVK support can drop to Tier 3.
* Research: `docs/research/RHI_REFERENCE_ARCHITECTURE.md` §3.
