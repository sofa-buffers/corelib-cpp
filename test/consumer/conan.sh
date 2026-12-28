#!/usr/bin/env bash
# Creates the Conan package and builds the consumer against it.
# Requires: conan 2, cmake 3.15+ (for the toolchain file Conan writes).
set -euo pipefail
HERE=$(cd "$(dirname "$0")" && pwd)
WORK=$(mktemp -d)
trap 'rm -rf "$WORK"' EXIT
export CONAN_HOME="$WORK/home"

conan --version
conan profile detect
conan create "$HERE/../.." -s compiler.cppstd=20
version=$(conan inspect "$HERE/../.." | sed -n 's/^version: //p')
conan install --requires="sofa-buffers-corelib-cpp/$version" -s compiler.cppstd=20 \
    -g CMakeDeps -g CMakeToolchain -of "$WORK/conan"
cmake -S "$HERE" -B "$WORK/build" -DCMAKE_BUILD_TYPE=Release -DCONSUMER_INSTALLED=ON \
    -DCMAKE_TOOLCHAIN_FILE="$WORK/conan/conan_toolchain.cmake"
cmake --build "$WORK/build"
"$WORK/build/consumer"
echo "conan consumer test OK"
