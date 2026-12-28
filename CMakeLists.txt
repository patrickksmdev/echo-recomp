cmake_minimum_required(VERSION 3.22)
project(echo_recomp C CXX)
if(WIN32)
    enable_language(RC)
endif()

execute_process(
    COMMAND git describe --tags --abbrev=0
    WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
    OUTPUT_VARIABLE ECHO_VERSION
    OUTPUT_STRIP_TRAILING_WHITESPACE
    ERROR_QUIET
)
if(NOT ECHO_VERSION)
    set(ECHO_VERSION "dev")
endif()

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(Threads REQUIRED)
find_package(PkgConfig REQUIRED)
pkg_check_modules(SDL2 REQUIRED sdl2)
pkg_check_modules(VULKAN REQUIRED vulkan)
pkg_check_modules(FFMPEG REQUIRED libavcodec libavutil libswscale)
pkg_check_modules(LUAJIT luajit)
# The .nup reader: a .nup stores its files as zstd frames
pkg_check_modules(ZSTD REQUIRED libzstd)

add_subdirectory(runtime/recompiler)

file(GLOB GENERATED_SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/generated/*.c")

if(GENERATED_SOURCES)
    add_library(echo_game SHARED
        ${GENERATED_SOURCES}
        "${CMAKE_CURRENT_SOURCE_DIR}/tools/gamelib_entry.c"
    )
    target_include_directories(echo_game PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/runtime/src
    )
    target_compile_options(echo_game PRIVATE
        -O2
        -Wno-unused-variable
        -Wno-unused-label
        -Wno-parentheses
        -Wno-shift-count-overflow
        -Wno-unused-function
        -Wno-unused-but-set-variable
    )
    set_target_properties(echo_game PROPERTIES
        OUTPUT_NAME "echo_game"
        LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}"
    )
    if(WIN32)
        # A DLL can't leave names for the loader to fill in later: it links against the exe's import library.
        add_dependencies(echo_game echo_recomp)
        target_link_libraries(echo_game PRIVATE "${CMAKE_BINARY_DIR}/lib/libecho_recomp.dll.a")
        set_target_properties(echo_game PROPERTIES PREFIX "" RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
    else()
        target_compile_options(echo_game PRIVATE -fPIC)
        target_link_options(echo_game PRIVATE -Wl,--allow-shlib-undefined)
    endif()
endif()

file(GLOB NVN_SOURCES
    "${CMAKE_CURRENT_SOURCE_DIR}/runtime/src/nnsdk/nvn/*.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/runtime/src/nnsdk/nvn/lsfg/*.cpp"
)

set(IMGUI_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party/imgui")
set(IMGUI_SOURCES
    "${IMGUI_DIR}/imgui.cpp"
    "${IMGUI_DIR}/imgui_draw.cpp"
    "${IMGUI_DIR}/imgui_tables.cpp"
    "${IMGUI_DIR}/imgui_widgets.cpp"
    "${IMGUI_DIR}/backends/imgui_impl_sdl2.cpp"
    "${IMGUI_DIR}/backends/imgui_impl_vulkan.cpp"
)

if(WIN32)
    set(PLAT_SOURCES runtime/src/plat_win.c)
    set(CRASH_SOURCES runtime/src/crash_win.c)
    set(LAUNCHER_PLAT_SOURCES runtime/src/launcher_win.cpp)
else()
    set(PLAT_SOURCES runtime/src/plat_posix.c)
    set(CRASH_SOURCES runtime/src/crash_posix.c)
    set(LAUNCHER_PLAT_SOURCES runtime/src/launcher_posix.cpp)
endif()

add_executable(echo_recomp
    runtime/src/main.c
    runtime/src/loader.c
    runtime/src/dispatch.c
    runtime/src/hle_registry.c
    runtime/src/gamelib.c
    runtime/src/launcher.cpp
    runtime/src/launcher_nup.cpp
    runtime/src/nup_reader.cpp
    runtime/src/hle_libc.c
    runtime/src/hle_nn_os.c
    runtime/src/hle_nn_fs.c
    runtime/src/hle_nn_vi.c
    runtime/src/hle_nn_hid.c
    runtime/src/input_map.c
    runtime/src/pad_style.c
    runtime/src/pad_pictures.c
    runtime/src/hle_movie.c
    runtime/src/niagara_vm.c
    runtime/src/ue4ss_mini.c
    runtime/src/patch_loader.c
    runtime/src/plugin_loader.c
    runtime/src/nnsdk_compat.cpp
    ${PLAT_SOURCES}
    ${CRASH_SOURCES}
    ${LAUNCHER_PLAT_SOURCES}
    ${IMGUI_SOURCES}
    ${NVN_SOURCES}
)
if(WIN32)
    # Only what the game library calls is exported (the .def file), not every symbol of the exe.
    target_link_options(echo_recomp PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/runtime/src/echo_recomp.def")
    # libecho_recomp.dll.a (what echo_game.dll is linked against) goes in lib/, where the release zip has it too
    set_target_properties(echo_recomp PROPERTIES ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib")
    set_property(TARGET echo_recomp APPEND PROPERTY LINK_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/runtime/src/echo_recomp.def")
    # The exe's manifest says its DLLs are in lib/ and listed in lib/lib.manifest, and Windows refuses to start it
    # without that file. In a build folder the list is empty, so the DLLs come from PATH as usual. The release zip
    # gets the real list (tools/windows/package.sh).
    file(WRITE "${CMAKE_BINARY_DIR}/lib/lib.manifest"
        "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n"
        "<assembly xmlns=\"urn:schemas-microsoft-com:asm.v1\" manifestVersion=\"1.0\">\n"
        "  <assemblyIdentity type=\"win32\" name=\"lib\" version=\"1.0.0.0\"/>\n"
        "</assembly>\n")
    # 8 MB of stack for every thread, the Linux default. Windows' own is 1 MB, and the game's call chains run on it.
    target_link_options(echo_recomp PRIVATE "-Wl,--stack,8388608")
else()
    set_target_properties(echo_recomp PROPERTIES ENABLE_EXPORTS TRUE)
endif()
target_include_directories(echo_recomp PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/runtime/src
    ${IMGUI_DIR}
    ${IMGUI_DIR}/backends
    ${SDL2_INCLUDE_DIRS}
    ${VULKAN_INCLUDE_DIRS}
    ${FFMPEG_INCLUDE_DIRS}
    ${ZSTD_INCLUDE_DIRS}
)
target_compile_definitions(echo_recomp PRIVATE ECHO_VERSION="${ECHO_VERSION}")
target_link_libraries(echo_recomp PRIVATE
    eden_shader
    Threads::Threads
    ${SDL2_LIBRARIES}
    ${VULKAN_LIBRARIES}
    ${FFMPEG_LIBRARIES}
    ${ZSTD_LIBRARIES}
)
if(WIN32)
    # The POSIX names MinGW lacks, so the sources stay the same for both systems (runtime/src/compat/win).
    set(COMPAT_DIR "${CMAKE_CURRENT_SOURCE_DIR}/runtime/src/compat/win")
    target_sources(echo_recomp PRIVATE "${COMPAT_DIR}/posix_compat.c" runtime/src/win/echo_recomp.rc)
    set_property(SOURCE runtime/src/win/echo_recomp.rc APPEND PROPERTY OBJECT_DEPENDS
        "${CMAKE_CURRENT_SOURCE_DIR}/runtime/src/win/echo_recomp.manifest")
    target_include_directories(echo_recomp BEFORE PRIVATE "${COMPAT_DIR}")
    target_compile_options(echo_recomp PRIVATE -include "${COMPAT_DIR}/posix_compat.h")
    # off_t, stat and fseeko with 64 bit sizes, as on Linux
    target_compile_definitions(echo_recomp PRIVATE _FILE_OFFSET_BITS=64)
    target_link_libraries(echo_recomp PRIVATE psapi ole32 uuid shell32 bcrypt)
else()
    target_link_libraries(echo_recomp PRIVATE m dl)
endif()
if(LUAJIT_FOUND)
    target_compile_definitions(echo_recomp PRIVATE ECHO_HAVE_LUAJIT=1)
    target_include_directories(echo_recomp PRIVATE ${LUAJIT_INCLUDE_DIRS})
    target_link_libraries(echo_recomp PRIVATE ${LUAJIT_LIBRARIES})
endif()

# Small self-check of the platform layer: cmake --build build --target plat_test && build/plat_test
add_executable(plat_test EXCLUDE_FROM_ALL tools/tests/plat_test.c ${PLAT_SOURCES})
target_include_directories(plat_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/runtime/src)
target_link_libraries(plat_test PRIVATE Threads::Threads)
if(WIN32)
    target_link_libraries(plat_test PRIVATE psapi)
endif()

# Same for the table of HLE functions: cmake --build build --target hle_test && build/hle_test
add_executable(hle_test EXCLUDE_FROM_ALL tools/tests/hle_test.c tools/tests/hle_test_other.c runtime/src/hle_registry.c)
target_include_directories(hle_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/runtime/src)

# Which button pictures and face buttons a pad gets: cmake --build build --target pad_style_test && build/pad_style_test
add_executable(pad_style_test EXCLUDE_FROM_ALL tools/tests/pad_style_test.c runtime/src/pad_style.c)
target_include_directories(pad_style_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/runtime/src)

# And for the libc functions handed to the game, whose long is 64 bits on every host:
# cmake --build build --target hle_libc_test && build/hle_libc_test
add_executable(hle_libc_test EXCLUDE_FROM_ALL
    tools/tests/hle_libc_test.c runtime/src/hle_libc.c runtime/src/hle_registry.c ${PLAT_SOURCES})
target_include_directories(hle_libc_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/runtime/src)
target_link_libraries(hle_libc_test PRIVATE Threads::Threads)
if(WIN32)
    target_include_directories(hle_libc_test BEFORE PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/runtime/src/compat/win")
    target_link_libraries(hle_libc_test PRIVATE psapi)
else()
    target_link_libraries(hle_libc_test PRIVATE m)
endif()

# And for the list of disabled mods and the file modes the runtime uses:
# cmake --build build --target hle_fs_test && build/hle_fs_test "build/fs test"
add_executable(hle_fs_test EXCLUDE_FROM_ALL
    tools/tests/hle_fs_test.c runtime/src/hle_nn_fs.c runtime/src/hle_registry.c)
target_include_directories(hle_fs_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/runtime/src)
target_link_libraries(hle_fs_test PRIVATE Threads::Threads)
if(WIN32)
    target_sources(hle_fs_test PRIVATE "${COMPAT_DIR}/posix_compat.c")
    target_include_directories(hle_fs_test BEFORE PRIVATE "${COMPAT_DIR}")
    target_compile_options(hle_fs_test PRIVATE -include "${COMPAT_DIR}/posix_compat.h")
    target_compile_definitions(hle_fs_test PRIVATE _FILE_OFFSET_BITS=64)
endif()

if(WIN32)
    # The launcher's Windows build steps on a folder of made up C files (see the top of the test for how to run it)
    add_executable(launcher_build_test EXCLUDE_FROM_ALL
        tools/tests/launcher_build_test.cpp
        runtime/src/launcher_win.cpp
        runtime/src/win/echo_recomp.rc
        "${COMPAT_DIR}/posix_compat.c"
    )
    target_include_directories(launcher_build_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/runtime/src)
    target_include_directories(launcher_build_test BEFORE PRIVATE "${COMPAT_DIR}")
    target_compile_options(launcher_build_test PRIVATE -include "${COMPAT_DIR}/posix_compat.h")
    target_link_libraries(launcher_build_test PRIVATE psapi ole32 uuid shell32 bcrypt)
    # Its "zig" run takes the compiler's folder off PATH, and the C++ library's DLLs are in there
    target_link_options(launcher_build_test PRIVATE -static)
endif()

# The NUP reader on packages the test makes itself:
# cmake --build build --target nup_reader_test && build/nup_reader_test "build/nup test"
add_executable(nup_reader_test EXCLUDE_FROM_ALL tools/tests/nup_reader_test.cpp runtime/src/nup_reader.cpp)
target_include_directories(nup_reader_test PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/runtime/src ${FFMPEG_INCLUDE_DIRS} ${ZSTD_INCLUDE_DIRS})
target_link_directories(nup_reader_test PRIVATE ${FFMPEG_LIBRARY_DIRS} ${ZSTD_LIBRARY_DIRS})
target_link_libraries(nup_reader_test PRIVATE ${FFMPEG_LIBRARIES} ${ZSTD_LIBRARIES})

# What the launcher extracts from a .nup and when, on the same made up packages:
# cmake --build build --target launcher_nup_test && build/launcher_nup_test "build/nup setup test"
add_executable(launcher_nup_test EXCLUDE_FROM_ALL
    tools/tests/launcher_nup_test.cpp runtime/src/launcher_nup.cpp runtime/src/nup_reader.cpp)
target_include_directories(launcher_nup_test PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/runtime/src ${FFMPEG_INCLUDE_DIRS} ${ZSTD_INCLUDE_DIRS})
target_link_directories(launcher_nup_test PRIVATE ${FFMPEG_LIBRARY_DIRS} ${ZSTD_LIBRARY_DIRS})
target_link_libraries(launcher_nup_test PRIVATE ${FFMPEG_LIBRARIES} ${ZSTD_LIBRARIES})
if(WIN32)
    target_sources(launcher_nup_test PRIVATE "${COMPAT_DIR}/posix_compat.c")
    target_include_directories(launcher_nup_test BEFORE PRIVATE "${COMPAT_DIR}")
    target_compile_options(launcher_nup_test PRIVATE -include "${COMPAT_DIR}/posix_compat.h")
endif()
