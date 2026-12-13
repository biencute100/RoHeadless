# RoHeadless — top-level CMake superbuild.
#
# Builds the headless Roblox runtime + RakNet client together and registers the
# unit test suite with CTest:
#
#   git submodule update --init --recursive
#   cmake -S . -B build-win -G Ninja -DCMAKE_BUILD_TYPE=Release -DRBX_VIEWER=OFF
#   cmake --build build-win --target roblox -j
#   ctest --test-dir build-win --output-on-failure
cmake_minimum_required(VERSION 3.21)
project(roheadless LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

include(CTest)

# Jolt Physics (MIT) — library only, no GPU compute backends.
set(OVERRIDE_CXX_FLAGS OFF CACHE BOOL "" FORCE)
set(INTERPROCEDURAL_OPTIMIZATION OFF CACHE BOOL "" FORCE)
set(ENABLE_ALL_WARNINGS OFF CACHE BOOL "" FORCE)
set(JPH_BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
set(JPH_USE_DX12 OFF CACHE BOOL "" FORCE)
set(JPH_USE_VK OFF CACHE BOOL "" FORCE)
set(JPH_USE_MTL OFF CACHE BOOL "" FORCE)
set(JPH_USE_CPU_COMPUTE OFF CACHE BOOL "" FORCE)
set(ENABLE_INSTALL OFF CACHE BOOL "" FORCE)
add_subdirectory(third_party/jolt/Build ${CMAKE_BINARY_DIR}/jolt)

add_subdirectory(rbx_runtime)
add_subdirectory(client)

if(BUILD_TESTING)
    add_subdirectory(tests)
endif()
