# ---------------------------------------------------------------------------
# xv_rhi_common: backend-shared internals (pools, deletion queues, validation)
# ---------------------------------------------------------------------------
add_library(xv_rhi_common STATIC
  rhi/Validation.cpp
  rhi/Validation.hpp
  rhi/ResourcePool.hpp
  rhi/DeletionQueue.hpp)
target_include_directories(xv_rhi_common PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(xv_rhi_common PUBLIC xv_core)
xv_set_warnings(xv_rhi_common)

# ---------------------------------------------------------------------------
# xv_rhi_null: headless backend; always built (ADR-002)
# ---------------------------------------------------------------------------
add_library(xv_rhi_null STATIC
  rhi_null/CommandLog.hpp
  rhi_null/NullDevice.hpp
  rhi_null/NullDevice.cpp
  rhi_null/NullCommandList.cpp)
target_link_libraries(xv_rhi_null PUBLIC xv_rhi_common)
xv_set_warnings(xv_rhi_null)

# ---------------------------------------------------------------------------
# xv_rhi_vulkan: Vulkan 1.3 backend (M2). The only target that sees Vulkan.
# ---------------------------------------------------------------------------
if(XV_RHI_ENABLE_VULKAN)
  add_library(xv_rhi_vulkan STATIC
    rhi_vulkan/VkCommon.hpp
    rhi_vulkan/VulkanFactory.hpp
    rhi_vulkan/VkDevice.hpp
    rhi_vulkan/VkFormats.hpp
    rhi_vulkan/VkFormats.cpp
    rhi_vulkan/VkBarriers.hpp
    rhi_vulkan/VkBarriers.cpp
    rhi_vulkan/VkContext.cpp
    rhi_vulkan/VkDevice.cpp
    rhi_vulkan/VkResources.cpp
    rhi_vulkan/VkSwapchain.cpp
    rhi_vulkan/VkSurface.cpp
    rhi_vulkan/VkCommandList.cpp
    rhi_vulkan/VkMemAlloc.cpp)
  target_link_libraries(xv_rhi_vulkan
    PUBLIC  xv_rhi_common volk Vulkan::Headers
    PRIVATE vk-bootstrap::vk-bootstrap GPUOpen::VulkanMemoryAllocator ${CMAKE_DL_LIBS})
  target_compile_definitions(xv_rhi_vulkan PUBLIC
    VK_NO_PROTOTYPES
    VMA_STATIC_VULKAN_FUNCTIONS=0
    VMA_DYNAMIC_VULKAN_FUNCTIONS=1)
  xv_set_warnings(xv_rhi_vulkan)
  # Vulkan structs are zero-initialised aggregates filled with designated
  # initialisers; GCC and Clang flag every omitted member (MSVC does not).
  if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(xv_rhi_vulkan PRIVATE -Wno-missing-field-initializers)
  endif()
endif()

# ---------------------------------------------------------------------------
# xv_rhi: public API + backend factory. Consumers link only this.
# ---------------------------------------------------------------------------
add_library(xv_rhi STATIC rhi/Device.cpp)
add_library(XV::RHI ALIAS xv_rhi)
target_link_libraries(xv_rhi
  PUBLIC  xv_core
  PRIVATE xv_rhi_null)
if(XV_RHI_ENABLE_VULKAN)
  target_link_libraries(xv_rhi PRIVATE xv_rhi_vulkan)
  target_compile_definitions(xv_rhi PRIVATE XV_RHI_HAS_VULKAN=1)
endif()
xv_set_warnings(xv_rhi)

# ---------------------------------------------------------------------------
# xv_platform: GLFW window layer (no graphics-API headers in its interface)
# ---------------------------------------------------------------------------
if(XV_BUILD_PLATFORM)
  add_library(xv_platform STATIC platform/Window_glfw.cpp)
  add_library(XV::Platform ALIAS xv_platform)
  target_link_libraries(xv_platform
    PUBLIC  xv_core
    PRIVATE glfw)
  if(APPLE)
    target_link_libraries(xv_platform PRIVATE "-framework QuartzCore" objc)
  endif()
  xv_set_warnings(xv_platform)
endif()
