include(Catch)
include(HeaderIsolation)

# Every public header must compile standalone against xv_core only:
# no GLFW, no Vulkan, no backend include paths.
xv_add_header_isolation_test(xv_header_isolation "${PROJECT_SOURCE_DIR}/include" xv_core)

add_executable(xv_unit_tests
  unit/TestHandle.cpp
  unit/TestResourcePool.cpp
  unit/TestDeletionQueue.cpp
  unit/TestTypes.cpp
  unit/TestValidation.cpp
  unit/TestNullDevice.cpp
  unit/TestNullCommandList.cpp
  unit/TestNullFrames.cpp
  unit/TestMath.cpp
  unit/NullTestFixture.hpp)
target_link_libraries(xv_unit_tests PRIVATE xv_rhi xv_rhi_null xv_math Catch2::Catch2WithMain)
xv_set_warnings(xv_unit_tests)
catch_discover_tests(xv_unit_tests
  TEST_PREFIX "unit."
  PROPERTIES LABELS "unit" ENVIRONMENT "${XV_TEST_ENVIRONMENT}")

if(XV_BUILD_PLATFORM)
  add_executable(xv_platform_tests unit/TestWindow.cpp)
  target_link_libraries(xv_platform_tests PRIVATE xv_platform Catch2::Catch2WithMain)
  xv_set_warnings(xv_platform_tests)
  # Window tests SKIP when no display is available (headless CI).
  catch_discover_tests(xv_platform_tests
    TEST_PREFIX "platform."
    PROPERTIES LABELS display SKIP_RETURN_CODE 4 ENVIRONMENT "${XV_TEST_ENVIRONMENT}")
endif()
