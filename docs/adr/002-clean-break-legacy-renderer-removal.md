---
status: proposed
date: 2026-12-13
decision-makers: XVRenderer maintainer
consulted: —
informed: XV engine consumers
---

# ADR-002: Clean-break removal of the legacy renderer scaffold, with a Null RHI backend during bring-up

## Context and Problem Statement

The project mandate is a **clean break**: remove the existing renderer completely instead of maintaining parallel live renderers. The [codebase audit](../audit/CODEBASE_AUDIT.md) §0 found that **no OpenGL renderer exists** in this repository. What exists is a 2022 Premake scaffold: a GLFW `Window` wrapper with leaked GLFW and Vulkan headers and an inverted init bug, an empty `Renderer.h`, prebuilt MSVC-only GLFW binaries, vendored GLM 0.9.9.9, and a utilities submodule that does not compile off Windows. Today the build works only with Visual Studio on Windows.

What exactly is removed, in what order, and how does the build stay green (compile + tests on GCC, Clang, Apple Clang and MSVC) while there is no GPU backend yet?

## Decision Drivers

* The clean break is locked: no parallel or legacy render path, and **no OpenGL may be introduced**, even as a fallback.
* `main` must build and pass tests at every commit (a bisectable history).
* The existing code has defects and API leaks (audit D1–D8, C1–C9). Keeping it "as is" has negative value.
* Cross-platform from the first commit: a Windows-only intermediate state is not acceptable.

## Considered Options

1. **Clean break + Null RHI backend first.** Delete the scaffold, establish CMake + RHI interfaces + a Null backend, then add Vulkan.
2. **Incremental refactor.** Keep Premake and `Window` as they are, and grow Vulkan code beside them.
3. **Big bang.** Delete everything and land the full Vulkan backend in one change.

## Decision Outcome

Chosen option: **"1 — Clean break + Null RHI backend first"**, because it is the only option that keeps every commit green on all four compilers while honouring the clean-break mandate.

### Teardown sequence (milestone M1; each step is one PR, green on CI)

| Step | Change | Removes | Green-build guarantee |
|---|---|---|---|
| **T0** | Upstream portability fixes in `XVUtilities` (audit §3.1), then bump the submodule | `#error "Not Supported!"`, `__forceinline`, `VirtualAlloc`, case-sensitive paths | The submodule's own header-compile test on 3 OSes |
| **T1** | Add `CMakeLists.txt`, `CMakePresets.json`, `cmake/` modules, and the CI matrix with an empty `xv_core` target and one smoke test | — | The CI matrix exists *before* any deletion |
| **T2** | Delete `premake5.lua`, `Dep/glfw-3.3.7/` (binaries + headers) and `Dep/glm/`. Add GLFW ≥ 3.4 and GLM ≥ 1.0.1 through `FetchContent` (pinned SHAs). | Premake, 6.5 MB of vendored code and binaries | CMake builds from source on all platforms |
| **T3** | Delete `Include/XVRenderer/Renderer.h` (empty). Move and rewrite `Window` as `xv_platform` (`include/xv/platform/Window.hpp`): fix D1–D8, hide GLFW (PIMPL), drop `vulkan.hpp`, add `NativeWindowHandle`, framebuffer extent and an event queue. | The GLFW and Vulkan leak through public headers (C1–C6) | Unit tests on window-config logic. Window creation is tested only where a display exists (`xvfb-run` on Linux). |
| **T4** | Add `xv_rhi` (public headers: handles, descriptors, `Device`, `CommandList`, `Capabilities`, `Error`) and `xv_rhi_null` | — | Header-isolation tests + Null-backend unit tests |
| **T5** | Add the **forbidden-API gate** to CI: fail if any tracked source matches `\b(gl[A-Z]\w+|GL_[A-Z_]+|GLFW_OPENGL\w*|GLFW_CONTEXT_\w+)\b`, or includes `<GL/`, `<OpenGL/`, `glad`, `glew` or `gl3w`. `GLFW_NO_API` is allowed. | Re-introduction of OpenGL, permanently | The gate itself |
| **T6** | Rewrite `README.md` (build instructions, supported platforms, backends) and point it at `docs/` | Stale docs | — |

After T6, the repository contains **no legacy code paths**. Every remaining line is either the new platform layer, the RHI interfaces, the Null backend, or build and CI infrastructure.

### The Null RHI backend

`xv_rhi_null` is a **first-class, permanently supported backend**, not a temporary stub:

* **Purpose:** compile-time validation of the RHI API, GPU-free unit tests of `xv_renderer`, headless tools (asset cookers, shader-reflection tests), and CI on runners without GPUs.
* **Behaviour:** resource pools with real generational handles, so use-after-free and double-free are detected. Buffers have CPU-backed storage, so `Map` works and upload paths can be tested. Every command is recorded into an inspectable `CommandLog` (a `std::vector<Command>` variant). **Usage rules are validated:** draws only inside render passes, barriers only outside them, PSO attachment formats match the pass, the `before` state matches the tracked state, and push-constant size ≤ 128 B. A violation returns `Error::InvalidUsage` and asserts in debug builds.
* **Frame model:** a timeline counter that advances immediately on `Submit`, so deferred deletion runs deterministically in tests.
* **Not provided:** pixels. Render tests that compare images run on Vulkan with lavapipe (M5).

### Consequences

* Good, because the history stays bisectable and every commit builds on GCC, Clang, Apple Clang and MSVC.
* Good, because the renderer can be developed test-first against the Null backend before Vulkan exists.
* Good, because the forbidden-API gate makes the clean break permanent and checkable.
* Bad, because there is no visible output until M3. Mitigation: the M2 exit criterion is a cleared-colour swapchain image.
* Bad, because T0 depends on a second repository. If it is blocked for more than one week, vendor a patched copy under `third_party/XVUtilities` and record that in a follow-up ADR.

### Confirmation

* CI: forbidden-API gate (T5), header-isolation tests, and the Null-backend unit test suite on four compilers.
* `git ls-files | grep -E '\.(lib|dll|dylib|so|a)$'` returns nothing (no binaries in the tree).
* `premake5.lua`, `Dep/glfw-3.3.7`, `Dep/glm` and `Include/XVRenderer/Renderer.h` no longer exist.

## Pros and Cons of the Options

### 1. Clean break + Null backend (chosen)

* Good, because the build is always green and the mandate is honoured.
* Bad, because it needs a small, permanent investment in the Null backend (about 600 LOC).

### 2. Incremental refactor beside the existing scaffold

* Good, because the first steps are smaller.
* Bad, because it keeps a Windows-only build and leaky public headers for months, and contradicts the clean-break mandate.

### 3. Big bang

* Good, because it means the least total typing.
* Bad, because it produces a long-lived branch, an unbisectable history, and no green build on non-Windows platforms until the end.

## More Information

* **Implementation status (M1, 2026-12-13):** T1–T6 are done. T0 is deferred: XVRenderer depends only on the portable `XVUtilities/Types.h` until the upstream fixes land, so the vendoring fallback was not needed. See playbook §4.1 "M1 outcome".

* Playbook M1 contains the task-level checklist for T0–T6.
* Optional, owner approval required: rewrite git history to purge the `Dep/glfw-3.3.7/*.lib|*.dll` blobs (about 2.5 MB). This is **not** part of this ADR.
