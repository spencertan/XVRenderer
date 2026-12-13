# Third-party dependencies, pinned by commit SHA (tag noted alongside).
# Bump one dependency per PR and note it in the PR description.
include(FetchContent)
set(FETCHCONTENT_QUIET ON)

# --- GLM 1.0.1 (header-only use) -------------------------------------------
set(GLM_BUILD_TESTS   OFF CACHE BOOL "" FORCE)
set(GLM_BUILD_LIBRARY OFF CACHE BOOL "" FORCE)
set(GLM_BUILD_INSTALL OFF CACHE BOOL "" FORCE)
set(GLM_ENABLE_CXX_20 OFF CACHE BOOL "" FORCE)
FetchContent_Declare(glm
  GIT_REPOSITORY https://github.com/g-truc/glm.git
  GIT_TAG        0af55ccecd98d4e5a8d1fad7de25ba429d60e863 # 1.0.1
  SYSTEM)
FetchContent_MakeAvailable(glm)

# --- GLFW 3.4 (built from source; no graphics API context) ------------------
if(XV_BUILD_PLATFORM)
  set(GLFW_BUILD_DOCS     OFF CACHE BOOL "" FORCE)
  set(GLFW_BUILD_TESTS    OFF CACHE BOOL "" FORCE)
  set(GLFW_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
  set(GLFW_INSTALL        OFF CACHE BOOL "" FORCE)
  FetchContent_Declare(glfw
    GIT_REPOSITORY https://github.com/glfw/glfw.git
    GIT_TAG        7b6aead9fb88b3623e3b3725ebb42670cbe4c579 # 3.4
    SYSTEM)
  FetchContent_MakeAvailable(glfw)
endif()

# --- Catch2 v3.7.1 (tests only) ---------------------------------------------
if(XV_BUILD_TESTS)
  set(CATCH_INSTALL_DOCS    OFF CACHE BOOL "" FORCE)
  set(CATCH_INSTALL_EXTRAS  OFF CACHE BOOL "" FORCE)
  FetchContent_Declare(Catch2
    GIT_REPOSITORY https://github.com/catchorg/Catch2.git
    GIT_TAG        fa43b77429ba76c462b1898d6cd2f2d7a9416b14 # v3.7.1
    SYSTEM)
  FetchContent_MakeAvailable(Catch2)
  list(APPEND CMAKE_MODULE_PATH "${catch2_SOURCE_DIR}/extras")
endif()
