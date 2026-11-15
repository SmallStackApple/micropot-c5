#!/bin/sh
# Manual wrapper for the wolfSSH compatibility patch. The same CMake script is
# run automatically by the top-level CMakeLists.txt during configure, so normal
# `idf.py build` runs need no manual step.
#
# Usage:
#     tools/patch_wolfssh.sh
set -e
exec cmake -P "$(dirname "$0")/patch_wolfssh.cmake"
