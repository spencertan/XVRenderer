## XVRenderer

XVRenderer is the rendering library of the XV engine: a hobby project to learn and build a modern renderer. It is built on a small, multi-backend **Render Hardware Interface (RHI)** written in C++23. Vulkan 1.3 is the first GPU backend, with Metal and DirectX 12 planned.

> There is no OpenGL anywhere in this project, and CI enforces that. See [ADR-002](docs/adr/002-clean-break-legacy-renderer-removal.md).

## Status

| Milestone | Scope | State |
|---|---|---|
| **M1** | Legacy teardown, CMake, RHI API, Null backend, platform layer, CI | ✅ done |
| M2 | Vulkan core: instance and device, VMA, swapchain, validation in CI | next |
| M3 | Slang shaders, PSOs, first triangle on Windows, Linux and macOS | planned |
| M4 | Resources, reference scene, ImGui | planned |
| M5 | RenderDoc, GPU markers, zero-tolerance CI gates, golden-image tests | planned |

The full plan is in the [Vulkan RHI playbook](docs/VULKAN_RHI_PLAYBOOK.md). The audit and the research behind it are in [docs/audit](docs/audit/CODEBASE_AUDIT.md) and [docs/research](docs/research/RHI_REFERENCE_ARCHITECTURE.md). The decisions are recorded in [docs/adr](docs/adr/README.md).

## Layout

```text
include/xv/rhi/        Public RHI API: handles, descriptors, Device, CommandList (no backend headers)
include/xv/platform/   Window + input events + native window handles (no GLFW in the interface)
src/rhi/               Backend-shared internals: generational pools, deletion queue, validation
src/rhi_null/          Null backend: GPU-free, validates API usage, records a command log
src/platform/          GLFW 3.4 implementation of the platform layer
apps/sandbox/          Demo app: xv_sandbox [--backend=null] [--headless] [--frames=N]
tests/unit/            Catch2 unit tests (run on the Null backend)
tools/ci/              CI gates (forbidden APIs, Vulkan locality, binaries)
docs/                  Playbook, ADRs, audit, research
Dep/XVUtilities        Utility headers (git submodule)
```

## Building

**Requirements:** CMake ≥ 3.25, Ninja (or Visual Studio 2022), and one of GCC 13+, Clang 17+, Apple Clang 16 (Xcode 16) or MSVC 19.40+ (VS 2022 17.10). GLFW, GLM and Catch2 are fetched and built from source at pinned commits.

```sh
git clone --recurse-submodules https://github.com/spencertan/XVRenderer.git
cd XVRenderer

cmake --preset debug          # or: release, asan, tsan, msvc
cmake --build --preset debug
ctest --preset debug

./build/debug/apps/sandbox/xv_sandbox --headless --frames=60   # Null backend, no window
./build/debug/apps/sandbox/xv_sandbox                          # opens a window
```

Platform notes:

* **Linux:** install the GLFW build dependencies: `libx11-dev libxrandr-dev libxinerama-dev libxcursor-dev libxi-dev libwayland-dev libxkbcommon-dev wayland-protocols`. Clang with libstdc++ 13 cannot use `std::expected` before Clang 19. With Clang 17/18, build against libc++ (`CXXFLAGS=-stdlib=libc++ LDFLAGS=-stdlib=libc++`).
* **macOS:** macOS 14+ on Apple Silicon. Install Ninja with `brew install ninja`.
* **Windows:** use `cmake --preset msvc` and build with `--config Debug` or `--config Release`.

Window tests skip automatically when no display is available. On headless Linux, use `xvfb-run -a ctest --preset debug -L display`.

## Using the RHI

```cpp
#include <xv/rhi/RHI.hpp>
using namespace XV::RHI;

auto device    = CreateDevice( { .backend = Backend::Null } ).value();
auto swapchain = device->CreateSwapchain( { .extent = { 1280, 720 } } ).value();

auto frame = device->BeginFrame( swapchain ).value();
CommandList &cmd = device->BeginCommandList();
cmd.Barrier( TextureBarrier{ frame.backbuffer, ResourceState::Undefined, ResourceState::RenderTarget } );
{
  const ColorAttachment color[] = { { .texture = frame.backbuffer, .clearColor = { 0.1f, 0.1f, 0.2f, 1.0f } } };
  ScopedRenderPass pass( cmd, { .colorAttachments = color } );
  // cmd.SetPipeline(...); cmd.Draw(...);
}
cmd.Barrier( TextureBarrier{ frame.backbuffer, ResourceState::RenderTarget, ResourceState::Present } );
(void)device->Submit( cmd );
(void)device->EndFrame( swapchain );

device->Destroy( swapchain );
```

The rules that every backend validates (barriers outside passes, per-pass graphics state, the portable binding budget, and so on) are documented in [`CommandList.hpp`](include/xv/rhi/CommandList.hpp) and [`Limits.hpp`](include/xv/rhi/Limits.hpp).

## External libraries

| Library | Use | Since |
|---|---|---|
| [GLFW 3.4](https://www.glfw.org/) | Windowing and input (platform layer only) | M1 |
| [GLM 1.0.1](https://github.com/g-truc/glm) | Math (configured for 0..1 depth) | M1 |
| [Catch2 3.7.1](https://github.com/catchorg/Catch2) | Unit tests | M1 |
| Vulkan SDK, volk, vk-bootstrap, VMA | Vulkan backend | M2 |
| Slang | Shaders → SPIR-V (and MSL/DXIL later) | M3 |
| Dear ImGui | Debug UI rendered through the RHI | M4 |
