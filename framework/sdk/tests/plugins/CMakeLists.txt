# The GSDF test plugins and the reference recordings the SDK's DSP is judged by.
# Configure it on its own: cmake -G Ninja -S <this folder> -B build. It builds against the SDK it sits in.
cmake_minimum_required(VERSION 3.21) # the SDK's own minimum: ../../CMakeLists.txt

# Universal binary (REQ-08: arm64 and x86_64 in one binary). Before project().
set(CMAKE_OSX_ARCHITECTURES "arm64;x86_64" CACHE STRING "Universal binary (REQ-08)")
# macOS 12.0 and later (REQ-08). Before project().
set(CMAKE_OSX_DEPLOYMENT_TARGET "12.0" CACHE STRING "Minimum macOS version (REQ-08)")

# A Release build unless asked otherwise, whatever the generator. `--config
# Release` chooses only with Visual Studio and Xcode; Ninja (what VS Code and
# Visual Studio's folder view use) and Makefiles (the default on Linux and
# macOS) build what CMAKE_BUILD_TYPE said at configure time and ignore it.
# Left unset, that was Debug with MSVC -- a plugin linked to the debug
# runtime, which no machine without Visual Studio can load -- and no
# optimisation at all with gcc and clang. Before project(), which would
# otherwise fill it in.
get_property(_multiConfig GLOBAL PROPERTY GENERATOR_IS_MULTI_CONFIG)
if(NOT _multiConfig AND NOT DEFINED CMAKE_BUILD_TYPE AND NOT DEFINED ENV{CMAKE_BUILD_TYPE})
  set(CMAKE_BUILD_TYPE Release CACHE STRING "Debug, Release, RelWithDebInfo or MinSizeRel")
endif()

# 0.1.0: the version the test plugins shipped as, before they moved into the SDK.
project(GSDFTestPlugins VERSION 0.1.0 LANGUAGES C CXX)
# The one place the version lives: plugin descriptors read it, never a typed copy.
add_compile_definitions(GSDF_TEST_PLUGINS_VERSION="${PROJECT_VERSION}")
set(CMAKE_CXX_STANDARD 17) # the SDK is C++17
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# The SDK is the one this folder sits in (sdk/tests/plugins): no pinned copy, the plugins build in-tree.
set(GSDF_SDK_SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/../.." CACHE PATH "The sdk/ folder the plugins are built against")
add_subdirectory("${GSDF_SDK_SOURCE}" gsdf-sdk EXCLUDE_FROM_ALL)

add_library(gsdf_test_plugins_common INTERFACE)
target_include_directories(gsdf_test_plugins_common INTERFACE "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(gsdf_test_plugins_common INTERFACE gsdf_sdk)

enable_testing()
add_subdirectory(test)
add_subdirectory(test_instrument)
# GSDF Bench, the SDK's own (sdk/tools/bench/plugin.cpp): built and installed with the test plugins, in no
# product's release.
gsdf_add_bench()
add_subdirectory(tests)
