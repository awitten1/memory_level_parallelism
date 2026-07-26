cmake_minimum_required(VERSION 3.20)
project(memory_level_parallelism CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "" FORCE)
endif()

add_executable(mlp src/mlp.cpp)

# The measurement only means anything if the chase kernel is compiled tightly:
# pointers in registers, the K loads emitted back to back, no bounds work in
# between. -O3 plus native tuning gets us there.
target_compile_options(mlp PRIVATE -O3 -fno-omit-frame-pointer -Wall -Wextra)

include(CheckCXXCompilerFlag)
check_cxx_compiler_flag("-march=native" HAVE_MARCH_NATIVE)
check_cxx_compiler_flag("-mcpu=native" HAVE_MCPU_NATIVE)
if(HAVE_MARCH_NATIVE)
  target_compile_options(mlp PRIVATE -march=native)
elseif(HAVE_MCPU_NATIVE)
  target_compile_options(mlp PRIVATE -mcpu=native)
endif()

find_package(Threads REQUIRED)
target_link_libraries(mlp PRIVATE Threads::Threads)
