cmake_minimum_required(VERSION 3.20)
project(x32emu LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

option(X32_PORTABLE "Build portable release binaries (no -march=native)" ON)

find_package(Python3 COMPONENTS Interpreter REQUIRED)

set(X32_JIT_HDR_DIR "${CMAKE_CURRENT_BINARY_DIR}/generated")
set(X32_JIT_HDR_FILE "${X32_JIT_HDR_DIR}/dsp/jit_embedded_headers.h")

add_custom_command(
  OUTPUT "${X32_JIT_HDR_FILE}"
  COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/gen_jit_headers.py"
          "${CMAKE_CURRENT_SOURCE_DIR}/src" "${X32_JIT_HDR_FILE}"
  DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/tools/gen_jit_headers.py"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/ldr/dsp_ldr.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/dsp/sharc_core.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/dsp/sharc_ops_inl.h"
  COMMENT "Generating embedded JIT headers"
  VERBATIM
)

add_executable(x32emu
  src/main.cpp
  src/dcp/md5.cpp
  src/dcp/rolling_cipher.cpp
  src/dcp/container.cpp
  src/dsp/dsp_server.cpp
  src/dsp/xusb_usbip.cpp
  src/stagebox/aes50_link.cpp
  src/stagebox/aes50_control.cpp
  src/stagebox/s16_core.cpp
  src/stagebox/s16_server.cpp
  src/dsp/sharc_core.cpp
  src/dsp/sharc_jit.cpp
  src/emu/elf32.cpp
  src/emu/qemu_runner.cpp
  src/ldr/dsp_ldr.cpp
  src/model/board.cpp
  src/model/boot_config.cpp
  src/model/sd_image.cpp
  "${X32_JIT_HDR_FILE}"
)

if(WIN32)
  if(MINGW)
    enable_language(RC)
    target_sources(x32emu PRIVATE src/win/x32emu.rc)
  endif()
  target_sources(x32emu PRIVATE src/win/supervise.cpp)
else()
  target_sources(x32emu PRIVATE
    third_party/usbip-server/src/lib/tcpip_server.c
    third_party/usbip-server/src/lib/usbip_device.c
    third_party/usbip-server/src/lib/usbip_protocol.c
    third_party/usbip-server/src/lib/usbip_server.c
  )
endif()

target_include_directories(x32emu PRIVATE src third_party/usbip-server/include third_party/usbip-server/src/lib "${X32_JIT_HDR_DIR}")

if(MSVC)
  target_compile_options(x32emu PRIVATE /W4 /O2 /utf-8)
elseif(APPLE)
  target_compile_options(x32emu PRIVATE -Wall -Wextra -O3 -fno-math-errno -fno-trapping-math)
elseif(X32_PORTABLE AND CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64")
  target_compile_options(x32emu PRIVATE -Wall -Wextra -O3 -march=x86-64-v2 -fno-math-errno -fno-trapping-math)
elseif(NOT X32_PORTABLE AND CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64")
  target_compile_options(x32emu PRIVATE -Wall -Wextra -O3 -march=native -fno-math-errno -fno-trapping-math)
else()
  target_compile_options(x32emu PRIVATE -Wall -Wextra -O3 -fno-math-errno -fno-trapping-math)
endif()

if(WIN32)
  target_compile_definitions(x32emu PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0601)
  target_link_libraries(x32emu PRIVATE ws2_32 winmm)
  if(MINGW)
    # As on Linux; the 2 MB default is smaller than the DSP and stage box state kept on the stack.
    target_link_options(x32emu PRIVATE -static -s -Wl,--stack,16777216)
  endif()

  add_executable(x32panel WIN32
    src/panel/surface_proto.cpp
    src/panel/vnc_client.cpp
    src/panel/win32_panel.cpp
  )
  target_include_directories(x32panel PRIVATE src)
  target_compile_definitions(x32panel PRIVATE
    WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0601)
  target_link_libraries(x32panel PRIVATE user32 gdi32 ws2_32)
  if(MSVC)
    target_compile_options(x32panel PRIVATE /W4 /O2 /utf-8)
  elseif(X32_PORTABLE AND CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64")
    target_compile_options(x32panel PRIVATE -Wall -Wextra -O3 -march=x86-64-v2)
  else()
    target_compile_options(x32panel PRIVATE -Wall -Wextra -O3)
  endif()
elseif(APPLE)
  enable_language(OBJCXX)
  target_link_libraries(x32emu PRIVATE
    "-framework CoreAudio"
    "-framework AudioToolbox"
    "-framework CoreFoundation")

  add_executable(x32panel
    src/panel/surface_proto.cpp
    src/panel/vnc_client.cpp
    src/panel/macos_panel.mm
  )
  target_include_directories(x32panel PRIVATE src)
  set_source_files_properties(src/panel/macos_panel.mm PROPERTIES
    COMPILE_FLAGS "-fobjc-arc -fobjc-weak"
  )
  target_compile_options(x32panel PRIVATE -Wall -Wextra -O3)
  target_link_libraries(x32panel PRIVATE
    "-framework Cocoa"
    "-framework QuartzCore"
  )
elseif(UNIX)
  find_package(Threads REQUIRED)
  find_package(PkgConfig REQUIRED)
  pkg_check_modules(PULSE_SIMPLE REQUIRED IMPORTED_TARGET libpulse-simple)
  pkg_check_modules(PIPEWIRE QUIET IMPORTED_TARGET libpipewire-0.3)
  pkg_check_modules(SDL2 REQUIRED IMPORTED_TARGET sdl2)
  pkg_check_modules(SDL2_TTF REQUIRED IMPORTED_TARGET SDL2_ttf)

  target_link_libraries(x32emu PRIVATE
    Threads::Threads
    ${CMAKE_DL_LIBS}
    PkgConfig::PULSE_SIMPLE
  )
  if(PIPEWIRE_FOUND)
    target_compile_definitions(x32emu PRIVATE X32_HAVE_PIPEWIRE=1)
    target_link_libraries(x32emu PRIVATE PkgConfig::PIPEWIRE)
  endif()

  add_executable(x32panel
    src/panel/surface_proto.cpp
    src/panel/vnc_client.cpp
    src/panel/linux_panel.cpp
  )
  target_include_directories(x32panel PRIVATE src)
  if(X32_PORTABLE AND CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64")
    target_compile_options(x32panel PRIVATE -Wall -Wextra -O3 -march=x86-64-v2)
  elseif(NOT X32_PORTABLE AND CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64")
    target_compile_options(x32panel PRIVATE -Wall -Wextra -O3 -march=native)
  else()
    target_compile_options(x32panel PRIVATE -Wall -Wextra -O3)
  endif()
  target_link_libraries(x32panel PRIVATE
    Threads::Threads
    PkgConfig::SDL2
    PkgConfig::SDL2_TTF
  )
endif()

# Cross-platform native desktop launcher app (x32launcher)
if(WIN32)
  add_executable(x32launcher WIN32
    src/launcher/launcher_core.cpp
    src/launcher/win32_launcher.cpp
  )
  target_include_directories(x32launcher PRIVATE src)
  target_compile_definitions(x32launcher PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0601)
  target_link_libraries(x32launcher PRIVATE user32 gdi32 comdlg32 shell32)
  if(MSVC)
    target_compile_options(x32launcher PRIVATE /W4 /O2 /utf-8)
  else()
    target_compile_options(x32launcher PRIVATE -Wall -Wextra -O2)
    if(MINGW)
      target_link_options(x32launcher PRIVATE -static -s)
    endif()
  endif()
elseif(APPLE)
  add_executable(x32launcher
    src/launcher/launcher_core.cpp
    src/launcher/macos_launcher.mm
  )
  target_include_directories(x32launcher PRIVATE src)
  set_source_files_properties(src/launcher/macos_launcher.mm PROPERTIES
    COMPILE_FLAGS "-fobjc-arc -fobjc-weak"
  )
  target_compile_options(x32launcher PRIVATE -Wall -Wextra -O2)
  target_link_libraries(x32launcher PRIVATE "-framework Cocoa")
else()
  find_package(Threads REQUIRED)
  add_executable(x32launcher
    src/launcher/launcher_core.cpp
    src/launcher/linux_launcher.cpp
  )
  target_include_directories(x32launcher PRIVATE src)
  target_compile_options(x32launcher PRIVATE -Wall -Wextra -O2)
  target_link_libraries(x32launcher PRIVATE
    Threads::Threads
    PkgConfig::SDL2
    PkgConfig::SDL2_TTF
  )
endif()
