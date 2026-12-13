# XVRenderer — Vulkan RHI Engineering Playbook

> **Read first:** [Codebase audit](audit/CODEBASE_AUDIT.md) · [Reference architecture research](research/RHI_REFERENCE_ARCHITECTURE.md) · [ADRs](adr/README.md)
>
> **Key audit finding.** The repository contains **no OpenGL renderer**. It is a 2022 Premake scaffold: a GLFW `Window` with defects, an empty `Renderer.h`, Windows-only binaries, and vendored GLM. The "clean break" therefore removes that scaffold (ADR‑002). "OpenGL feature parity" in M4 is replaced by the explicitly defined **Reference Scene Feature Set** (§4.4).

**Locked constraints:** C++23 · CMake · GCC / Clang / Apple Clang / MSVC · Windows, Linux, macOS · multi-backend RHI with Vulkan 1.3 first · clean break, no OpenGL ever.

---

## 1. Target repository layout

```text
XVRenderer/
├── CMakeLists.txt                 # top-level: options, subdirs, install/export
├── CMakePresets.json              # {linux,macos,windows}-{gcc,clang,appleclang,msvc}-{debug,release,asan}
├── cmake/
│   ├── CompilerWarnings.cmake     # xv_set_warnings(target)  (research §5.2)
│   ├── Sanitizers.cmake           # XV_SANITIZE=address;undefined | thread
│   ├── Dependencies.cmake         # FetchContent pins (GLFW, GLM, volk, vk-bootstrap, VMA, ImGui, Catch2, stb, fastgltf, spdlog)
│   ├── Versions.cmake             # minimum Vulkan SDK / Slang / compiler versions
│   └── Shaders.cmake              # xv_add_shaders()  (ADR-005)
├── include/xv/
│   ├── platform/  Window.hpp  NativeWindowHandle.hpp  Event.hpp
│   ├── rhi/       Handle.hpp  Types.hpp  Desc.hpp  Device.hpp  CommandList.hpp  Capabilities.hpp  Error.hpp  Unique.hpp
│   └── renderer/  Renderer.hpp  ImGuiRenderer.hpp  Camera.hpp  Mesh.hpp  Material.hpp
├── src/
│   ├── platform/      Window_glfw.cpp
│   ├── rhi/           Device.cpp (factory), Validation.cpp (shared usage checks)
│   ├── rhi_null/      NullDevice.cpp  NullCommandList.cpp  CommandLog.hpp
│   ├── rhi_vulkan/    VkDevice.cpp VkCommandList.cpp VkSwapchain.cpp VkResources.cpp
│   │                  VkBarriers.cpp VkDescriptors.cpp VkUpload.cpp VkDeletionQueue.cpp VkDebug.cpp
│   └── renderer/      Renderer.cpp  ImGuiRenderer.cpp  SceneLoader.cpp
├── shaders/           common.slang  triangle.slang  mesh.slang  imgui.slang  fullscreen.slang
├── tools/
│   ├── shader_reflect/            # xv_shader_reflect (host tool, links libslang)
│   ├── vk_layer_settings.txt
│   ├── sanitizers/lsan.supp
│   └── ci/forbidden_api.sh        # ADR-002 T5 gate
├── apps/sandbox/      main.cpp     # windowed demo, --backend=null|vulkan, --headless, --frames=N
├── tests/
│   ├── unit/          (Catch2, Null backend, no GPU)
│   ├── render/        (Vulkan, lavapipe; golden-image compares)
│   └── golden/        *.png reference images
├── docs/  (this playbook, adr/, audit/, research/)
└── Dep/XVUtilities    (submodule, after portability fixes)
```

**Naming:** keep the existing project style: namespace `XV`, `PascalCase` types and methods, and `m_` members. New sub-namespaces are `XV::Platform`, `XV::RHI`, `XV::RHI::Vulkan`, `XV::RHI::Null` and `XV::Render`.

---

## 2. System architecture

### 2.1 Module boundaries & dependency rules

```mermaid
flowchart TB
  subgraph App["Application layer"]
    Sandbox["apps/sandbox"]
    Tests["tests/unit · tests/render"]
  end

  subgraph Engine["Engine rendering layer (backend-agnostic)"]
    Renderer["xv_renderer<br/>Scene renderer · ImGui renderer · (future) render graph"]
  end

  subgraph RHIPublic["xv_rhi — public API (no backend headers)"]
    Handles["Handle&lt;Tag&gt; · Desc structs · ResourceState"]
    DeviceIF["Device (abstract)"]
    CmdIF["CommandList (abstract)"]
    Caps["Capabilities · Error · Unique&lt;H&gt;"]
  end

  subgraph Backends["Backends (private implementation)"]
    Null["xv_rhi_null<br/>validation + CommandLog"]
    VK["xv_rhi_vulkan<br/>volk · vk-bootstrap · VMA"]
    MTL["xv_rhi_metal (future)<br/>metal-cpp · CAMetalLayer"]
    DX["xv_rhi_d3d12 (future)<br/>D3D12MA"]
  end

  subgraph Platform["xv_platform"]
    Window["Window (GLFW, PIMPL)<br/>NativeWindowHandle · Events"]
  end

  subgraph Build["Build-time"]
    Slang["slangc → SPIR-V (+MSL/DXIL later)"]
    Reflect["xv_shader_reflect → *.layout.hpp"]
  end

  Util["XV::Utilities (Types, NonCopyable, Log)"]

  Sandbox --> Renderer
  Sandbox --> Window
  Tests --> Renderer
  Tests --> Null
  Renderer --> RHIPublic
  Renderer -. "generated layouts" .-> Reflect
  Slang --> Reflect
  Null --> RHIPublic
  VK --> RHIPublic
  MTL -.-> RHIPublic
  DX -.-> RHIPublic
  VK -- "surface via NativeWindowHandle" --> Window
  RHIPublic --> Util
  Platform --> Util

  classDef future stroke-dasharray: 5 5;
  class MTL,DX future;
```

**Enforced rules** (CI checks in parentheses):

1. `include/xv/rhi/**` includes no `vulkan`, `GLFW`, `Metal` or `d3d12` headers (header-isolation build).
2. `xv_renderer` links only `xv_rhi` (CMake link-graph test).
3. `vk*` / `Vk*` identifiers appear only under `src/rhi_vulkan/` (grep gate).
4. No OpenGL symbols or headers anywhere (forbidden-API gate, ADR‑002 T5).

### 2.2 Frame execution & command submission

```mermaid
sequenceDiagram
  autonumber
  participant App as Sandbox / Renderer
  participant Dev as RHI::Device (Vulkan)
  participant FC as FrameContext[i = frame % F]
  participant DQ as DeletionQueue
  participant SC as VulkanSwapchain
  participant Q as Graphics VkQueue
  participant TL as Timeline semaphore

  App->>Dev: BeginFrame(swapchain)
  Dev->>TL: vkWaitSemaphores(value ≥ FC.retireTicket)
  Dev->>FC: reset command pools, descriptor arenas, upload-ring segment
  Dev->>DQ: drain entries with retireTicket ≤ completedValue
  Dev->>SC: vkAcquireNextImageKHR(signal imageAvailable[i])
  alt OUT_OF_DATE / minimised
    SC-->>Dev: recreate (oldSwapchain → DQ) or FrameStatus::Skipped
  end
  Dev-->>App: FrameContext{ backbuffer TextureHandle, frameIndex }

  App->>Dev: BeginCommandList()
  App->>App: Barrier(backbuffer: Undefined→RenderTarget)
  App->>App: BeginRenderPass{color=backbuffer, depth} ... SetPipeline / SetBindGroup / Draw ... EndRenderPass
  App->>App: ImGuiRenderer::Render(cmd)
  App->>App: Barrier(backbuffer: RenderTarget→Present)

  App->>Dev: Submit([cmd])
  Dev->>Q: vkQueueSubmit2(wait imageAvailable[i] @COLOR_ATTACHMENT_OUTPUT,<br/>signal renderFinished[imageIndex], signal TL = ++next)
  Dev->>FC: retireTicket = next
  App->>Dev: EndFrame(swapchain)
  Dev->>SC: vkQueuePresentKHR(wait renderFinished[imageIndex])
  alt OUT_OF_DATE / SUBOPTIMAL / resize flag
    SC-->>Dev: mark for recreation at next BeginFrame
  end
```

### 2.3 Resource lifetime & deletion queues

```mermaid
stateDiagram-v2
  [*] --> Alive : Device Create returns Handle(index, gen)
  Alive --> Alive : used in CommandList, lastUsedTicket updated on Submit
  Alive --> PendingRetire : Device Destroy(h), gen++ so handle is stale, push entry with retire = max(lastUsedTicket) + 1
  PendingRetire --> PendingRetire : BeginFrame, completed < retire
  PendingRetire --> Freed : BeginFrame or WaitIdle, completed >= retire, vkDestroy + vmaFree, slot to free-list
  Freed --> [*]
  Alive --> LeakReported : Device shutdown with live handle
  LeakReported --> [*] : test failure (M5 gate)
```

```mermaid
flowchart LR
  subgraph Timeline["Graphics timeline (u64)"]
    T1["…41"] --> T2["42 ✓ completed"] --> T3["43 in flight"] --> T4["44 recording"]
  end
  subgraph DQ["DeletionQueue (FIFO by retire ticket)"]
    E1["tex#7 · retire 42"] --> E2["buf#3 · retire 43"] --> E3["swapchain(old) · retire 44"]
  end
  T2 -- "drain ≤ 42" --> E1
  E1 -. "freed" .-> X(("✔"))
  E2 -. "stop: 43 > 42" .-> Y(("⏸"))
```

### 2.4 Upload paths

```mermaid
flowchart LR
  CPU["CPU data"] -->|"≤ 256 KiB<br/>uniforms, ImGui"| Ring["Upload ring segment[i]<br/>(persistently mapped)"]
  Ring -->|"bind with offset / CopyBuffer"| GPU1["GPU reads in frame i"]
  CPU -->|"large / at load"| Staging["Staging buffer (Upload)"]
  Staging -->|"UploadContext on transfer queue<br/>→ SubmitTicket t"| GPUOnly["GpuOnly buffer / texture"]
  GPUOnly -->|"graphics Submit waits timeline ≥ t<br/>(+ ownership acquire barrier)"| GPU2["GPU reads"]
  Staging -->|"Destroy → retire at t"| DQ2["DeletionQueue"]
```

---

## 3. Engineering standards (apply from M1)

| Area | Standard |
|---|---|
| **CMake** | ≥ 3.25. Targets only (no global `include_directories`/`add_definitions`). `CXX_STANDARD 23`, `CXX_STANDARD_REQUIRED ON`, `CXX_EXTENSIONS OFF`. `CMAKE_EXPORT_COMPILE_COMMANDS ON`. Third-party code is `SYSTEM`. |
| **Options** | `XV_RHI_ENABLE_VULKAN` (ON), `XV_RHI_ENABLE_METAL` (OFF, Apple only), `XV_BUILD_TESTS` (ON when top-level), `XV_BUILD_SANDBOX`, `XV_WARNINGS_AS_ERRORS` (ON in CI), `XV_SANITIZE` |
| **Compiler floor** | GCC 13 · Clang 17 · Apple Clang 16 · MSVC 19.40 (research §5.1) |
| **Warnings** | Research §5.2 sets, with `-Werror`/`/WX` in CI |
| **Formatting / lint** | `.clang-format` matching the existing style (2-space indent, spaces inside parens as in `Window.cpp`). `clang-tidy` with `bugprone-*`, `performance-*`, `modernize-*` (minus trailing-return), `cppcoreguidelines-pro-type-member-init` and `readability-identifier-naming`. |
| **Error handling** | `std::expected` at RHI creation boundaries. `XV_ASSERT` for programmer errors. No exceptions across the RHI. |
| **Logging** | `XV::Log` (spdlog) with `Core`, `RHI` and `VK` loggers. Validation messages go to the `VK` logger. |
| **Tests** | Catch2 v3 + CTest labels `unit`, `render` and `slow`. Every RHI rule has a Null-backend test. |
| **Commits** | One teardown or feature step per PR. Green on the full matrix before merge. |

### 3.1 CI matrix (GitHub Actions)

| Job | Runner | Compiler | Config | Runs |
|---|---|---|---|---|
| `lint` | ubuntu-24.04 | — | — | clang-format check, forbidden-API gate, `vk*` locality grep, header isolation |
| `linux-gcc` | ubuntu-24.04 | GCC 13/14 | Debug + Release | build, unit tests |
| `linux-clang-libcxx-asan` | ubuntu-24.04 | Clang 18 + libc++ | Debug, ASan + UBSan | build, unit tests, **render tests (lavapipe + validation)** from M3 |
| `linux-tsan` | ubuntu-24.04 | GCC 13 | Debug, TSan (no platform layer) | unit tests (push builds, not PRs) |
| `windows-msvc` | windows-2022 | MSVC 19.4x | Debug + Release (+ `/fsanitize=address` Debug) | build, unit tests, Vulkan smoke test (best effort) |
| `windows-clang-cl` | windows-2022 | clang-cl | Release | build only |
| `macos-appleclang` | macos-14/15 (arm64) | Apple Clang 16 | Debug (ASan + UBSan) + Release | build, unit tests, Vulkan smoke test on MoltenVK / KosmicKrisp (Tier 2, from M3) |

Linux packages: `libvulkan-dev vulkan-validationlayers mesa-vulkan-drivers spirv-tools xvfb libwayland-dev libxkbcommon-dev xorg-dev`. Slang comes from the pinned release archive. Windows and macOS install the LunarG SDK with a pinned version through a cached setup step.

---

## 4. Milestones (vertical slices)

Each milestone has **scope**, a **task checklist**, **exit criteria** (all must hold, and CI enforces the ones marked 🔒), and **risks**. Estimates assume one experienced engineer working part-time. Treat them as relative sizes.

```mermaid
gantt
  title XVRenderer RHI roadmap (relative sizing)
  dateFormat  YYYY-MM-DD
  axisFormat  %b
  section Foundation
  M1 Teardown + RHI skeleton + Null backend :m1, 2027-01-04, 4w
  section Vulkan
  M2 Core + swapchain + VMA + validation CI :m2, after m1, 4w
  M3 Shaders + PSOs + first triangle (3 OS)  :m3, after m2, 3w
  M4 Resources + scene parity + ImGui        :m4, after m3, 6w
  M5 Hardening + diagnostics + render CI     :m5, after m4, 3w
```

### 4.1 M1: Legacy teardown & RHI skeleton

**Goal:** the legacy scaffold is gone. CMake builds `xv_platform`, `xv_rhi` and `xv_rhi_null` on GCC, Clang, Apple Clang and MSVC, and unit tests pass. No GPU code yet. (ADR‑001, ADR‑002)

**Tasks**

- [ ] **T0 (deferred, see M1 outcome) – XVUtilities portability** (upstream repo): platform macros instead of `#error`, `XV_FORCEINLINE`, POSIX VM shim for `PinnedVector`, `Typename.h` Clang branch, include-path fixes, `CMakeLists.txt` with `XV::Utilities`. Then bump the submodule. *Fallback:* vendor a patched copy (ADR‑002).
- [x] **T1 – CMake skeleton:** top-level `CMakeLists.txt`, `CMakePresets.json`, `cmake/CompilerWarnings.cmake`, `cmake/Sanitizers.cmake`, `cmake/Dependencies.cmake` (FetchContent with pinned SHAs: GLFW 3.4, GLM 1.0.x, spdlog, Catch2 v3). CI workflow with the full matrix (§3.1) building a trivial `xv_core` + one test.
- [x] **T2 – Delete** `premake5.lua`, `Dep/glfw-3.3.7/` and `Dep/glm/`. Add `glm::glm` with `GLM_FORCE_DEPTH_ZERO_TO_ONE`, `GLM_FORCE_RADIANS` and `GLM_FORCE_SILENT_WARNINGS` on an `xv_math` INTERFACE target.
- [x] **T3 – Platform layer:** delete `Include/XVRenderer/{Renderer.h,Window.h}` and `Source/XVRenderer/Window.cpp`. Create `XV::Platform::Window`:
  - PIMPL. No GLFW or Vulkan in the header. Movable, non-copyable.
  - Fix D1 (init guard → a `GlfwContext` refcount with `glfwInit` on the first window), D3 (sane `WindowConfig` defaults: 1280×720, Windowed, visible, resizable), D4 (true borderless: monitor = null, undecorated, sized to the video mode), D7 (`GetFramebufferExtent()` from `glfwGetFramebufferSize`).
  - `GetNativeHandle() → NativeWindowHandle = std::variant<Win32{hwnd,hinstance}, X11{display,window}, Wayland{display,surface}, Cocoa{nsWindow}>`.
  - Events: `std::vector<Event> PollEvents()` with `Event = std::variant<Resize, Close, Key, MouseButton, MouseMove, Scroll, Focus, Drop, ContentScale>`. Engine key codes, not GLFW ones.
  - A `GetRequiredVulkanInstanceExtensions()` helper lives in `src/rhi_vulkan` (it calls `glfwGetRequiredInstanceExtensions`), *not* in the platform header.
- [x] **T4 – `xv_rhi` public API:** `Handle.hpp`, `Types.hpp` (formats, `ResourceState`, `ShaderStage`, `MemoryUsage`, usage flags as `enum class` + bitmask operators), `Desc.hpp` (Buffer, Texture, Sampler, Shader, GraphicsPipeline, ComputePipeline, BindGroupLayout, BindGroup, Swapchain, RenderPass), `Device.hpp`, `CommandList.hpp`, `Capabilities.hpp`, `Error.hpp`, `Unique.hpp`. Shapes as in research §2.
- [x] **T4b – `ResourcePool<T>`** (generational slot map) in `src/rhi/`, shared by all backends.
- [x] **T4c – `xv_rhi_null`:** full `Device`/`CommandList` implementation with CPU buffer storage, a `CommandLog`, usage-rule validation, timeline counter and deletion queue (ADR‑002 "Null RHI backend").
- [x] **T5 – CI gates:** `tools/ci/forbidden_api.sh`, header-isolation target (one TU per public header), `vk*` locality grep.
- [x] **T6 – README rewrite:** prerequisites, `cmake --preset …`, backend list, doc links.
- [x] **Tests (unit):** handle generation and staleness; `Unique<H>` move and destroy; deletion-queue FIFO and retire ordering; render-pass rule violations return `InvalidUsage`; barriers inside a pass are rejected; push constants > 128 B are rejected; bind-group-count > 4 is rejected; `WindowConfig` defaults.

**Exit criteria**

- 🔒 All §3.1 jobs are green, with `-Werror` and `/WX`.
- 🔒 `git ls-files` contains no `premake5.lua`, `Dep/glfw-3.3.7/`, `Dep/glm/`, or binary libraries.
- 🔒 The forbidden-API and header-isolation gates pass.
- 🔒 ≥ 30 Null-backend unit tests pass under ASan + UBSan.
- `apps/sandbox --backend=null --frames=10` runs headless and exits 0.

**M1 outcome (2026-12-13)**

All 🔒 exit criteria are met. GitHub Actions run [49064800561](https://github.com/spencertan/XVRenderer/actions/runs/49064800561) (commit `4833bf1`) is green on all 7 jobs: lint, linux-gcc, linux-gcc-asan, linux-clang-libcxx-asan, linux-tsan, windows-msvc (`/W4 /WX`, Debug + Release) and macos-appleclang (macos-15, ASan + UBSan). Local verification:

| Check | Result |
|---|---|
| GCC 13.3, `-Werror` (preset `ci`) | ✅ 55 unit tests + 1 smoke test pass. 1 display test skips with no display. |
| GCC 13.3 + ASan/UBSan (preset `ci-asan`) | ✅ all pass |
| Clang 18.1 + libc++ + ASan/UBSan, `-Werror` | ✅ all pass |
| GCC 13.3 + TSan (preset `tsan`, no platform layer) | ✅ all pass |
| Display tests under Xvfb (window creation, native handle, move) | ✅ 3/3. Sandbox windowed run: 30 frames, 0 validation errors, 0 leaks. |
| Forbidden-API gate | ✅ passes on the tree. A deliberately added `#include <GL/gl.h>` / `glClear` was rejected. |
| Header isolation (every `include/xv/**/*.hpp` alone, `xv_core` only) | ✅ |
| `clang-format` (new `.clang-format`, matches the original XV style) | ✅ |

Deviations from the plan, and why:

* **T0 deferred.** The XVUtilities fixes belong in its own repository, which was out of scope for this change. XVRenderer now consumes **only `XVUtilities/Types.h`**, which is portable. `Core.h`, `PinnedVector.h`, `Typename.h` and `Log.h` are no longer included anywhere, so the Windows-only code does not block Linux or macOS. T0 is still required before engine code adopts those headers.
* **spdlog not wired yet.** `XVUtilities/Log.h` uses relative include paths (audit §3.1). Until T0 lands, RHI diagnostics go through `DeviceDesc::messageCallback`, with stderr as the default.
* **Clang + libstdc++.** libstdc++ 13 only exposes `std::expected` when `__cpp_concepts >= 202002L`, and Clang reports that value only from version 19. Clang 17/18 builds therefore use **libc++** (CI job `linux-clang-libcxx-asan`). This also gives coverage close to Apple's standard library.
* **Swapchain images** are owned by their swapchain and excluded from `DeviceStats::liveTextures`. Destroying one directly is a validation error.
* **Per-pass graphics state.** `BeginRenderPass` resets the pipeline, bind groups and vertex/index buffers, and sets viewport and scissor to the render area. This is Metal's encoder model, written into the RHI contract (`CommandList.hpp`) and enforced by the Null backend.
* **Upstream GLFW leak.** A libX11 allocation on GLFW's no-display path is suppressed in `tools/sanitizers/lsan.supp`. That file suppresses third-party frames only.

**Risks:** a T0 upstream delay (vendor fallback). GLFW on headless CI (`xvfb-run`; window tests are labelled `display`).

---

### 4.2 M2: Vulkan core & swapchain

**Goal:** `xv_rhi_vulkan` creates an instance and device, allocates with VMA, owns a resizable swapchain, and **clears the backbuffer to a colour** every frame with validation enabled, on Windows, Linux and macOS. (ADR‑003, ADR‑004)

**Tasks**

- [x] Add `volk`, `vk-bootstrap` and `VulkanMemoryAllocator` to `Dependencies.cmake`. `find_package(Vulkan 1.3)` for headers and tools. `VK_NO_PROTOTYPES` on the backend target.
- [x] **Instance (`VkDevice.cpp`):** `vkb::InstanceBuilder` with `require_api_version(1,3,0)`, portability enumeration when present, `VK_EXT_debug_utils` + validation in Debug, and a messenger that routes to the `VK` logger and increments `ValidationStats`.
- [x] **Surface:** from `NativeWindowHandle`, using `glfwCreateWindowSurface` behind the backend or the native `vkCreate*SurfaceKHR`. Headless: no surface, no swapchain extension.
- [x] **Physical device selection:** `vkb::PhysicalDeviceSelector` with the 1.3 required features (`VkPhysicalDeviceVulkan13Features`: dynamicRendering, synchronization2, maintenance4; `…Vulkan12Features`: timelineSemaphore; `…Vulkan11Features`: shaderDrawParameters). Check limits against the ADR‑003 budget. Enable `VK_KHR_portability_subset` if advertised. Prefer discrete GPUs, with an override through the `XV_GPU_INDEX` env var. Log the rejection reasons.
- [x] **Queues:** graphics+present (required), dedicated transfer (optional), and `QueueType` mapping.
- [x] **VMA:** allocator creation (ADR‑004), and `CreateBuffer`/`CreateTexture` for the `GpuOnly`, `Upload` and `Readback` usages. Debug names on allocations and objects.
- [x] **Sync core:** timeline semaphore per queue, `SubmitTicket`, `FrameContext[F]`, `DeletionQueue`, `WaitIdle`.
- [x] **Swapchain (`VkSwapchain.cpp`):** format preference `B8G8R8A8_SRGB` → `R8G8B8A8_SRGB` → first available. Present mode `FIFO` by default, with `MAILBOX` opt-in. `minImageCount = max(caps.min+1, 3)` clamped. Binary semaphores per ADR‑004 (`renderFinished` per image). Recreation on OUT_OF_DATE, SUBOPTIMAL, a resize event or a 0×0 minimise. The old swapchain goes to the deletion queue.
- [x] **Command lists:** per-frame `VkCommandPool` per queue type and recording thread. `Barrier()` via the sync2 mapping table (`VkBarriers.cpp`) with batched `vkCmdPipelineBarrier2`. `BeginRenderPass` via `vkCmdBeginRendering` (clear-only for now). Debug labels via `vkCmdBeginDebugUtilsLabelEXT`.
- [x] **Sandbox:** `--backend=vulkan` clears to an animated colour. Handles resize and minimise.
- [x] **CI:** the Linux job installs lavapipe + validation layers and runs `sandbox --backend=vulkan --headless --frames=120` (headless: offscreen render target + readback; no surface). Validation-message counter = 0 at exit.

**Exit criteria**

- 🔒 The Linux lavapipe headless clear test passes with **zero validation messages, sync validation included**.
- 🔒 Unit tests for the `ResourceState` → sync2 mapping table (every state pair produces valid stage, access and layout combinations).
- A manual check on Windows (NVIDIA/AMD/Intel), Linux (Mesa) and macOS (MoltenVK and KosmicKrisp): a windowed clear, 200 resizes, minimise and restore, with no validation errors. Record a screenshot and `vulkaninfo --summary` in the PR.
- No `vk*` symbol outside `src/rhi_vulkan/` (gate).

**M2 outcome (2026-12-13)**

Both 🔒 exit criteria are met on Linux, and the locality gate passes. GitHub Actions run [49071246468](https://github.com/spencertan/XVRenderer/actions/runs/49071246468) (commit `9fb4d25`) is green on all 7 jobs. Every Linux job installs lavapipe and the validation layers, runs the `vulkan` tests, and then runs two steps that must not skip: the 120-frame headless gate and a 200-resize windowed storm under Xvfb. Windows (MSVC `/W4 /WX`) and macOS (Apple Clang + ASan) build the backend. Their Vulkan tests skip because the hosted runners have no Vulkan driver. Local verification (Ubuntu 24.04, Mesa lavapipe on LLVM 20, Khronos validation layer 1.3.275 with synchronization validation on):

| Check | Result |
|---|---|
| `xv_sandbox --backend=vulkan --headless --frames=120 --strict` | ✅ readback verified, 120 frames into a headless swapchain (`VK_EXT_headless_surface`), **0 validation errors and 0 warnings (core + sync)**, 0 live objects at exit |
| Windowed under Xvfb, `--resize-storm=200 --frames=260 --strict` | ✅ 200 resize requests, 200 swapchain recreations, 0 messages |
| `ResourceState` → sync2 mapping tests (`unit.vulkan.*`) | ✅ every single state per resource kind, every legal before/after pair, Undefined/Present rules, read-combine and write-exclusive rules, and the format table round-trip |
| Vulkan device tests (`vulkan.*`, 10 cases) | ✅ capabilities, buffer upload/copy/readback, `GpuOnly` initial data, texture round-trip (37×19, 2 mips), render-pass clear + readback, deferred deletion, usage errors, a headless swapchain with 200 recreations, timeline waits, samplers. Each case requires zero validation messages. |
| GCC 13.3, `-Werror` (preset `ci`) | ✅ 74/74 (`-LE display`), plus 3/3 display tests under Xvfb |
| GCC 13.3 + ASan/UBSan | ✅ 74/74, Vulkan tests included |
| Clang 18.1 + libc++ + ASan/UBSan, `-Werror` | ✅ 74/74, Vulkan tests included |
| GCC 13.3 + TSan | ✅ 74/74, Vulkan tests included. Reports inside lavapipe and the validation layer (uninstrumented worker threads) are suppressed in `tools/sanitizers/tsan.supp`, third-party modules only. |
| Forbidden-API gate, `clang-format` | ✅ |

What the M2 API and contract gained:

* **`CommandList::CopyTextureToBuffer`** (readback). This is the basis of the headless clear test and the M5 golden images. The Null backend validates it with the same block-aware region checks as `CopyBufferToTexture` (`ValidateBufferTextureCopy`).
* **Barrier state rules shared by every backend:** write states are exclusive, read states can be combined (`IsValidStateCombination`), and a buffer cannot be transitioned into `Undefined`.
* **`Window::SetSize`** (used by the resize storm). **`CocoaWindowHandle::metalLayer`**: the platform layer attaches a `CAMetalLayer` to the window's content view through the Objective‑C runtime. This keeps `.mm` files out of the build, and MoltenVK and KosmicKrisp both create the surface from that layer.

Deviations from the plan, and why (the ADR‑004 "Implementation notes (M2)" have details):

* **No `find_package(Vulkan)`.** Vulkan-Headers, volk, vk-bootstrap and VMA are fetched at pinned SHAs (SDK 1.3.296). The build needs no SDK, only a loader at run time, and the same tree builds on all three hosted CI images.
* **One queue.** Every `QueueType` runs on the graphics queue. The dedicated transfer queue moves to M5, together with the upload ring and `UploadContext`.
* **The old swapchain is not deferred.** Recreation idles the device first, so the old swapchain and its semaphores are destroyed at once.
* **Headless swapchain instead of "no surface".** Where `VK_EXT_headless_surface` exists (Mesa), headless runs still exercise acquire and present. Elsewhere the sandbox falls back to offscreen rendering only.
* **Warning exception:** `-Wno-missing-field-initializers` on `xv_rhi_vulkan` (GCC and Clang only). Vulkan structs are written with designated initialisers, and listing every `pNext` would obscure them.
* **Fixes found only in CI:** `<windows.h>` has to come before `vulkan_win32.h`. `XV_GPU_INDEX` is read through `_dupenv_s` on MSVC (C4996). The surface visitor no longer has an unreachable trailing return (C4702). On the hosted runners the loader leaks 128 bytes while probing an ICD in `vkCreateInstance`. The existing `leak:libvulkan.so` suppression covers it, and is now also passed to the sandbox steps that run outside ctest.
* **Pipelines, shaders and bind groups** return `Error::Unsupported` with a warning until M3 and M4.

Still open, and carried into M3: the **manual** windowed checks on Windows and macOS hardware (200 resizes, minimise and restore, screenshot and `vulkaninfo --summary`). CI only builds there, and the Vulkan tests skip because the hosted runners have no Vulkan driver. On Linux the same checks run under Xvfb in CI.

**Risks:** the macOS loader and ICD discovery (document `source $VULKAN_SDK/setup-env.sh`). Swapchain semaphore reuse validation errors (the per-image `renderFinished` scheme mitigates them). Wayland resize semantics (rely on the framebuffer-size events).

---

### 4.3 M3: Shaders, PSOs & first triangle

**Goal:** Slang shaders compile offline to SPIR-V with reflection. The RHI creates graphics pipelines for dynamic rendering. **A triangle renders on Windows, Linux and macOS.** (ADR‑005)

**Tasks**

- [ ] `cmake/Shaders.cmake`: `xv_add_shaders()` (find or download `slangc`, depfile, `spirv-val`, forbidden-capability check, embed as `constexpr std::array<u32,N>`).
- [ ] `tools/shader_reflect`: Slang reflection API → `*.refl.json` + `*.layout.hpp` (bind-group layouts, push-constant ranges, vertex inputs, `static_assert` struct sizes).
- [ ] RHI: `CreateShader(ShaderDesc{stage, bytecode span, entry})`, `CreateBindGroupLayout` (hash-consed), `CreateGraphicsPipeline(GraphicsPipelineDesc)` with vertex input layout, primitive topology (no fans), raster, depth-stencil, blend, **colour and depth attachment formats** (`VkPipelineRenderingCreateInfo`), and sample count. Dynamic state: viewport and scissor (always).
- [ ] Vulkan: a pipeline cache (`VkPipelineCache`) persisted to `cache/pipelines.bin` with header validation (vendor ID, device ID, UUID).
- [ ] Negative-height viewport in the Vulkan backend (Y-up NDC convention), covered by a test.
- [ ] `shaders/triangle.slang` (vertex colours from `SV_VertexID`, no vertex buffer). Then a vertex-buffer variant once `CreateBuffer` + the upload path work.
- [ ] Render test harness (`tests/render`): offscreen RGBA8 target → `Readback` buffer → PNG. Compare to `tests/golden/triangle.png` with a per-pixel tolerance (lavapipe is deterministic: tolerance ≤ 1/255; GPUs use a relaxed perceptual threshold).
- [ ] Matrix-convention render test (ADR‑005 confirmation).

**Exit criteria**

- 🔒 The `render/triangle` and `render/triangle_vb` golden tests pass on Linux lavapipe with zero validation messages.
- 🔒 The shader build fails on `spirv-val` errors and forbidden capabilities. This is proven by a deliberately broken shader in `tests/shaders_negative/`, which is expected to fail.
- The windowed triangle is verified on **Windows, Linux and macOS** (screenshots in the PR). macOS Vulkan smoke test in CI (Tier 2).
- The Null backend accepts the same pipeline descriptions (renderer code runs unchanged on both backends).

**Risks:** Slang version drift (pin it, and test a bump PR). Pipeline-cache incompatibility across drivers (validate the header, then discard).

---

### 4.4 M4: Resources, scene parity & ImGui

**Goal:** a complete resource model and the **Reference Scene Feature Set**, which replaces the non-existent "OpenGL parity" baseline (audit §0).

**Reference Scene Feature Set (definition of done)**

| # | Feature | Verified by |
|---|---|---|
| F1 | Indexed meshes loaded from glTF 2.0 (fastgltf): positions, normals, UV0, tangents | `render/scene_basic` golden |
| F2 | Textures: sRGB albedo, linear normal and metal-rough. Mip generation (blit chain on the graphics queue). Anisotropic sampling. | `render/textured_quad`, `render/mip_levels` goldens |
| F3 | Per-frame UBO (camera and lights, set 0), per-material bind groups (set 2), per-object push constants | Null-backend binding tests + golden |
| F4 | Depth buffer (`D32_SFLOAT`, reverse-Z), back-face culling | `render/depth_order` golden |
| F5 | Simple lighting: Lambert + Blinn-Phong, one directional and four point lights | `render/lit_scene` golden |
| F6 | MSAA 4× colour with resolve (`resolveMode` in dynamic rendering) | `render/msaa_edge` golden |
| F7 | Window resize, minimise, and DPI/content-scale changes | Manual + resize-storm test |
| F8 | Dear ImGui overlay rendered **through the RHI** (stats: frame time, VMA budget, draw count) | `render/imgui_overlay` golden (fixed UI state) |
| F9 | Uploads: upload ring for per-frame data, transfer-queue `UploadContext` for assets | Unit + render tests |
| F10 | Hot-path allocation-free frame after warm-up (no `vkAllocate*`/VMA calls per frame) | A counter assertion in a render test |

**Tasks**

- [ ] Buffers: usage flags (vertex, index, uniform, storage, indirect, copy src/dst), `Map`/`Unmap` for host-visible memory, `UploadContext` (ADR‑004) with queue-ownership transfer.
- [ ] Textures: 2D, 2D-array and cube. Mips. MSAA. Formats table (RHI `Format` → `VkFormat`, with block size, aspect and sRGB flags). Default views plus `CreateTextureView` for mip or layer subsets. Mip generation helper.
- [ ] Samplers: a desc → cache (deduplicated), plus the immutable sampler set (ADR‑005).
- [ ] Descriptors: per-frame arenas (sets 0, 1 and 3), persistent material pool (set 2), dynamic-offset UBO path from the upload ring.
- [ ] Debug state tracker: last known `ResourceState` per subresource range per command list, and assert `before` on `Barrier()` (Debug builds only).
- [ ] `xv_renderer`: `Renderer::Render(Scene&, Camera&, FrameContext&)`, `MeshCache`, `MaterialCache`, `TextureLoader` (stb_image; KTX2 via libktx as a stretch goal).
- [ ] `ImGuiRenderer` (about 300 LOC): font atlas texture, upload-ring vertex and index data, one PSO, scissor per draw command, `ImTextureID = TextureHandle` packed as `u64`. Input via `imgui_impl_glfw` (platform side only).
- [ ] Sandbox: loads `assets/sponza-lite.gltf` (or a CC0 test scene committed with Git LFS or downloaded at configure time), camera controls, ImGui stats panel.

**Exit criteria**

- 🔒 Every F1–F10 golden or unit test passes on Linux lavapipe with zero validation messages (sync validation on).
- 🔒 The renderer and ImGui code contain zero `#include` of backend headers (gate).
- The sandbox scene runs at ≥ 60 FPS at 1080p on mid-range hardware on all three OSes (manual, recorded in the PR).
- The same `tests/unit/renderer_*` tests pass on the Null backend.

**Risks:** descriptor-limit surprises on MoltenVK (the ADR‑003 budget is asserted at device creation). sRGB swapchain vs ImGui colour space (ImGui shader outputs linear, swapchain is sRGB; covered by a test). Asset licensing for golden scenes (CC0 only).

---

### 4.5 M5: Hardening & diagnostics

**Goal:** production-grade diagnostics, and CI gates that keep the backend clean.

**Tasks**

- [ ] **RenderDoc:** load `renderdoc_app.h` dynamically (`RENDERDOC_GetAPI`). Hotkey (F12) and `--capture-frame=N` CLI for programmatic captures. Debug builds compile shaders with `-g` for source-level debugging. Document the workflow in `docs/DEBUGGING.md`.
- [ ] **GPU debug markers:** `ScopedDebugLabel` on every renderer pass. `SetDebugName` for every handle (via `VK_EXT_debug_utils`). Labels show in RenderDoc, Nsight, RGP and Xcode (MoltenVK and KosmicKrisp forward labels to Metal).
- [ ] **GPU timing:** timestamp-query pool per frame, with results in the ImGui panel. Optional Tracy GPU zones (`TRACY_ENABLE` option).
- [ ] **Zero-tolerance gates:**
  - Validation: the messenger counter must be 0 at the end of every render test (core + sync validation). Nightly: best-practices and GPU-AV on lavapipe.
  - Leaks: at `Device` destruction, every `ResourcePool` is empty and VMA reports 0 allocations. Otherwise the test fails with a list of debug names.
  - Sanitizers: ASan + UBSan on Linux and macOS for unit and render tests. TSan nightly on Null-backend concurrency tests.
- [ ] **Headless/offscreen CI render tests:** all goldens run through `ctest -L render` on lavapipe. On failure, upload the actual, expected and diff images as CI artefacts. Golden update workflow: `XV_UPDATE_GOLDENS=1 ctest -L render`, with reviewed PNG diffs.
- [ ] **Robustness:** handle `VK_ERROR_DEVICE_LOST` (log, dump the last debug labels, and exit cleanly with `Error::DeviceLost`). Optional `VK_EXT_device_fault` dump when supported. Handle `VK_ERROR_OUT_OF_DEVICE_MEMORY` with a VMA budget dump.
- [ ] **Fuzz/stress:** a resize storm (1000×), create and destroy churn (100 k handles), and upload-ring overflow. All run under validation and ASan.
- [ ] **Docs:** update the ADR statuses to *accepted*, and write `docs/BACKEND_PORTING_GUIDE.md` (checklist for Metal and DX12 backends: the Null-backend test suite is the conformance suite).

**Exit criteria**

- 🔒 CI: render, unit, sanitizer, validation and leak gates are green on main for 10 consecutive merges.
- 🔒 Every golden test runs headless on lavapipe in under 2 minutes in total.
- A RenderDoc capture of the sandbox shows named passes, resources and Slang source (screenshot in the docs).
- ADR‑001 to ADR‑005 are marked **accepted** (or superseded with new ADRs).

---

## 5. After M5 (not scheduled)

| Candidate | Depends on | Notes |
|---|---|---|
| M6: native **Metal** backend | ADR‑001/005, a Metal ADR | `xv_rhi_metal`, Slang → MSL, `MTLSharedEvent` tickets. The Null-backend tests act as the conformance suite. |
| Render graph (automatic barriers, transient aliasing) | M4 debug state tracker | Lives in `xv_renderer`, not in the RHI |
| Bindless tier + GPU-driven rendering | ADR‑003 `Tier::Bindless`, BDA | Material heap, indirect draws |
| Shader hot reload | ADR‑005 | Debug-only `libslang` |
| DX12 backend | — | D3D12MA, Enhanced Barriers |

## 6. Definition of done: checklist per PR

- [ ] Builds warning-free on the full matrix. Unit tests are green, and render tests are green where applicable.
- [ ] No new `vk*` usage outside `src/rhi_vulkan/`, no OpenGL symbols, no backend includes in public headers.
- [ ] New RHI behaviour has a Null-backend test. New rendering behaviour has a golden test.
- [ ] Zero validation messages, zero leaks, sanitizers clean.
- [ ] An ADR is added or updated if a decision changed.
