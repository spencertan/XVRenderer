# xv_add_header_isolation_test(<target> <include_root> <link_libs...>)
# Compiles every public header as its own translation unit, linking only the
# given libraries. Proves headers are self-contained and that no backend or
# windowing-library include paths are needed to consume them (ADR-001).
function(xv_add_header_isolation_test target include_root)
  file(GLOB_RECURSE _headers RELATIVE "${include_root}" CONFIGURE_DEPENDS "${include_root}/xv/*.hpp")
  set(_sources)
  foreach(_header IN LISTS _headers)
    string(MAKE_C_IDENTIFIER "${_header}" _id)
    set(_tu "${CMAKE_CURRENT_BINARY_DIR}/header_isolation/${_id}.cpp")
    file(CONFIGURE OUTPUT "${_tu}" CONTENT "#include <${_header}>\n#include <${_header}> // include guard check\n")
    list(APPEND _sources "${_tu}")
  endforeach()
  add_library(${target} OBJECT ${_sources})
  target_link_libraries(${target} PRIVATE ${ARGN})
  xv_set_warnings(${target})
endfunction()
