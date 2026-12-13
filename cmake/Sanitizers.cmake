# Global sanitizer instrumentation driven by XV_SANITIZE (a ;-list).
#   GCC/Clang/AppleClang: address, undefined, thread, leak
#   MSVC:                 address
# Runtime options applied to every CTest test (suppressions cover third-party code only).
set(XV_TEST_ENVIRONMENT "")
if("address" IN_LIST XV_SANITIZE AND NOT MSVC)
  set(XV_TEST_ENVIRONMENT
    "LSAN_OPTIONS=suppressions=${PROJECT_SOURCE_DIR}/tools/sanitizers/lsan.supp:print_suppressions=0")
elseif("thread" IN_LIST XV_SANITIZE)
  set(XV_TEST_ENVIRONMENT
    "TSAN_OPTIONS=suppressions=${PROJECT_SOURCE_DIR}/tools/sanitizers/tsan.supp:print_suppressions=0")
endif()

if(NOT XV_SANITIZE)
  return()
endif()

if("thread" IN_LIST XV_SANITIZE AND "address" IN_LIST XV_SANITIZE)
  message(FATAL_ERROR "XV_SANITIZE: 'thread' cannot be combined with 'address'")
endif()

if(MSVC AND NOT CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
  if(NOT XV_SANITIZE STREQUAL "address")
    message(FATAL_ERROR "MSVC supports only XV_SANITIZE=address")
  endif()
  add_compile_options(/fsanitize=address /Zi)
  add_link_options(/INCREMENTAL:NO)
else()
  list(JOIN XV_SANITIZE "," _xv_san)
  add_compile_options(-fsanitize=${_xv_san} -fno-omit-frame-pointer -fno-sanitize-recover=all)
  add_link_options(-fsanitize=${_xv_san})
endif()
message(STATUS "XVRenderer: sanitizers enabled: ${XV_SANITIZE}")
