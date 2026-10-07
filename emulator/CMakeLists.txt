cmake_minimum_required(VERSION 3.20)
project(x32emu LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

add_executable(x32emu
  src/main.cpp
  src/dcp/md5.cpp
  src/dcp/rolling_cipher.cpp
  src/dcp/container.cpp
  src/dsp/sharc_core.cpp
  src/emu/elf32.cpp
  src/emu/qemu_runner.cpp
  src/ldr/dsp_ldr.cpp
  src/model/board.cpp
  src/model/boot_config.cpp
  src/model/sd_image.cpp
)

target_include_directories(x32emu PRIVATE src)

if(MSVC)
  target_compile_options(x32emu PRIVATE /W4 /utf-8)
else()
  target_compile_options(x32emu PRIVATE -Wall -Wextra -O2)
endif()
