# webOS TV Cast — native transparent overlay (v2)
# Built with the webosbrew native-toolchain (Docker):
#   https://github.com/webosbrew/native-toolchain
cmake_minimum_required(VERSION 3.10)
project(tvcast-overlay C)

set(CMAKE_C_STANDARD 11)

find_package(PkgConfig REQUIRED)
pkg_check_modules(SDL2 REQUIRED sdl2)
pkg_check_modules(LS2 REQUIRED luna-service2)

add_executable(tvcast-overlay src/main.c)
target_include_directories(tvcast-overlay PRIVATE ${SDL2_INCLUDE_DIRS} ${LS2_INCLUDE_DIRS})
target_link_libraries(tvcast-overlay ${SDL2_LIBRARIES} ${LS2_LIBRARIES})
