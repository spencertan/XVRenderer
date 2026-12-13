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
# xv_rhi: public API + backend factory. Consumers link only this.
# ---------------------------------------------------------------------------
add_library(xv_rhi STATIC rhi/Device.cpp)
add_library(XV::RHI ALIAS xv_rhi)
target_link_libraries(xv_rhi
  PUBLIC  xv_core
  PRIVATE xv_rhi_null)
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
  xv_set_warnings(xv_platform)
endif()
