#!/bin/bash
# Sourced by run-tests.sh and build-and-install.command: `build_id` prints one id for "this source,
# built this way". A test pass is recorded against it, so a pass only counts for the same source
# (tracked and new files, committed or not: one git tree id), the same submodule contents
# (including uncommitted changes inside them) and the same build configuration (build type,
# compiler, flags and SliceLab's options from build/CMakeCache.txt). Run from the repo's root.

build_id() {
  local idx tree subs config
  idx=$(mktemp)
  cp "$(git rev-parse --git-dir)/index" "$idx"
  GIT_INDEX_FILE="$idx" git add -A >/dev/null 2>&1
  tree=$(GIT_INDEX_FILE="$idx" git write-tree)
  rm -f "$idx"
  # a submodule's commit is in the tree; its uncommitted changes are not
  subs=$(git submodule foreach --quiet --recursive 'echo "$sm_path"; git diff HEAD 2>/dev/null; git status --porcelain' 2>/dev/null | git hash-object --stdin)
  config=$(grep -E '^(CMAKE_BUILD_TYPE|CMAKE_CXX_COMPILER|CMAKE_C_COMPILER|CMAKE_CXX_FLAGS[A-Z_]*|CMAKE_OSX_[A-Z_]+|SLICELAB_[A-Z_]+):' \
             build/CMakeCache.txt 2>/dev/null | sort | git hash-object --stdin)
  printf '%s-%s-%s\n' "$tree" "${subs:0:12}" "${config:0:12}"
}
