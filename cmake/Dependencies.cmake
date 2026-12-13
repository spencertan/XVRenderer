# Third-party dependencies, pinned by commit SHA (tag noted alongside).
# Bump one dependency per PR and note it in the PR description.
include(FetchContent)
set(FETCHCONTENT_QUIET ON)

# --- GLM 1.0.1 (header-only use) -------------------------------------------
set(GLM_BUILD_TESTS   OFF CACHE BOOL "" FORCE)
set(GLM_BUILD_LIBRARY OFF CACHE BOOL "" FORCE)
set(GLM_BUILD_INSTALL OFF CACHE BOOL "" FORCE)
set(GLM_ENABLE_CXX_20 OFF CACHE BOOL "" FORCE)
FetchContent_Declare(glm
  GIT_REPOSITORY https://github.com/g-truc/glm.git
  GIT_TAG        0af55ccecd98d4e5a8d1fad7de25ba429d60e863 # 1.0.1
  SYSTEM)
FetchContent_MakeAvailable(glm)

# --- GLFW 3.4 (built from source; no graphics API context) ------------------
if(XV_BUILD_PLATFORM)
  set(GLFW_BUILD_DOCS     OFF CACHE BOOL "" FORCE)
  set(GLFW_BUILD_TESTS    OFF CACHE BOOL "" FORCE)
  set(GLFW_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
  set(GLFW_INSTALL        OFF CACHE BOOL "" FORCE)
  FetchContent_Declare(glfw
    GIT_REPOSITORY https://github.com/glfw/glfw.git
    GIT_TAG        7b6aead9fb88b3623e3b3725ebb42670cbe4c579 # 3.4
    SYSTEM)
  FetchContent_MakeAvailable(glfw)
endif()

# --- Catch2 v3.7.1 (tests only) ---------------------------------------------
if(XV_BUILD_TESTS)
  set(CATCH_INSTALL_DOCS    OFF CACHE BOOL "" FORCE)
  set(CATCH_INSTALL_EXTRAS  OFF CACHE BOOL "" FORCE)
  FetchContent_Declare(Catch2
    GIT_REPOSITORY https://github.com/catchorg/Catch2.git
    GIT_TAG        fa43b77429ba76c462b1898d6cd2f2d7a9416b14 # v3.7.1
    SYSTEM)
  FetchContent_MakeAvailable(Catch2)
  list(APPEND CMAKE_MODULE_PATH "${catch2_SOURCE_DIR}/extras")
endif()

# --- Vulkan stack (M2, ADR-003/004) ------------------------------------------
# Headers come from a pinned Vulkan-Headers checkout, not the system or SDK, so
# every platform compiles against the same API revision. The loader is opened
# at run time by volk; no Vulkan SDK is needed to *build* the backend.
if(XV_RHI_ENABLE_VULKAN)
  FetchContent_Declare(VulkanHeaders
    GIT_REPOSITORY https://github.com/KhronosGroup/Vulkan-Headers.git
    GIT_TAG        1d9bcc9af77d93ba355b15994b9f82a130e9df3a # v1.3.296
    SYSTEM)
  FetchContent_MakeAvailable(VulkanHeaders)

  # volk: meta-loader. Built against Vulkan::Headers, never the system headers.
  set(VOLK_PULL_IN_VULKAN OFF CACHE BOOL "" FORCE)
  set(VOLK_INSTALL        OFF CACHE BOOL "" FORCE)
  FetchContent_Declare(volk
    GIT_REPOSITORY https://github.com/zeux/volk.git
    GIT_TAG        59d26900f53c7621a8ba8ab0e3f18d3bd883fa9a # vulkan-sdk-1.3.296.0
    SYSTEM)
  FetchContent_MakeAvailable(volk)
  target_link_libraries(volk PUBLIC Vulkan::Headers)

  # vk-bootstrap: instance / physical-device / device setup.
  set(VK_BOOTSTRAP_TEST    OFF CACHE BOOL "" FORCE)
  set(VK_BOOTSTRAP_INSTALL OFF CACHE BOOL "" FORCE)
  set(VK_BOOTSTRAP_DISABLE_WARNINGS ON CACHE BOOL "" FORCE)
  FetchContent_Declare(vk_bootstrap
    GIT_REPOSITORY https://github.com/charles-lunarg/vk-bootstrap.git
    GIT_TAG        84458f1f17411f63dd1cf0febb0452ced59dbb90 # v1.3.296
    SYSTEM)
  FetchContent_MakeAvailable(vk_bootstrap)

  # VulkanMemoryAllocator (header-only; implementation compiled in xv_rhi_vulkan).
  set(VMA_ENABLE_INSTALL OFF CACHE BOOL "" FORCE)
  FetchContent_Declare(VulkanMemoryAllocator
    GIT_REPOSITORY https://github.com/GPUOpen-LibrariesAndSDKs/VulkanMemoryAllocator.git
    GIT_TAG        c788c52156f3ef7bc7ab769cb03c110a53ac8fcb # v3.2.1
    SYSTEM)
  FetchContent_MakeAvailable(VulkanMemoryAllocator)
endif()
