#!/usr/bin/env bash
# Usage: test/consumer/run.sh [cmake]
set -euo pipefail
CMAKE=${1:-cmake}
HERE=$(cd "$(dirname "$0")" && pwd)
ROOT=$HERE/../..
WORK=$(mktemp -d)
trap 'rm -rf "$WORK"' EXIT

echo "== consumer test with CMake $("$CMAKE" --version | awk 'NR==1 {print $3}')"

configure() { # <dir> <source> <cmake args...>
    local dir=$1 src=$2; shift 2
    mkdir -p "$dir"
    (cd "$dir" && "$CMAKE" "$@" "$src" >configure.log 2>&1) || { cat "$dir/configure.log"; return 1; }
}
build() { # <dir> <cmake args...>
    "$CMAKE" --build "$@" >"$1/build.log" 2>&1 || { cat "$1/build.log"; return 1; }
}

# The library is header-only C++: a C++ project must not need a C compiler.
echo "-- add_subdirectory"
CC=/bin/false configure "$WORK/sub" "$HERE"
build "$WORK/sub"
"$WORK/sub/consumer"

echo "-- installed package"
configure "$WORK/lib" "$ROOT" -DSOFAB_BUILD_TESTING=OFF -DCMAKE_INSTALL_PREFIX="$WORK/prefix"
build "$WORK/lib" --target install
CC=/bin/false configure "$WORK/pkg" "$HERE" -DCONSUMER_INSTALLED=ON -DCMAKE_PREFIX_PATH="$WORK/prefix"
build "$WORK/pkg"
"$WORK/pkg/consumer"
echo "consumer test OK"
