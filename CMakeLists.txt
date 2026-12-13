cmake_minimum_required(VERSION 3.25)

# macOS 14+ (ADR-003 support matrix); also guarantees libc++ <format>/<expected> availability.
set(CMAKE_OSX_DEPLOYMENT_TARGET "14.0" CACHE STRING "Minimum macOS version")

project(XVRenderer
  VERSION 0.1.0
  DESCRIPTION "XV engine renderer: multi-backend RHI (Null, Vulkan 1.3)"
  LANGUAGES CXX C)

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")

if(CMAKE_SOURCE_DIR STREQUAL PROJECT_SOURCE_DIR)
  set(XV_IS_TOP_LEVEL ON)
else()
  set(XV_IS_TOP_LEVEL OFF)
endif()

# ---------------------------------------------------------------------------
# Options (playbook §3)
# ---------------------------------------------------------------------------
option(XV_BUILD_TESTS          "Build unit tests"                            ${XV_IS_TOP_LEVEL})
option(XV_BUILD_SANDBOX        "Build the sandbox application"               ${XV_IS_TOP_LEVEL})
option(XV_BUILD_PLATFORM       "Build the GLFW platform layer (xv_platform)" ON)
option(XV_WARNINGS_AS_ERRORS   "Treat compiler warnings as errors"           OFF)
option(XV_RHI_ENABLE_VULKAN    "Build the Vulkan RHI backend (lands in M2)"  OFF)
set(XV_SANITIZE "" CACHE STRING "Sanitizers: address;undefined | thread (GCC/Clang), address (MSVC)")

if(XV_RHI_ENABLE_VULKAN)
  message(FATAL_ERROR "XV_RHI_ENABLE_VULKAN: the Vulkan backend lands in milestone M2 (see docs/VULKAN_RHI_PLAYBOOK.md).")
endif()

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

include(Versions)
include(CompilerWarnings)
include(Sanitizers)
include(Dependencies)

# ---------------------------------------------------------------------------
# xv_core: include roots, language level, XVUtilities (Types.h only)
# ---------------------------------------------------------------------------
set(XV_UTILITIES_INCLUDE "${CMAKE_CURRENT_SOURCE_DIR}/Dep/XVUtilities/Include")
if(NOT EXISTS "${XV_UTILITIES_INCLUDE}/XVUtilities/Types.h")
  message(FATAL_ERROR "Dep/XVUtilities is missing. Run: git submodule update --init Dep/XVUtilities")
endif()

add_library(xv_core INTERFACE)
add_library(XV::Core ALIAS xv_core)
target_include_directories(xv_core INTERFACE "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_include_directories(xv_core SYSTEM INTERFACE "${XV_UTILITIES_INCLUDE}")
target_compile_features(xv_core INTERFACE cxx_std_23)
if(MSVC)
  target_compile_options(xv_core INTERFACE /permissive- /Zc:__cplusplus /Zc:preprocessor /utf-8 /EHsc)
  target_compile_definitions(xv_core INTERFACE NOMINMAX WIN32_LEAN_AND_MEAN)
endif()
target_compile_definitions(xv_core INTERFACE $<$<CONFIG:Debug>:XV_DEBUG=1>)

# xv_math: GLM with the RHI clip-space convention (depth 0..1, radians)
add_library(xv_math INTERFACE)
add_library(XV::Math ALIAS xv_math)
target_link_libraries(xv_math INTERFACE glm::glm)
target_compile_definitions(xv_math INTERFACE
  GLM_FORCE_DEPTH_ZERO_TO_ONE
  GLM_FORCE_RADIANS
  GLM_FORCE_SILENT_WARNINGS)

if(XV_BUILD_TESTS)
  enable_testing()
endif()

add_subdirectory(src)

if(XV_BUILD_SANDBOX)
  add_subdirectory(apps/sandbox)
endif()

if(XV_BUILD_TESTS)
  add_subdirectory(tests)
endif()
