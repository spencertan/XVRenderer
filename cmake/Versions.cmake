# Toolchain floor (docs/research/RHI_REFERENCE_ARCHITECTURE.md §5.1).
set(_xv_min_gcc        13.0)
set(_xv_min_clang      17.0)
set(_xv_min_appleclang 16.0)
set(_xv_min_msvc       19.40)

set(_xv_cxx_id  "${CMAKE_CXX_COMPILER_ID}")
set(_xv_cxx_ver "${CMAKE_CXX_COMPILER_VERSION}")

if(_xv_cxx_id STREQUAL "GNU" AND _xv_cxx_ver VERSION_LESS _xv_min_gcc)
  message(FATAL_ERROR "XVRenderer requires GCC >= ${_xv_min_gcc} (found ${_xv_cxx_ver})")
elseif(_xv_cxx_id STREQUAL "AppleClang" AND _xv_cxx_ver VERSION_LESS _xv_min_appleclang)
  message(FATAL_ERROR "XVRenderer requires Apple Clang >= ${_xv_min_appleclang} / Xcode 16 (found ${_xv_cxx_ver})")
elseif(_xv_cxx_id STREQUAL "Clang" AND _xv_cxx_ver VERSION_LESS _xv_min_clang)
  message(FATAL_ERROR "XVRenderer requires Clang >= ${_xv_min_clang} (found ${_xv_cxx_ver})")
elseif(_xv_cxx_id STREQUAL "MSVC" AND _xv_cxx_ver VERSION_LESS _xv_min_msvc)
  message(FATAL_ERROR "XVRenderer requires MSVC >= ${_xv_min_msvc} / VS 2022 17.10 (found ${_xv_cxx_ver})")
endif()
