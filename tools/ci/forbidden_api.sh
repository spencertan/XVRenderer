#!/usr/bin/env bash
# CI gates from ADR-001 / ADR-002 (playbook §2.1 rules 3-4).
#
#  1. Clean break: no OpenGL symbols, headers or loaders anywhere in tracked
#     sources (GLFW_NO_API / GLFW_INCLUDE_NONE are allowed).
#  2. Backend locality: Vulkan identifiers in C/C++ code only under
#     src/rhi_vulkan/ (and tests/vulkan/, which test that backend). Build
#     scripts may name the backend's files and dependencies.
#  3. No prebuilt binaries in the tree.
#
# Usage: tools/ci/forbidden_api.sh   (run from anywhere inside the repo)
set -euo pipefail
cd "$(git rev-parse --show-toplevel)"

status=0

# Source files subject to the gates. Docs, this script and the submodule are exempt.
mapfile -t sources < <(git ls-files -- \
  '*.c' '*.cc' '*.cpp' '*.cxx' '*.h' '*.hh' '*.hpp' '*.hxx' '*.inl' '*.mm' '*.m' \
  '*.cmake' 'CMakeLists.txt' '*/CMakeLists.txt' '*.slang' '*.hlsl' '*.glsl' '*.json' \
  | grep -v -E '^(docs/|Dep/|tools/ci/)' || true)

report() {
  echo "::error::$1"
  echo "$2" | sed 's/^/    /'
  status=1
}

if [[ ${#sources[@]} -gt 0 ]]; then
  # 1. OpenGL
  gl_pattern='\b(gl[A-Z][A-Za-z0-9_]*|GL_[A-Z0-9_]+|GLFW_OPENGL[A-Z0-9_]*|GLFW_CONTEXT_[A-Z0-9_]+|GLFW_INCLUDE_GL[A-Z0-9_]*)\b|<(GL|OpenGL|GLES[0-9]*)/|\b(glad|glew|gl3w)\b'
  if hits=$(grep -n -E "$gl_pattern" "${sources[@]}"); then
    report "OpenGL is forbidden (ADR-002 clean break)" "$hits"
  fi

  # 2. Vulkan locality
  vk_pattern='\b(vk[A-Z][A-Za-z0-9_]*|Vk[A-Z][A-Za-z0-9_]*|VK_[A-Z0-9_]+)\b|<vulkan/'
  mapfile -t code < <(printf '%s\n' "${sources[@]}" | grep -v -E '(\.cmake|CMakeLists\.txt|\.json)$' || true)
  if [[ ${#code[@]} -gt 0 ]] &&
     hits=$(grep -n -E "$vk_pattern" "${code[@]}" | grep -v -E '^(src/rhi_vulkan|tests/vulkan)/'); then
    report "Vulkan identifiers outside src/rhi_vulkan/ (ADR-001)" "$hits"
  fi
fi

# 3. Binaries
if hits=$(git ls-files | grep -E '\.(lib|dll|dylib|so|a|exe|pdb|obj|o)$'); then
  report "Prebuilt binaries must not be committed (ADR-002)" "$hits"
fi

if [[ $status -eq 0 ]]; then
  echo "forbidden_api: OK (${#sources[@]} files checked)"
fi
exit $status
