# xv_set_warnings(<target>): strict warning set for first-party code only.
# Third-party headers must be consumed as SYSTEM includes so they are exempt.
function(xv_set_warnings target)
  if(MSVC AND NOT CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
    set(_warnings
      /W4 /permissive-
      /w14242 /w14254 /w14263 /w14265 /w14287 /we4289 /w14296 /w14311
      /w14545 /w14546 /w14547 /w14549 /w14555 /w14619 /w14640 /w14826
      /w14905 /w14906 /w14928
      /external:anglebrackets /external:W0)
    if(XV_WARNINGS_AS_ERRORS)
      list(APPEND _warnings /WX)
    endif()
  elseif(MSVC) # clang-cl
    set(_warnings /W4 -Wno-c++98-compat -Wno-c++98-compat-pedantic)
    if(XV_WARNINGS_AS_ERRORS)
      list(APPEND _warnings /WX)
    endif()
  else()
    set(_warnings
      -Wall -Wextra -Wpedantic
      -Wshadow -Wconversion -Wsign-conversion
      -Wnon-virtual-dtor -Wold-style-cast -Wcast-align
      -Woverloaded-virtual -Wnull-dereference -Wdouble-promotion
      -Wimplicit-fallthrough -Wformat=2)
    if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
      list(APPEND _warnings
        -Wduplicated-cond -Wduplicated-branches -Wlogical-op -Wuseless-cast)
    endif()
    if(XV_WARNINGS_AS_ERRORS)
      list(APPEND _warnings -Werror)
    endif()
  endif()
  target_compile_options(${target} PRIVATE $<$<COMPILE_LANGUAGE:CXX>:${_warnings}>)
endfunction()
