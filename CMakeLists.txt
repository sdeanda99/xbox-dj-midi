cmake_minimum_required(VERSION 3.20)
project(xbox_dj_midi LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

add_compile_options(-Wall -Wextra)

find_package(PkgConfig REQUIRED)
pkg_check_modules(SDL3 REQUIRED IMPORTED_TARGET sdl3)
pkg_check_modules(ALSA REQUIRED IMPORTED_TARGET alsa)

add_executable(xbox-dj-midi
  src/main.cpp
  src/self_test.cpp
  src/mapper.cpp
  src/midi_out.cpp
  src/usb_probe.cpp
)
target_link_libraries(xbox-dj-midi PRIVATE PkgConfig::SDL3 PkgConfig::ALSA)

enable_testing()

# mapper is pure C++ (no SDL/ALSA): unit tests link only the mapper.
add_executable(test_mapper tests/test_mapper.cpp src/mapper.cpp)
target_compile_options(test_mapper PRIVATE -Wall -Wextra)
add_test(NAME mapper COMMAND test_mapper)
