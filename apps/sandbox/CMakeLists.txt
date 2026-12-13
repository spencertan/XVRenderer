add_executable(xv_sandbox main.cpp)
target_link_libraries(xv_sandbox PRIVATE xv_rhi)
if(XV_BUILD_PLATFORM)
  target_link_libraries(xv_sandbox PRIVATE xv_platform)
  target_compile_definitions(xv_sandbox PRIVATE XV_SANDBOX_HAS_PLATFORM=1)
endif()
xv_set_warnings(xv_sandbox)

if(XV_BUILD_TESTS)
  add_test(NAME smoke.sandbox_null_headless
           COMMAND xv_sandbox --backend=null --headless --frames=10)
  set_tests_properties(smoke.sandbox_null_headless PROPERTIES LABELS "smoke" ENVIRONMENT "${XV_TEST_ENVIRONMENT}")
endif()
