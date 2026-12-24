cmake_minimum_required(VERSION 3.10)
project(OllamaCppClient CXX)

# Use C++17 or higher for modern features (inline variables, std::filesystem, ...)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Default to a Release build unless the user asked for something else.
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE "Release" CACHE STRING "Build type" FORCE)
endif()

# ---------------------------------------------------------------------------
# 1. Header-only dependencies (cpp-httplib and nlohmann/json)
#
#    These live outside the repo. By default we look for them as sibling
#    checkouts next to the project (../../cpp-httplib and ../../json), but the
#    locations can be overridden on the command line, e.g.
#        cmake -DHTTPLIB_INCLUDE_DIR=/path -DJSON_INCLUDE_DIR=/path ...
#    and we fall back to any system-installed copy (find_path) if present.
# ---------------------------------------------------------------------------
find_path(HTTPLIB_INCLUDE_DIR
    NAMES httplib.h
    HINTS
        "${CMAKE_CURRENT_SOURCE_DIR}/../../cpp-httplib"
        "${CMAKE_CURRENT_SOURCE_DIR}/../../cpp-httplib/include"
)

find_path(JSON_INCLUDE_DIR
    NAMES nlohmann/json.hpp
    HINTS
        "${CMAKE_CURRENT_SOURCE_DIR}/../../json/include"
        "${CMAKE_CURRENT_SOURCE_DIR}/../../json/single_include"
        "${CMAKE_CURRENT_SOURCE_DIR}/../../json"
)

if(NOT HTTPLIB_INCLUDE_DIR)
    message(FATAL_ERROR
        "Could not find httplib.h. Clone https://github.com/yhirose/cpp-httplib "
        "next to this project (../../cpp-httplib) or pass "
        "-DHTTPLIB_INCLUDE_DIR=/path/to/dir")
endif()

if(NOT JSON_INCLUDE_DIR)
    message(FATAL_ERROR
        "Could not find nlohmann/json.hpp. Clone https://github.com/nlohmann/json "
        "next to this project (../../json) or pass "
        "-DJSON_INCLUDE_DIR=/path/to/include")
endif()

message(STATUS "Using cpp-httplib headers from: ${HTTPLIB_INCLUDE_DIR}")
message(STATUS "Using nlohmann/json headers from: ${JSON_INCLUDE_DIR}")

# ncursesw (wide-char, for display_with_ncurses() - see user_io.h/.cpp): not
# packaged system-wide here, so it's built from a sibling checkout
# (../../ncurses-snapshots, kept separate from olli's own source per the
# same "sibling repo" convention as cpp-httplib/json above) into its own
# local install prefix rather than installed system-wide - see
# ncurses-snapshots/install after running its own configure/make/make
# install. Static (--without-shared) so olli stays a single self-contained
# binary; --enable-widec so UTF-8/wide characters render correctly.
# curses.h itself does "#include <ncursesw/ncurses_dll.h>", so the include
# path needs to be the parent of the ncursesw/ directory, not that directory
# itself - hence searching for ncursesw/curses.h rather than just curses.h.
find_path(NCURSES_INCLUDE_DIR
    NAMES ncursesw/curses.h
    HINTS
        "${CMAKE_CURRENT_SOURCE_DIR}/../../ncurses-snapshots/install/include"
)

find_library(NCURSES_LIBRARY
    NAMES ncursesw
    HINTS
        "${CMAKE_CURRENT_SOURCE_DIR}/../../ncurses-snapshots/install/lib"
)

# Panels (panel.h/libpanelw - see user_io.h/.cpp's PANEL members): a
# separate library built alongside ncursesw in the same install prefix, not
# bundled into libncursesw itself, so it needs its own find_library/link
# entry even though it shares ncursesw's include dir (ncursesw/panel.h).
find_library(NCURSES_PANEL_LIBRARY
    NAMES panelw
    HINTS
        "${CMAKE_CURRENT_SOURCE_DIR}/../../ncurses-snapshots/install/lib"
)

if(NOT NCURSES_INCLUDE_DIR OR NOT NCURSES_LIBRARY OR NOT NCURSES_PANEL_LIBRARY)
    message(FATAL_ERROR
        "Could not find a built ncursesw (with panels). Clone "
        "https://github.com/ThomasDickey/ncurses-snapshots.git next to this "
        "project (../../ncurses-snapshots) and build it there: "
        "mkdir build && cd build && "
        "../configure --prefix=$(pwd)/../install --without-shared "
        "--enable-widec --without-debug --without-ada --without-tests "
        "--without-manpages --without-progs && make -j && make install")
endif()

message(STATUS "Using ncursesw headers from: ${NCURSES_INCLUDE_DIR}")
message(STATUS "Using ncursesw library at: ${NCURSES_LIBRARY}")
message(STATUS "Using ncursesw panel library at: ${NCURSES_PANEL_LIBRARY}")

# 2. Handle threading and CURL
find_package(Threads REQUIRED)
find_package(CURL REQUIRED)
find_package(PkgConfig REQUIRED)
pkg_check_modules(PORTAUDIO REQUIRED IMPORTED_TARGET portaudio-2.0)

# whisper.cpp: offline speech-to-text engine for Voca (see io_worker.h).
# Vendored via FetchContent so there's nothing to check in - only the build
# step needs network access, runtime stays fully offline. GGML_CUDA=ON lets
# it run on a local NVIDIA GPU when present (falls back to CPU automatically
# otherwise - see whisper_context_params::use_gpu in io_worker.cpp).
include(FetchContent)
set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
set(WHISPER_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(WHISPER_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(WHISPER_BUILD_SERVER OFF CACHE BOOL "" FORCE)
set(GGML_CUDA ON CACHE BOOL "" FORCE)
set(CMAKE_CUDA_ARCHITECTURES "61" CACHE STRING "" FORCE)
FetchContent_Declare(
    whisper_cpp
    GIT_REPOSITORY https://github.com/ggml-org/whisper.cpp.git
    GIT_TAG v1.9.2
    GIT_SHALLOW TRUE
)
FetchContent_MakeAvailable(whisper_cpp)

# 2b. Version header (source/version.h.in -> <build>/version.h), regenerated
#     on every build via GenerateVersionHeader.cmake - see that script and
#     version.h.in for why this isn't just an execute_process() call
#     directly here. Written into the build tree, not the source tree, so
#     the generated header never ends up tracked in git.
add_custom_target(olli_version ALL
    COMMAND ${CMAKE_COMMAND}
        -DSRC_DIR=${CMAKE_CURRENT_SOURCE_DIR}
        -DOUT_FILE=${CMAKE_CURRENT_BINARY_DIR}/version.h
        -P ${CMAKE_CURRENT_SOURCE_DIR}/GenerateVersionHeader.cmake
    BYPRODUCTS ${CMAKE_CURRENT_BINARY_DIR}/version.h
    COMMENT "Checking olli's git version"
)

# 3. Define the executable
add_executable(olli
    ../source/main.cpp
    ../source/ai_root.cpp
    ../source/ollama_system.cpp
    ../source/gemini_system.cpp
    ../source/ai_factory.cpp
    ../source/comms.cpp
    ../source/io_worker.cpp
    ../source/tool_worker.cpp
    ../source/web_server.cpp
    ../source/tools.cpp
    ../source/tools_info.cpp
    ../source/tools_task_script.cpp
    ../source/profile_settings.cpp
    ../source/tts_google.cpp
    ../source/tts_piper.cpp
    ../source/tts_sentences.cpp
    ../source/tools_task_runner.cpp
    ../source/tools_task_parse.cpp
    ../source/remote_tools.cpp
    ../source/helper_olli.cpp
    ../source/user_io.cpp
    ../source/document_viewer.cpp
    ../source/tools_helper.cpp
    ../source/stringthings.cpp
    ../source/sidetrack.cpp
    ../source/threading.cpp
    ../source/fled_time.cpp
    ../source/health.cpp
)

# 4. Include directories.
#    Marking the third-party headers as SYSTEM is critical when building with
#    -Werror: it prevents warnings inside those headers from failing the build.
target_include_directories(olli SYSTEM PRIVATE
    ${HTTPLIB_INCLUDE_DIR}
    ${JSON_INCLUDE_DIR}
    ${whisper_cpp_SOURCE_DIR}/include
    ${whisper_cpp_SOURCE_DIR}/ggml/include
    ${NCURSES_INCLUDE_DIR}
)

# Not marked SYSTEM - it's our own generated header, still subject to the
# strict warning flags below like any other olli source.
target_include_directories(olli PRIVATE ${CMAKE_CURRENT_BINARY_DIR})
add_dependencies(olli olli_version)

# 5. Compiler-specific strict warning flags
if(MSVC)
    target_compile_options(olli PRIVATE /W4 /WX)
else()
    if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
        target_compile_options(olli PRIVATE
            -Weverything
            -Werror
            -Wno-volatile
        )
    else()
        # GCC does not recognize -Weverything, so build a strict set by hand.
        target_compile_options(olli PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Wshadow
            -Wnon-virtual-dtor
            -Wold-style-cast
            -Wcast-align
            -Wunused
            -Woverloaded-virtual
            -Wconversion
            -Wsign-conversion
            -Wmisleading-indentation
            -Werror
            -Wno-volatile
        )
    endif()
endif()

# 6. Link libraries
target_link_libraries(olli PRIVATE Threads::Threads CURL::libcurl whisper PkgConfig::PORTAUDIO ${NCURSES_PANEL_LIBRARY} ${NCURSES_LIBRARY})

if(NOT MSVC)
    # -g: keeps debug info in the Release binary (no runtime cost - it's
    # metadata, not codegen) so backtrace_symbols_fd()'s crash-time addresses
    # (main.cpp's crash_signal_handler) can be turned into real file/line
    # info afterward with addr2line -e olli <address>, not just raw hex.
    # -rdynamic: without it, backtrace_symbols_fd() can only resolve
    # addresses against the dynamic symbol table, which by default holds
    # none of olli's own functions - it would print bare addresses for every
    # frame instead of function names.
    target_compile_options(olli PRIVATE -g)
    target_link_options(olli PRIVATE -rdynamic)
endif()

# fitter (an experimental, separate program that reads a profile's chat_logs/
# and writes scripts/fitter_status.task) used to build here as a second
# target - moved out to ../../fitter (its own standalone CMakeLists.txt)
# since it's paused/still being worked on and shouldn't be tied to olli's
# own build until it's further along. See ../../fitter/main.cpp.
