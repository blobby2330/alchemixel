cmake_minimum_required(VERSION 3.22)
project(alchemixel LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

option(ALX_BUILD_TESTS "Build the headless sim tests" ON)
option(ALX_BUILD_GDEXTENSION "Build the Godot GDExtension (needs extern/godot-cpp)" ON)

# godot-cpp links the MSVC runtime statically by default; every target must match.
if(MSVC)
  set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded" CACHE STRING "" FORCE)
endif()

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "" FORCE)
endif()

# ---- Box2D v3 (submodule, MIT): rigid bodies for vessels
if(NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/extern/box2d/CMakeLists.txt")
  message(FATAL_ERROR "extern/box2d is missing. Run: git submodule update --init")
endif()
set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
set(BOX2D_VALIDATE OFF CACHE BOOL "" FORCE)
add_subdirectory(extern/box2d EXCLUDE_FROM_ALL)

# ---- Engine-agnostic simulation core
add_library(alx_sim STATIC
  sim/src/material.cpp
  sim/src/thread_pool.cpp
  sim/src/world.cpp
  sim/src/vessels.cpp
  sim/src/physics.cpp
  sim/src/pressure.cpp
  sim/src/glass.cpp
  sim/src/air.cpp
  sim/src/tools.cpp
  sim/src/lift.cpp
  sim/src/clamp.cpp
  sim/src/fittings.cpp
  sim/src/lines.cpp
)
target_include_directories(alx_sim PUBLIC sim/include PRIVATE extern sim/src)
find_package(Threads REQUIRED)
target_link_libraries(alx_sim PUBLIC Threads::Threads PRIVATE box2d)
if(MSVC)
  target_compile_options(alx_sim PRIVATE /W4 /permissive-)
else()
  target_compile_options(alx_sim PRIVATE -Wall -Wextra)
endif()

# ---- Headless tests
if(ALX_BUILD_TESTS)
  enable_testing()
  add_executable(alx_tests sim/tests/test_main.cpp)
  set_target_properties(alx_tests PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests")
  target_link_libraries(alx_tests PRIVATE alx_sim)
  target_compile_definitions(alx_tests PRIVATE
    ALX_SUBSTANCES_DIR="${CMAKE_CURRENT_SOURCE_DIR}/game/data/substances"
    ALX_REACTIONS_PATH="${CMAKE_CURRENT_SOURCE_DIR}/game/data/reactions.toml")
  add_test(NAME sim COMMAND alx_tests)
endif()

# ---- Godot GDExtension
if(ALX_BUILD_GDEXTENSION)
  if(NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/extern/godot-cpp/CMakeLists.txt")
    message(FATAL_ERROR "extern/godot-cpp is missing. Run: git submodule update --init")
  endif()
  add_subdirectory(extern/godot-cpp)
  add_library(alchemixel SHARED
    gdext/src/register_types.cpp
    gdext/src/sim_world.cpp
    gdext/src/gif_recorder.cpp
    gdext/src/cell_layer.cpp
  )
  target_link_libraries(alchemixel PRIVATE alx_sim godot-cpp)
  target_include_directories(alchemixel PRIVATE extern)
  set(ALX_BIN_DIR "${CMAKE_CURRENT_SOURCE_DIR}/game/bin")
  set_target_properties(alchemixel PROPERTIES
    PREFIX ""
    OUTPUT_NAME "alchemixel.${CMAKE_SYSTEM_NAME}"
    LIBRARY_OUTPUT_DIRECTORY "${ALX_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${ALX_BIN_DIR}"
    LIBRARY_OUTPUT_DIRECTORY_DEBUG "${ALX_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY_DEBUG "${ALX_BIN_DIR}"
    LIBRARY_OUTPUT_DIRECTORY_RELEASE "${ALX_BIN_DIR}"
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${ALX_BIN_DIR}"
  )
endif()
