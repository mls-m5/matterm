# Browser build of the matterm terminal (Emscripten). A separate top-level
# project on purpose: it reuses the sources under src/ without touching the
# native root CMakeLists.txt, which finds SDL2 as a system package.
#
#   source ~/emsdk/emsdk_env.sh
#   emcmake cmake -S web -B build-web -DMATTERM_FONT=/path/JetBrainsMono-Regular.ttf
#   cmake --build build-web
#   matterm-server --static-dir build-web/site ...   (see docs/SERVER.md)
cmake_minimum_required(VERSION 3.23)
project(matterm-web LANGUAGES CXX)

if(NOT EMSCRIPTEN)
    message(FATAL_ERROR "Configure with emcmake (see the comment at the top).")
endif()

# The chat server the demo's `chat` command connects to (wss://host/path).
# Not in the source: the deployment sets it. Empty: the command exists only on
# a page opened with ?chat=wss://...
set(MATTERM_CHAT_URL "" CACHE STRING "Chat server of the demo page (wss://host/path), or empty")
if(MATTERM_CHAT_URL AND NOT MATTERM_CHAT_URL MATCHES "^wss?://[A-Za-z0-9.-]+(:[0-9]+)?(/[A-Za-z0-9._/-]*)?$")
    message(FATAL_ERROR "MATTERM_CHAT_URL must look like wss://host/path: ${MATTERM_CHAT_URL}")
endif()
set(MATTERM_FONT "${CMAKE_CURRENT_LIST_DIR}/../assets/fonts/JetBrainsMono-Regular.ttf" CACHE FILEPATH
    "TrueType font bundled into the page")
if(NOT MATTERM_FONT OR NOT EXISTS "${MATTERM_FONT}")
    message(FATAL_ERROR "Set -DMATTERM_FONT=<path to JetBrainsMono-Regular.ttf>")
endif()

# medit for the editors (editors.js, docs/EDITOR.md): on by default, built from
# the submodule lib/medit (its medit-embed target) and copied to site/medit/.
# MATTERM_MEDIT=OFF leaves it out (a page that embeds matterm without an
# editor: no `edit`, openEditor rejects). MATTERM_MEDIT_DIR takes medit's embed
# folder from elsewhere instead of building it (medit-embed.js,
# medit-embed-core.js/.wasm, fonts/).
option(MATTERM_MEDIT "Build medit (lib/medit) in for the editors" ON)
set(MATTERM_MEDIT_DIR "" CACHE PATH "medit's embed folder, instead of building lib/medit")
if(MATTERM_MEDIT_DIR AND NOT EXISTS "${MATTERM_MEDIT_DIR}/medit-embed.js")
    message(FATAL_ERROR "MATTERM_MEDIT_DIR has no medit-embed.js: ${MATTERM_MEDIT_DIR}")
endif()
if(MATTERM_MEDIT AND NOT MATTERM_MEDIT_DIR AND
   NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/../lib/medit/CMakeLists.txt")
    message(FATAL_ERROR "lib/medit is missing: git submodule update --init --recursive lib/medit "
                        "(or -DMATTERM_MEDIT=OFF for a build without the editor)")
endif()

set(root "${CMAKE_CURRENT_SOURCE_DIR}/..")
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
# SDL2 and SDL2_ttf come from Emscripten's ports, selected by these flags at
# both compile and link time.
set(sdl_flags -sUSE_SDL=2 -sUSE_SDL_TTF=2)

file(GLOB fakeos_sources CONFIGURE_DEPENDS ${root}/src/fakeos/*.cpp)
file(GLOB chat_sources CONFIGURE_DEPENDS ${root}/src/chat/*.cpp)
# The demo's canvas lives in the shared tty layer (the POSIX end, src/tty/posix, is not needed here).
file(GLOB tty_sources CONFIGURE_DEPENDS ${root}/src/tty/*.cpp)
add_library(matterm-web-core STATIC
    ${root}/src/core/palette.cpp
    ${root}/src/core/cellbuffer.cpp
    ${root}/src/core/terminalmemory.cpp
    ${root}/src/core/scrollviewport.cpp
    ${root}/src/terminal/terminalmodel.cpp
    ${root}/src/terminal/inputencoder.cpp
    ${root}/src/terminal/vt/utf8decoder.cpp
    ${root}/src/terminal/vt/vtparser.cpp
    ${root}/src/render/glyphatlas.cpp
    ${root}/src/render/sdlbackend.cpp
    ${root}/src/protocol/message.cpp
    ${root}/src/transport/clientsession.cpp
    ${root}/src/transport/scriptedlink.cpp
    ${fakeos_sources}
    ${tty_sources}
    ${chat_sources}
)
# Numbers for the demo's `about` command, counted from the repository by a build
# step (the same script as the native build).
set(about_header ${CMAKE_CURRENT_BINARY_DIR}/generated/fakeos_about_stats.h)
add_custom_target(matterm-web-aboutstats
    COMMAND ${CMAKE_COMMAND} -DROOT=${root} -DOUT=${about_header}
            -P ${root}/cmake/AboutStats.cmake
    BYPRODUCTS ${about_header})
add_dependencies(matterm-web-core matterm-web-aboutstats)
# The commit for "About matterm" (the same script as the native build).
find_package(Git QUIET)
set(build_hash_header ${CMAKE_CURRENT_BINARY_DIR}/generated/matterm_build_hash.h)
add_custom_target(matterm-web-buildhash
    COMMAND ${CMAKE_COMMAND} -DROOT=${root} -DOUT=${build_hash_header} "-DGIT=${GIT_EXECUTABLE}"
            -P ${root}/cmake/BuildHash.cmake
    BYPRODUCTS ${build_hash_header})
add_dependencies(matterm-web-core matterm-web-buildhash)
target_include_directories(matterm-web-core PUBLIC
    ${root}/src ${root}/src/core ${root}/src/render ${root}/src/terminal
    ${root}/src/terminal/vt ${root}/src/protocol ${root}/src/transport
    ${root}/src/fakeos ${root}/src/chat ${CMAKE_CURRENT_BINARY_DIR}/generated
    ${root}/src/frontend)
target_compile_options(matterm-web-core PUBLIC ${sdl_flags})
target_link_options(matterm-web-core PUBLIC ${sdl_flags})

add_executable(matterm-web main.cpp websocketchannel.cpp)
target_link_libraries(matterm-web PRIVATE matterm-web-core)
target_compile_definitions(matterm-web PRIVATE "MATTERM_CHAT_URL=\"${MATTERM_CHAT_URL}\"")
if(MATTERM_MEDIT)
    target_compile_definitions(matterm-web PRIVATE MATTERM_MEDIT=1) # The demo's `edit`.
endif()
# <build>/site/ (index.html, index.js/.wasm/.data, login.js, style.css) is what
# matterm-server --static-dir serves.
set_target_properties(matterm-web PROPERTIES
    OUTPUT_NAME "index" SUFFIX ".js"
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/site")
# No Emscripten HTML shell: the page is ours (shell.html becomes index.html)
# and loads login.js, which starts index.js after login. Plain files only, as
# the server's CSP forbids inline script and style.
add_custom_command(TARGET matterm-web POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        ${CMAKE_CURRENT_SOURCE_DIR}/login.js ${CMAKE_CURRENT_SOURCE_DIR}/style.css
        ${CMAKE_CURRENT_SOURCE_DIR}/embed.js ${CMAKE_CURRENT_SOURCE_DIR}/sessionids.js
        ${CMAKE_CURRENT_SOURCE_DIR}/editors.js ${CMAKE_CURRENT_SOURCE_DIR}/host.js
        $<TARGET_FILE_DIR:matterm-web>
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        ${CMAKE_CURRENT_SOURCE_DIR}/shell.html
        $<TARGET_FILE_DIR:matterm-web>/index.html)
target_link_options(matterm-web PRIVATE
    -sALLOW_MEMORY_GROWTH=1
    -sEXIT_RUNTIME=0
    -sEXPORTED_FUNCTIONS=_main,_matterm_paste,_matterm_text,_matterm_key,_matterm_prefix,_matterm_chat_event,_matterm_editor_pane,_matterm_editor_focus,_matterm_editor_event,_matterm_editor_key,_matterm_editor_leave,_matterm_host_event,_matterm_host_read,_matterm_host_file,_matterm_size,_free
    -sEXPORTED_RUNTIME_METHODS=ccall,UTF8ToString
    -lwebsocket.js
    "--preload-file=${MATTERM_FONT}@/assets/font.ttf")

# The POST_BUILD copy above only runs when index.js is relinked. This target
# refreshes the plain files (page, script, style) on every build, so editing
# login.js, style.css or shell.html needs no relink.
add_custom_target(matterm-web-site ALL
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        ${CMAKE_CURRENT_SOURCE_DIR}/login.js ${CMAKE_CURRENT_SOURCE_DIR}/style.css
        ${CMAKE_CURRENT_SOURCE_DIR}/embed.js ${CMAKE_CURRENT_SOURCE_DIR}/sessionids.js
        ${CMAKE_CURRENT_SOURCE_DIR}/editors.js ${CMAKE_CURRENT_SOURCE_DIR}/host.js
        $<TARGET_FILE_DIR:matterm-web>
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        ${CMAKE_CURRENT_SOURCE_DIR}/shell.html
        $<TARGET_FILE_DIR:matterm-web>/index.html)
add_dependencies(matterm-web-site matterm-web)

# demo.html: the page with a marker that selects the in-browser demo, so a static
# host (GitHub Pages, see .github/workflows/pages.yml) can serve it as index.html
# without a query string. The server's login form is taken out: the demo has no
# server and never asks for a password, also not while login.js is still loading
# or when it fails to run.
file(READ ${CMAKE_CURRENT_SOURCE_DIR}/shell.html matterm_shell_html)
string(REPLACE "<title>matterm</title>"
    "<title>matterm demo</title>\n<meta name=\"matterm-static-demo\" content=\"1\">"
    matterm_demo_html "${matterm_shell_html}")
string(REGEX REPLACE "<form id=\"login\"[^<]*(<[^/][^<]*|</[^f][^<]*)*</form>\n?" ""
    matterm_demo_html "${matterm_demo_html}")
if(matterm_demo_html MATCHES "<form" OR matterm_demo_html MATCHES "type=\"password\"")
    message(FATAL_ERROR "demo.html: the login form could not be taken out of shell.html")
endif()
file(WRITE ${CMAKE_BINARY_DIR}/demo.html "${matterm_demo_html}")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/shell.html)
add_custom_target(matterm-web-demo-page ALL
    COMMAND ${CMAKE_COMMAND} -E copy_if_different ${CMAKE_BINARY_DIR}/demo.html
        $<TARGET_FILE_DIR:matterm-web>/demo.html)
add_dependencies(matterm-web-demo-page matterm-web)

if(MATTERM_MEDIT)
    set(medit_dir "${MATTERM_MEDIT_DIR}")
    if(NOT medit_dir)
        # medit's own build (Emscripten, the same toolchain), only its embed
        # module: <build>/medit/embed.
        include(ExternalProject)
        ExternalProject_Add(medit-build
            SOURCE_DIR ${root}/lib/medit
            BINARY_DIR ${CMAKE_BINARY_DIR}/medit
            CMAKE_ARGS -DCMAKE_TOOLCHAIN_FILE=${CMAKE_TOOLCHAIN_FILE} -DCMAKE_BUILD_TYPE=Release
            BUILD_COMMAND ${CMAKE_COMMAND} --build <BINARY_DIR> --target medit-embed
            INSTALL_COMMAND ""
            BUILD_ALWAYS ON
            BUILD_BYPRODUCTS ${CMAKE_BINARY_DIR}/medit/embed/medit-embed-core.wasm)
        set(medit_dir ${CMAKE_BINARY_DIR}/medit/embed)
    endif()
    add_custom_target(matterm-web-medit ALL
        COMMAND ${CMAKE_COMMAND} -E make_directory $<TARGET_FILE_DIR:matterm-web>/medit/fonts
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            ${medit_dir}/medit-embed.js ${medit_dir}/medit-embed-core.js
            ${medit_dir}/medit-embed-core.wasm
            $<TARGET_FILE_DIR:matterm-web>/medit
        COMMAND ${CMAKE_COMMAND} -E copy_directory ${medit_dir}/fonts
            $<TARGET_FILE_DIR:matterm-web>/medit/fonts)
    add_dependencies(matterm-web-medit matterm-web)
    if(TARGET medit-build)
        add_dependencies(matterm-web-medit medit-build)
    endif()
endif()
