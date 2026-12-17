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
  src/hud_tx.cpp
)
target_link_libraries(xbox-dj-midi PRIVATE PkgConfig::SDL3 PkgConfig::ALSA)

# Optional native HUD overlay: fullscreen click-through Cairo layer-shell
# overlay fed by the UDP state broadcaster in xbox-dj-midi and positioned via
# the Hyprland IPC socket. xbox-dj-midi itself stays free of GTK deps.
pkg_check_modules(GTK4_LAYER gtk4 gtk4-layer-shell-0)
pkg_check_modules(JSONGLIB json-glib-1.0)
if(GTK4_LAYER_FOUND AND JSONGLIB_FOUND)
  add_executable(xbox-dj-hud src/hud_overlay.cpp)
  target_link_libraries(xbox-dj-hud PRIVATE
    ${GTK4_LAYER_LINK_LIBRARIES} ${JSONGLIB_LINK_LIBRARIES})
  target_include_directories(xbox-dj-hud PRIVATE
    ${GTK4_LAYER_INCLUDE_DIRS} ${JSONGLIB_INCLUDE_DIRS})
  target_compile_options(xbox-dj-hud PRIVATE
    ${GTK4_LAYER_CFLAGS_OTHER} ${JSONGLIB_CFLAGS_OTHER})
else()
  message(STATUS "gtk4 / gtk4-layer-shell-0 / json-glib-1.0 not found: skipping xbox-dj-hud")
endif()

enable_testing()

# mapper is pure C++ (no SDL/ALSA): unit tests link only the mapper.
add_executable(test_mapper tests/test_mapper.cpp src/mapper.cpp)
target_compile_options(test_mapper PRIVATE -Wall -Wextra)
add_test(NAME mapper COMMAND test_mapper)
