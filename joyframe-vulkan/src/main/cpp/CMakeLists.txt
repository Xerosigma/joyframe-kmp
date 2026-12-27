# SPDX-License-Identifier: Apache-2.0
# Modified in the Xerosigma fork: adds the Android Surface host (2026-12-26).
cmake_minimum_required(VERSION 3.22.1)
project(joyframe_vulkan LANGUAGES CXX)
add_library(joyframe_vulkan SHARED renderer.cpp surface_host.cpp)
target_compile_features(joyframe_vulkan PRIVATE cxx_std_17)
target_compile_options(joyframe_vulkan PRIVATE -Wall -Wextra -fexceptions)
target_link_libraries(joyframe_vulkan PRIVATE vulkan android dl)
