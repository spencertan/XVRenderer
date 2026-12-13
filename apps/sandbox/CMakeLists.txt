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

  if(XV_RHI_ENABLE_VULKAN)
    # Playbook M2 CI gate: 120 frames on lavapipe, zero validation messages
    # (core + synchronization), readback verified. Skips (exit 4) without Vulkan.
    add_test(NAME smoke.sandbox_vulkan_headless
             COMMAND xv_sandbox --backend=vulkan --headless --frames=120 --strict)
    set_tests_properties(smoke.sandbox_vulkan_headless PROPERTIES
      LABELS "smoke;vulkan" SKIP_RETURN_CODE 4 ENVIRONMENT "${XV_TEST_ENVIRONMENT}")
  endif()
endif()
