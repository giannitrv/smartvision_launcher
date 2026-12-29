cmake_minimum_required(VERSION 3.15)
# C: the rknn utils and image libraries are C sources
project(SmartVisionLauncher LANGUAGES C CXX)

# Set standard C++ features
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Ensure executables and libraries are placed in the top-level build directory
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR})
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/lib)
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/lib)

# Source files
add_executable(smartvision_launcher
    smartvision_launcher/main.cc
    smartvision_launcher/launcher.cc
    smartvision_launcher/can_bus.cc
    smartvision_launcher/bootloader_node.cc
    smartvision_launcher/firmware_image.cc
)

if(NOT TARGET_SOC)
    set(TARGET_SOC "rk3576") # Default to RK3576 as used in build.sh
    message(STATUS "TARGET_SOC not set, defaulting to ${TARGET_SOC}")
endif()

