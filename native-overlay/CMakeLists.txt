cmake_minimum_required(VERSION 3.10)
project(tvcast-overlay C)
set(CMAKE_C_STANDARD 11)
find_package(PkgConfig REQUIRED)
pkg_check_modules(SDL2 REQUIRED sdl2)
add_executable(tvcast-overlay src/main.c)
target_include_directories(tvcast-overlay PRIVATE ${SDL2_INCLUDE_DIRS})
# static SDL2: the TV has no libSDL2; only libc-family deps remain
target_link_libraries(tvcast-overlay
  -Wl,-Bstatic ${SDL2_LIBRARY_DIRS}/libSDL2.a -Wl,-Bdynamic m dl pthread rt)
