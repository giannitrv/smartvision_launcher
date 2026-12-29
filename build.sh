#!/bin/bash
set -e

# ==============================================================================
# SmartVision Launcher Cross-Compilation Build Script
# This script uses Docker to cross-compile the SmartVision Launcher for Rockchip RK3576
# without polluting the host machine's environment.
# ==============================================================================

IMAGE_NAME="smartvision_launcher_cross_compiler"

# Parse optional build type argument: release (default), debug, relwithdebinfo
ARG_TYPE="${1:-release}"
case "${ARG_TYPE,,}" in
    release)
        CMAKE_BUILD_TYPE="Release"
        BUILD_DIR="build_aarch64"
        ;;
    debug)
        CMAKE_BUILD_TYPE="Debug"
        BUILD_DIR="build_aarch64_debug"
        ;;
    relwithdebinfo)
        CMAKE_BUILD_TYPE="RelWithDebInfo"
        BUILD_DIR="build_aarch64_relwithdebinfo"
        ;;
    -h|--help)
        echo "Usage: $0 [release|debug|relwithdebinfo]"
        exit 0
        ;;
    *)
        echo "Error: Unknown build type '${ARG_TYPE}'."
        echo "Usage: $0 [release|debug|relwithdebinfo]"
        exit 1
        ;;
esac

# 1. Build/update the Docker image (uses cache if no Dockerfile changes exist)
echo "Ensuring Docker image '${IMAGE_NAME}' is built and up-to-date..."
docker build -t ${IMAGE_NAME} .

# 2. Re-create the isolated build directory
mkdir -p ${BUILD_DIR}

echo "Starting cross-compilation (${CMAKE_BUILD_TYPE}) inside Docker container..."

# 3. Run CMake and Make inside the container
# The container mounts the current directory $(pwd) to /work
docker run --rm \
    --user $(id -u):$(id -g) \
    -v "$(pwd)":/work \
    ${IMAGE_NAME} \
    bash -c "
        cd /work/${BUILD_DIR} && \
        cmake .. \
            -DCMAKE_BUILD_TYPE=${CMAKE_BUILD_TYPE} \
            -DCMAKE_CXX_COMPILER=aarch64-linux-gnu-g++ \
            -DCMAKE_C_COMPILER=aarch64-linux-gnu-gcc && \
        make -j\$(nproc)
    "

echo -e "\n========================================================"
echo "Build (${CMAKE_BUILD_TYPE}) finished successfully!"
echo "The cross-compiled executable is located at: ./${BUILD_DIR}/smartvision_launcher"
echo "You can copy this file to your Rockchip board via SCP."
echo "========================================================"
