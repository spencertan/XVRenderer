# XVRenderer — Codebase & Dependency Audit

| | |
|---|---|
| **Audited revision** | `e6d5670` ("README update", 2022‑07‑01) on branch `claude/peaceful-sagan-vlh595` |
| **Submodule** | `Dep/XVUtilities` @ `2a62c0a` (its own submodules `spdlog` and `tuplet` are not initialised) |
| **Audit date** | 2026‑12‑13 |
| **Scope** | Every tracked file outside the vendored GLM and GLFW payloads, plus the `XVUtilities` headers that XVRenderer includes |

---

## 0. Executive summary: the premise does not match the repository

The brief asks for an audit of "the existing OpenGL renderer". **This repository has no OpenGL renderer, no OpenGL code and no OpenGL dependency.** The evidence:

```text
$ grep -rniE '\bgl[A-Z]|GL_|opengl|glad|glew|gl3w|GLFW_OPENGL' Include Source premake5.lua
  (only glfw* calls and GLFW_* window hints match; nothing from OpenGL itself)

Source/XVRenderer/Window.cpp:22   glfwWindowHint( GLFW_CLIENT_API, GLFW_NO_API );   // no GL context is ever created
Include/XVRenderer/Window.h:1-3   #define GLFW_INCLUDE_VULKAN / #include <vulkan/vulkan.hpp>
premake5.lua:27,32                $(VULKAN_SDK)/include, $(VULKAN_SDK)/lib/vulkan-1.lib
README.md                         "learn and write my own graphics renderer using Vulkan API"
```

What the repository actually holds is a **five-commit scaffold from June 2022** for a Vulkan renderer:

| Path | Lines | Content |
|---|---:|---|
| `premake5.lua` | 36 | Premake project. Static library, `C++latest`, Windows-only link paths. |
| `Include/XVRenderer/Window.h` | 72 | A `Window` class that wraps GLFW and leaks GLFW types into its public API |
| `Source/XVRenderer/Window.cpp` | 166 | The `Window` implementation |
| `Include/XVRenderer/Renderer.h` | 0 | **Empty file** |
| `Dep/glfw-3.3.7/` | 3.2 MB | Prebuilt **MSVC-only** static libraries and DLLs (VS 2019/2022), plus headers |
| `Dep/glm/` | 3.3 MB | Vendored GLM 0.9.9.9 |
| `Dep/XVUtilities/` | ~2.6 k lines | Git submodule: header-only utilities. **Windows-only** in places. |
| `README.md`, `LICENSE`, `.gitignore`, `.gitmodules` | — | Metadata |

**What this means for the plan.** The four locked constraints stay as they are. The meaning of "clean break" changes:

* There is no GL renderer to strip out. The **clean break** becomes a teardown of the *legacy scaffold*: Premake, the prebuilt Windows-only binaries, the vendored GLM copy, the GLFW-leaking `Window` API and the Windows-only parts of `XVUtilities`. CMake and the RHI layout then replace them (see ADR‑002).
* "Feature parity with the removed OpenGL renderer" (milestone M4) has no baseline to match. The playbook replaces it with an explicit **Reference Scene Feature Set**: textured, depth-tested, lit meshes with per-frame and per-object uniforms, MSAA resolve, resize, and an ImGui overlay. This set is the definition of done for M4.
* The clean-break *principle* still applies as a guard: no OpenGL headers, loaders or code paths may enter the tree. CI enforces this with a forbidden-symbol check (playbook §M1).

---

## 1. Repository structure & build configuration

### 1.1 `premake5.lua` (to be deleted)

| Line(s) | Finding | Severity |
|---|---|---|
| 1–4 | `kind "StaticLib"`, `cppdialect "C++latest"`. The dialect is not pinned to C++23, so it drifts with toolchain updates. | Medium |
| 18–21 | `includedirs "Include/XVRenderer"`, so sources use `#include "Window.h"` and not `<XVRenderer/Window.h>`. The library's public include path is ambiguous. | Low |
| 26 | `sysincludedirs "Dep/glm/glm"` points one level too deep. Consumers must write `#include <glm.hpp>`, not the canonical `<glm/glm.hpp>`. | Medium |
| 27, 32 | `$(VULKAN_SDK)` is **MSBuild macro syntax**. It works only with the Visual Studio generator, and Premake's gmake and xcode generators do not expand it. | **High** |
| 31–34 | `links { …vulkan-1.lib, …lib-vc2022/glfw3_mt.lib }`: hard-coded Windows import libraries in a *static library* project. The link requirement does not propagate the way it would with a CMake `INTERFACE` dependency. | **High** |
| — | No configurations, platforms, warning level, defines (`XV_DEBUG` or `XV_PLATFORM_WINDOWS`, which `XVUtilities/Core.h` requires), tests or sample executable. | High |
| 36 | `include "Dep/XVUtilities"` pulls in a `kind "None"` project. That is harmless but adds nothing. | Low |

There is **no CMake**, no `CMakePresets.json`, no CI configuration, no test target and no executable. The library has never been exercised by a consumer.

### 1.2 Build reality check (Linux, GCC 13.3 / Clang 18.1 / CMake 3.28 in this audit container)

```text
$ g++ -std=c++23 -fsyntax-only … Source/XVRenderer/Window.cpp
Include/XVRenderer/Window.h:2:10: fatal error: glfw/glfw3.h: No such file or directory
```

The directory is `GLFW/`, but the header includes `glfw/`. This works only on case-insensitive filesystems (NTFS, default APFS). After a case-fixing shim, the next failure is `vulkan/vulkan.h` not found, because nothing discovers the Vulkan SDK outside MSBuild. **Today the project builds only on Windows with Visual Studio.**

---

## 2. Graphics-API coupling map

The renderer has no OpenGL coupling. Instead, this table maps every place where **platform or graphics-API types couple with code that will become core engine code**. The RHI must remove each one.

| # | File : line | Coupling | Why it matters for the RHI | Action |
|---|---|---|---|---|
| C1 | `Include/XVRenderer/Window.h:1` | `#define GLFW_INCLUDE_VULKAN` in a **public** header | Every includer of `Window.h` gets `vulkan.h`, so the backend leaks into the application layer. | Remove. The Vulkan backend creates its surface privately through `glfwCreateWindowSurface`, or through a native-handle bridge. |
| C2 | `Include/XVRenderer/Window.h:2` | `#include <glfw/glfw3.h>` (wrong case) in a public header | Breaks non-Windows builds and exposes GLFW to all consumers. | Move GLFW to the `.cpp` and forward-declare `struct GLFWwindow`. |
| C3 | `Include/XVRenderer/Window.h:3` | `#include <vulkan/vulkan.hpp>` (unused) | Adds about 100 k lines of Vulkan-Hpp to every TU that includes the window, and couples the platform layer to one backend. | Delete. Vulkan headers may appear only inside `xv_rhi_vulkan`. |
| C4 | `Include/XVRenderer/Window.h:32` | `Ptr<GLFWwindow> m_window` | Fine as a private member, but it forces the GLFW include (see C2). | Use the PIMPL idiom or a forward declaration. |
| C5 | `Include/XVRenderer/Window.h:49–67` | 17 setters that take **raw GLFW callback types** (`GLFWkeyfun`, …) | The application binds directly to GLFW key codes and signatures, so the input path is GLFW-coupled. | Replace with an engine event type (`XV::Platform::Event` variant) and a single event callback or polling queue. |
| C6 | `Include/XVRenderer/Window.h:43` | `SetUserPtr(Ptr<void>)` | It shares GLFW's single user-pointer slot, which the window wrapper also needs for its own trampolines. | Make it internal only. |
| C7 | — (missing) | No way to get **native handles** (`HWND`, `wl_surface` or X11 `Window`, `NSWindow` / `CAMetalLayer`) | A future Metal or DX12 backend needs these, because `glfwCreateWindowSurface` is Vulkan-only. | Add `Window::GetNativeHandle() → NativeWindowHandle` (a `std::variant` of the per-platform handles) using `glfw3native.h`. |
| C8 | — (missing) | No framebuffer-size query, no resize or minimise state | The swapchain cannot be recreated correctly without them. | Add `GetFramebufferExtent()`, `IsMinimized()`, and a resize event. |
| C9 | `Include/XVRenderer/Renderer.h` | Empty | No renderer API exists to preserve. Clean slate. | Delete. Replaced by `xv/rhi/*` and `xv/renderer/*`. |

### 2.1 Pre-existing defects in `Window.cpp`

The RHI bring-up depends on a working window, so these must be fixed as part of M1 and M2.

| # | Line | Defect | Consequence |
|---|---|---|---|
| D1 | `Window.cpp:14` | `if ( s_glfw_initialised )`: **the condition is inverted** | `glfwInit()` is never called. `glfwWindowHint` and `glfwCreateWindow` fail with `GLFW_NOT_INITIALIZED`, so **the constructor always throws**. |
| D2 | `Window.h` (whole) | No `#pragma once`. Missing `<string>` and `<stdexcept>`. | The header is not include-safe or self-contained. |
| D3 | `Window.h:44` + `WindowConfig` | `WindowConfig{}` value-initialises `mode` to `Fullscreen` (enumerator 0), `width`/`height` to 0 and `visible` to false. | The default-constructed window is invisible, fullscreen and 0×0. |
| D4 | `Window.cpp:28–34` | `WindowedFullscreen` passes the monitor to `glfwCreateWindow`, which is *exclusive* fullscreen. | Borderless mode is not implemented. Exclusive fullscreen also complicates swapchain handling on macOS. |
| D5 | `Window.cpp:6–7` | Mutable static counters, not atomic. | Fine only if every call stays on the main thread (GLFW requires this anyway). Document it, or move to a `Platform` singleton. |
| D6 | `Window.h:29` | Derives from `NonCopyable` but declares no move operations. | Cannot be stored in `std::optional` or `std::vector`, or returned from factories. |
| D7 | `Window.cpp:36` | `m_width`/`m_height` are never updated after a resize. | Stale extent. The swapchain must use `glfwGetFramebufferSize` anyway, because of HiDPI and Retina scaling. |
| D8 | `Window.cpp:40` | `"Failed to create window" + config.title` is missing a space. | Cosmetic. |

---

## 3. Third-party dependency inventory & replacements

| Dependency | Current form | Problems | Replacement / integration change |
|---|---|---|---|
| **GLFW 3.3.7** | Prebuilt `.lib`/`.dll` for MSVC 2019/2022 checked into git (3.2 MB of binaries) | Windows-only, cannot be built with GCC or Clang, binaries in git, wrong-case include | **GLFW ≥ 3.4 built from source** with `FetchContent` (or a vcpkg manifest), with `GLFW_BUILD_{DOCS,TESTS,EXAMPLES}=OFF`. 3.4 adds runtime X11/Wayland selection (`glfwInitHint(GLFW_PLATFORM, …)`) and improves macOS. Keep `GLFW_NO_API`. Use `glfwCreateWindowSurface` only inside the Vulkan backend, and `glfw3native.h` for future Metal (`glfwGetCocoaWindow` → `CAMetalLayer`) and DX12 (`glfwGetWin32Window`). *Alternative considered:* SDL3. It is a better fit if gamepad, audio or IME needs grow, but it is a larger change than this repo needs now. Revisit in a later ADR. |
| **GLM 0.9.9.9** | Vendored source, include path set one level too deep | Old. A non-canonical include path. GL clip-space defaults. | **GLM ≥ 1.0.1 through `FetchContent`**, linked as `glm::glm`. Define these globally on the `xv_math` interface target: `GLM_FORCE_DEPTH_ZERO_TO_ONE` (Vulkan, D3D and Metal all use a 0..1 depth range), `GLM_FORCE_RADIANS`, `GLM_FORCE_SILENT_WARNINGS`, and `GLM_FORCE_INTRINSICS` only where it is verified. RHI clip-space convention: **Y-up NDC, depth 0..1, reverse-Z recommended**. The Vulkan backend flips Y with a negative viewport height (core since Vulkan 1.1), so shaders and matrices match the Metal and D3D conventions with no backend-specific maths. |
| **Vulkan SDK** | `$(VULKAN_SDK)` MSBuild macro, direct link to `vulkan-1.lib`, `vulkan.hpp` in a public header | Windows/VS-only discovery. Link-time loader dependency. Vulkan-Hpp compile cost. | **`find_package(Vulkan 1.3 REQUIRED)`** for headers and tools (`glslangValidator`, `slangc`, layers), plus **volk** for meta-loading. volk removes the link-time dependency on `vulkan-1`/`libvulkan.so`/`libvulkan.1.dylib`, so a missing driver gives a clean runtime error instead of a load failure, and it loads device-level function pointers directly. Use the **C API inside the backend only**. Vulkan-Hpp is not needed behind an RHI and costs about 2–4 s per TU. Pin **Vulkan-Headers** as a fallback when no SDK is installed (CI on Linux can use distro packages). |
| **XVUtilities** (submodule) | Header-only utilities | See §3.1. Several hard **Windows-only** blockers. | Keep as a dependency, but land the portability fixes in its own repo first (§3.1), then bump the submodule. The RHI may use `Types.h` and `NonCopyable.h` only. Everything else is optional. |
| ↳ **spdlog** | Nested submodule, included by relative path `../../Dep/spdlog/...` | Relative-path includes. Not initialised by a plain `git submodule update`. | Consume as the `spdlog::spdlog` CMake target (FetchContent, `SPDLOG_FMT_EXTERNAL=OFF`). Change `Log.h` to `#include <spdlog/spdlog.h>`. Route Vulkan validation messages through `XV::Log` with a `VK` logger. |
| ↳ **tuplet** | Nested submodule, included as `../../../dep/tuplet/...` | **Lowercase `dep`**, so it fails on case-sensitive filesystems | A proper include path through a CMake target. |
| **Vulkan-Hpp** | `vulkan.hpp` included (unused) | — | **Remove.** See ADR‑001. |
| **ImGui** | *Not present* | — | **Dear ImGui ≥ 1.91 (docking branch optional)** with `imgui_impl_glfw` for input only. **Rendering goes through an RHI-native ImGui renderer** (about 300 LOC, written against `XV::RHI`), so the same UI code runs on Null, Vulkan and, later, Metal and DX12. `imgui_impl_vulkan` is deliberately *not* used, because it would couple the UI to one backend (ADR‑001). |
| **Texture / asset loading** | *Not present* | — | **stb_image** (LDR/HDR) for M4. **KTX-Software (libktx)** for KTX2 with BCn/ASTC and Basis transcoding, so compressed formats work on desktop and Apple GPUs (M4 stretch, M5). **fastgltf** for glTF 2.0 meshes (M4 reference scene). |
| **New: GPU infrastructure** | — | — | **vk-bootstrap** (instance, physical device and device selection, plus the initial swapchain), **Vulkan Memory Allocator (VMA) ≥ 3.1**, **volk**, **Slang** (`slangc` from the Vulkan SDK, ≥ 1.3.296, plus the `slang` library for reflection). Rationale in ADRs 003–005. |
| **New: testing & tooling** | — | — | **Catch2 v3** (unit tests, `catch_discover_tests`), **RenderDoc in-app API** header (`renderdoc_app.h`, loaded dynamically; M5), **Tracy** (optional profiler, M5). |

### 3.1 `XVUtilities` portability blockers (fix upstream in `spencertan/XVUtilities`)

> This session's GitHub scope covers only `spencertan/XVRenderer`. These changes belong in the submodule's own repository, and the XVRenderer submodule pointer is then bumped.

| File | Problem | Fix |
|---|---|---|
| `Core.h:17–35` | `#ifdef XV_PLATFORM_WINDOWS … #else #error "Not Supported!"`. Any TU that includes `Core.h` fails to compile on Linux and macOS. It also includes `<Windows.h>` in a header, which pollutes everything (`min`/`max` macros, `near`/`far`). | Platform detection through predefined macros (`_WIN32`, `__linux__`, `__APPLE__`). `XV_BREAK()` → `__debugbreak()`, `__builtin_debugtrap()` or `raise(SIGTRAP)`. Never include `<Windows.h>` from a public header. |
| `Core.h:9`, `Hash/XXH3.h` (≈18 sites) | `__forceinline` is MSVC-only | An `XV_FORCEINLINE` macro → `__forceinline` / `__attribute__((always_inline)) inline` |
| `Containers/PinnedVector.h:199–309` | `VirtualAlloc`/`VirtualFree` | An `XV::VM::{Reserve,Commit,Decommit,Release}` shim over `mmap`/`mprotect`/`madvise` on POSIX |
| `Typename.h:13–16` | The `__GNUC__` branch parses GCC's `"with T = "`. Clang (and Apple Clang, which also defines `__GNUC__`) formats `__PRETTY_FUNCTION__` as `"[T = …]"`, so the result is wrong or the `static_assert` fails. The MSVC branch assumes the `struct ` prefix. | Separate `__clang__` / `__GNUC__` / `_MSC_VER` branches, and strip `class `/`struct `/`enum ` on MSVC |
| `STL_C/Tuple.h:4` | `"../../../dep/tuplet/..."`: case-sensitivity bug and a relative path | `<tuplet/tuple.hpp>` through the target include path |
| `Log.h:3–5` | Relative spdlog paths | `<spdlog/...>` |
| `premake5.lua` | Premake only | Add a `CMakeLists.txt` exposing an `INTERFACE` target `XV::Utilities` |

---

## 4. Risk register (audit outcome)

| Risk | Likelihood | Impact | Mitigation |
|---|---|---|---|
| The brief's "OpenGL parity" target has no baseline, so the scope of "done" is ambiguous | Certain | Medium | Define the Reference Scene Feature Set in the playbook (M4) and have the owner sign off |
| The `XVUtilities` fixes depend on a second repo | High | High (blocks the Linux and macOS builds) | M1 task 0. If upstream is slow, temporarily vendor a patched fork under `third_party/`. |
| macOS Vulkan driver landscape (MoltenVK vs KosmicKrisp) still moving | Medium | Medium | Feature-gate on *queried* capabilities and never assume them (ADR‑003). Run a macOS CI smoke test on both drivers where available. |
| Headless CI GPU availability on Windows and macOS runners | High | Medium | Linux lavapipe is the gating render test. Windows and macOS are build, unit and Null-backend gates plus a best-effort Vulkan smoke test (playbook M5). |
| Binary blobs in git history (`Dep/glfw-3.3.7/*.lib/.dll`) | Certain | Low | Delete in M1. Optionally run a history rewrite later, which needs the owner's explicit approval. |
