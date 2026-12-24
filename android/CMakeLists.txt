# The Android build of matterm (android/README.md): SDL2 and SDL2_ttf from their source releases,
# then matterm itself with only what runs on a phone. tools/android/build-apk.sh configures this
# with the NDK's toolchain file once per ABI and packs the result into an APK.
cmake_minimum_required(VERSION 3.23)
project(matterm-android LANGUAGES C CXX)

set(MATTERM_SDL2_SOURCE "" CACHE PATH "SDL2 source release (tools/android/build-apk.sh fetches it)")
set(MATTERM_SDL2_TTF_SOURCE "" CACHE PATH "SDL2_ttf source release, with its vendored FreeType")
if(NOT IS_DIRECTORY "${MATTERM_SDL2_SOURCE}" OR NOT IS_DIRECTORY "${MATTERM_SDL2_TTF_SOURCE}")
    message(FATAL_ERROR "Set MATTERM_SDL2_SOURCE and MATTERM_SDL2_TTF_SOURCE (tools/android/build-apk.sh does)")
endif()

# SDL2 as libSDL2.so: SDL's Java code loads it by name before libmain.so.
set(SDL_SHARED ON CACHE BOOL "" FORCE)
set(SDL_STATIC OFF CACHE BOOL "" FORCE)
set(SDL_TEST OFF CACHE BOOL "" FORCE)
add_subdirectory("${MATTERM_SDL2_SOURCE}" SDL2 EXCLUDE_FROM_ALL)

# FreeType with PNG (libpng from tools/android/build-apk.sh): the phone's colour emoji font is PNG
# pictures. Without it emoji show as the replacement glyph.
set(MATTERM_PNG_PREFIX "" CACHE PATH "A static libpng for this ABI (tools/android/build-apk.sh)")
if(EXISTS "${MATTERM_PNG_PREFIX}/lib/libpng16.a")
    set(FT_DISABLE_PNG OFF CACHE BOOL "" FORCE)
    set(FT_REQUIRE_PNG ON CACHE BOOL "" FORCE)
    list(APPEND CMAKE_FIND_ROOT_PATH "${MATTERM_PNG_PREFIX}")
endif()

# SDL2_ttf linked into libmain.so, with its own FreeType; no HarfBuzz (matterm shapes nothing).
# A static SDL2_ttf looks for SDL2::SDL2-static; it gets the shared one.
add_library(SDL2::SDL2-static ALIAS SDL2)
set(BUILD_SHARED_LIBS OFF)
set(SDL2TTF_VENDORED ON CACHE BOOL "" FORCE)
set(SDL2TTF_HARFBUZZ OFF CACHE BOOL "" FORCE)
set(SDL2TTF_SAMPLES OFF CACHE BOOL "" FORCE)
set(SDL2TTF_INSTALL OFF CACHE BOOL "" FORCE)
add_subdirectory("${MATTERM_SDL2_TTF_SOURCE}" SDL2_ttf EXCLUDE_FROM_ALL)
if(NOT TARGET SDL2_ttf::SDL2_ttf)
    add_library(SDL2_ttf::SDL2_ttf ALIAS SDL2_ttf)
endif()

# libssh, built by tools/android/build-ssh.sh: libssh.so beside libmain.so in the APK.
set(MATTERM_LIBSSH_PREFIX "" CACHE PATH "libssh for this ABI (tools/android/build-ssh.sh)")
if(NOT EXISTS "${MATTERM_LIBSSH_PREFIX}/lib/libssh.so")
    message(FATAL_ERROR "Set MATTERM_LIBSSH_PREFIX to a libssh build (tools/android/build-apk.sh does)")
endif()
add_library(ssh SHARED IMPORTED GLOBAL)
set_target_properties(ssh PROPERTIES
    IMPORTED_LOCATION "${MATTERM_LIBSSH_PREFIX}/lib/libssh.so"
    INTERFACE_INCLUDE_DIRECTORIES "${MATTERM_LIBSSH_PREFIX}/include")

# The app (app/mobile/main.cpp, with the pretend system inside): the demo's targets.
set(BUILD_TESTING OFF CACHE BOOL "" FORCE)
set(MATTERM_BUILD_APP OFF CACHE BOOL "" FORCE)
set(MATTERM_BUILD_DEMO ON CACHE BOOL "" FORCE)
set(MATTERM_BUILD_MATTRIX OFF CACHE BOOL "" FORCE)
set(MATTERM_BUILD_CHATD OFF CACHE BOOL "" FORCE)
set(MATTERM_BUILD_SERVER OFF CACHE BOOL "" FORCE)
set(MATTERM_STATIC_DAEMON OFF CACHE BOOL "" FORCE)
set(MATTERM_ENABLE_PTY ON CACHE BOOL "" FORCE) # The phone's own shell (app/mobile/main.cpp).
set(MATTERM_SYSTEM_FONT_FALLBACK OFF CACHE BOOL "" FORCE)
add_subdirectory(.. matterm)
