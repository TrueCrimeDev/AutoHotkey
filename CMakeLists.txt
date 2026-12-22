cmake_minimum_required(VERSION 3.16)
project(AutoHotkey VERSION 2.1.0 LANGUAGES CXX C)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Keep source identity separate from the language version (#Requires compares it).
# Release packagers without Git may supply -DAHK_BUILD_REVISION=<revision>.
if(DEFINED AHK_BUILD_REVISION)
    set_property(SOURCE source/ahkversion.cpp APPEND PROPERTY COMPILE_DEFINITIONS
        "AHK_BUILD_REVISION=\"${AHK_BUILD_REVISION}\"")
else()
    find_package(Git QUIET)
    set(AHK_REVISION_HEADER "${CMAKE_CURRENT_BINARY_DIR}/generated/ahk_build_revision.h")
    add_custom_target(ahk_revision
        COMMAND ${CMAKE_COMMAND} "-DGIT=${GIT_EXECUTABLE}" "-DSOURCE_DIR=${CMAKE_SOURCE_DIR}"
            "-DOUTPUT=${AHK_REVISION_HEADER}" -P "${CMAKE_SOURCE_DIR}/cmake/BuildRevision.cmake"
        BYPRODUCTS "${AHK_REVISION_HEADER}"
        COMMENT "Checking the source revision"
        VERBATIM
    )
    set_property(SOURCE source/ahkversion.cpp APPEND PROPERTY COMPILE_DEFINITIONS
        "AHK_BUILD_REVISION_HEADER=\"${AHK_REVISION_HEADER}\"")
endif()
set_property(SOURCE source/ahkversion.cpp PROPERTY SKIP_PRECOMPILE_HEADERS ON)

set(AHK_OPT_CONFIG "$<OR:$<CONFIG:Release>,$<CONFIG:RelWithDebInfo>,$<CONFIG:MinSizeRel>>")
set(AHK_C_OR_CXX "$<OR:$<COMPILE_LANGUAGE:C>,$<COMPILE_LANGUAGE:CXX>>")
set(AHK_OPT_C_OR_CXX "$<AND:${AHK_OPT_CONFIG},${AHK_C_OR_CXX}>")
set(AHK_STRIP_CONFIG "$<OR:$<CONFIG:Release>,$<CONFIG:MinSizeRel>>")

# Whole-program optimization gains a few percent at run time, but every edit then
# costs several seconds per executable to link. CI turns it on, so the engines it
# tests are the ones it publishes; local builds leave it off.
option(AHK_LTO "Optimize across source files (slower links; for published builds)" OFF)
set(AHK_LTO_CONFIG "$<AND:$<BOOL:${AHK_LTO}>,${AHK_OPT_CONFIG}>")
set(AHK_LTO_C_OR_CXX "$<AND:${AHK_LTO_CONFIG},${AHK_C_OR_CXX}>")

if(MSVC)
    enable_language(ASM_MASM)
elseif(MINGW)
    # With AHK_LTO, GCC can fall back to serial LTO on Windows. Explicit
    # parallelism requires GNU Make at link time, even with the Ninja generator.
    set(AHK_MINGW_LTO_JOBS "auto" CACHE STRING "GCC workers per link (auto or a positive integer)")
    if(NOT AHK_MINGW_LTO_JOBS MATCHES "^(auto|[1-9][0-9]*)$")
        message(FATAL_ERROR "AHK_MINGW_LTO_JOBS must be auto or a positive integer")
    endif()
endif()

# Windows-specific settings
if(WIN32)
    add_definitions(-DWIN32 -D_WINDOWS -DUNICODE -D_UNICODE)
    if(CMAKE_SIZEOF_VOID_P EQUAL 8)
        add_definitions(-D_WIN64)
        set(OUTPUT_NAME "AutoHotkey64")
    else()
        set(OUTPUT_NAME "AutoHotkey32")
    endif()
endif()

# PCRE Library
set(PCRE_SOURCES
    source/lib_pcre/pcre/pcre16_chartables.c
    source/lib_pcre/pcre/pcre16_compile.c
    source/lib_pcre/pcre/pcre16_config.c
    source/lib_pcre/pcre/pcre16_exec.c
    source/lib_pcre/pcre/pcre16_fullinfo.c
    source/lib_pcre/pcre/pcre16_get.c
    source/lib_pcre/pcre/pcre16_globals.c
    source/lib_pcre/pcre/pcre16_jit_compile.c
    source/lib_pcre/pcre/pcre16_newline.c
    source/lib_pcre/pcre/pcre16_ord2utf16.c
    source/lib_pcre/pcre/pcre16_refcount.c
    source/lib_pcre/pcre/pcre16_string_utils.c
    source/lib_pcre/pcre/pcre16_study.c
    source/lib_pcre/pcre/pcre16_tables.c
    source/lib_pcre/pcre/pcre16_ucd.c
    source/lib_pcre/pcre/pcre16_valid_utf16.c
    source/lib_pcre/pcre/pcre16_version.c
    source/lib_pcre/pcre/pcre16_xclass.c
)

add_library(pcre16 STATIC ${PCRE_SOURCES})
target_include_directories(pcre16 PRIVATE source/lib_pcre/pcre)
# The bundled config.h defines PCRE_STATIC and enables UTF and UCP for UNICODE.
target_compile_definitions(pcre16 PRIVATE
    HAVE_CONFIG_H
    SUPPORT_JIT
)

# AutoHotkey sources
set(AHK_SOURCES
    source/ahkversion.cpp
    source/application.cpp
    source/MdFunc.cpp
    source/clipboard.cpp
    source/child_process.cpp
    source/console_check.cpp
    source/console_eval.cpp
    source/console_output.cpp
    source/console_repl.cpp
    source/coverage.cpp
    source/crashlog.cpp
    source/Debugger.cpp
    source/error.cpp
    source/globaldata.cpp
    source/hook.cpp
    source/hotkey.cpp
    source/input_object.cpp
    source/inspect.cpp
    source/json.cpp
    source/keyboard_mouse.cpp
    source/mcp_server.cpp
    source/os_version.cpp
    source/process_pipe.cpp
    source/script.cpp
    source/script2.cpp
    source/script_autoit.cpp
    source/script_com.cpp
    source/script_expression.cpp
    source/script_gui.cpp
    source/script_menu.cpp
    source/script_module.cpp
    source/script_object.cpp
    source/script_object_bif.cpp
    source/script_registry.cpp
    source/SimpleHeap.cpp
    source/StringConv.cpp
    source/TextIO.cpp
    source/ts_api.cpp
    source/util.cpp
    source/var.cpp
    source/window.cpp
    source/WinGroup.cpp
    source/lib/CCallback.cpp
    source/lib/DllCall.cpp
    source/lib/drive.cpp
    source/lib/env.cpp
    source/lib/file.cpp
    source/lib/Gui.ListView.cpp
    source/lib/Gui.StatusBar.cpp
    source/lib/Gui.TreeView.cpp
    source/lib/input.cpp
    source/lib/InputBox.cpp
    source/lib/interop.cpp
    source/lib/math.cpp
    source/lib/pixel.cpp
    source/lib/process.cpp
    source/lib/regex.cpp
    source/lib/sound.cpp
    source/lib/string.cpp
    source/lib/vars.cpp
    source/lib/wait.cpp
    source/lib/win.cpp
)

if(MSVC)
    if(CMAKE_SIZEOF_VOID_P EQUAL 8)
        list(APPEND AHK_SOURCES
            source/libx64call/x64call.asm
            source/libx64call/x64stub.asm
        )
    else()
        list(APPEND AHK_SOURCES source/x86call.asm)
    endif()
endif()

if(MINGW)
    if(CMAKE_SIZEOF_VOID_P EQUAL 8)
        # GAS-syntax equivalents of x64call.asm / x64stub.asm for mingw's
        # assembler. They mirror the MASM versions but omit the unwind
        # directives (no SEH unwind info for these stubs in mingw builds).
        enable_language(ASM)
        list(APPEND AHK_SOURCES
            source/libx64call/x64call.s
            source/libx64call/x64stub.s
        )
    endif()
endif()

# Resource file for Windows
set(AHK_RESOURCES
    source/resources/AutoHotkey.rc
)

set(AHK_GENERATED_MANIFEST "${CMAKE_CURRENT_BINARY_DIR}/generated/AutoHotkey.exe.manifest")
add_custom_command(
    OUTPUT "${AHK_GENERATED_MANIFEST}"
    COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/generated"
    COMMAND cscript.exe //E:JScript //NoLogo
        "${CMAKE_SOURCE_DIR}/source/scripts/minman.js"
        "${CMAKE_SOURCE_DIR}/source/resources/AutoHotkey.exe.manifest"
        "${AHK_GENERATED_MANIFEST}"
    DEPENDS
        source/scripts/minman.js
        source/resources/AutoHotkey.exe.manifest
    VERBATIM
)
add_custom_target(ahk_manifest DEPENDS "${AHK_GENERATED_MANIFEST}")
# Re-run the resource compiler when the generated manifest changes.
set_source_files_properties(source/resources/AutoHotkey.rc PROPERTIES
    OBJECT_DEPENDS "${AHK_GENERATED_MANIFEST}"
)

function(configure_ahk_compilation target_name)
    target_include_directories(${target_name} PRIVATE
        source
        source/lib_pcre/pcre
    )

    if(MSVC)
        target_compile_options(${target_name} PRIVATE
            $<$<COMPILE_LANGUAGE:CXX>:/W3>
            $<$<COMPILE_LANGUAGE:CXX>:/Zc:preprocessor>
            $<$<COMPILE_LANGUAGE:CXX>:/Zc:strictStrings->
            $<${AHK_LTO_C_OR_CXX}:/GL>
            $<${AHK_OPT_C_OR_CXX}:/Gy>
            $<${AHK_OPT_C_OR_CXX}:/Gw>
            $<${AHK_OPT_C_OR_CXX}:/GF>
            $<${AHK_OPT_C_OR_CXX}:/Oi>
            $<${AHK_OPT_C_OR_CXX}:/Zc:inline>
            $<${AHK_OPT_C_OR_CXX}:/Zc:threadSafeInit->
        )
        # Ninja schedules each source independently. /MP is for batched cl
        # invocations and is not a valid MASM option.
        if(CMAKE_GENERATOR MATCHES "Visual Studio")
            target_compile_options(${target_name} PRIVATE $<$<COMPILE_LANGUAGE:CXX>:/MP>)
        endif()
        if(CMAKE_SIZEOF_VOID_P EQUAL 4)
            target_compile_options(${target_name} PRIVATE $<${AHK_OPT_C_OR_CXX}:/Oy>)
        endif()
        target_compile_definitions(${target_name} PRIVATE _CRT_SECURE_NO_WARNINGS)
        set_property(TARGET ${target_name} PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    elseif(MINGW)
        target_compile_options(${target_name} PRIVATE
            -fpermissive
            $<${AHK_OPT_C_OR_CXX}:-ffunction-sections>
            $<${AHK_OPT_C_OR_CXX}:-fdata-sections>
            $<${AHK_LTO_C_OR_CXX}:-flto=auto>
        )
    endif()
endfunction()

# Only AutoHotkey.cpp uses the entrypoint-specific definitions. Compile the
# remaining engine once for GUI, Console, and the optional Harness target.
add_library(ahk_runtime OBJECT ${AHK_SOURCES})
configure_ahk_compilation(ahk_runtime)
target_precompile_headers(ahk_runtime PRIVATE source/stdafx.h)
if(TARGET ahk_revision)
    add_dependencies(ahk_runtime ahk_revision)
endif()

function(configure_ahk_executable target_name output_dir)
    add_dependencies(${target_name} ahk_manifest)
    configure_ahk_compilation(${target_name})
    # Target-wide on purpose: the Visual Studio generator drops
    # $<COMPILE_LANGUAGE:RC> definitions, leaving rc.exe on the MSBuild-only
    # temp\ path. The C++ entrypoint ignores the macro. Forward slashes keep
    # the value free of escape sequences for rc.exe, windres, and MSBuild XML.
    target_compile_definitions(${target_name} PRIVATE
        "AHK_MANIFEST_PATH=\"${AHK_GENERATED_MANIFEST}\""
    )
    target_link_libraries(${target_name} PRIVATE
        ahk_runtime
        pcre16
        wsock32
        ws2_32   # getaddrinfo/freeaddrinfo (Debugger DBGp listener) on mingw; harmless on MSVC.
        winmm
        version
        comctl32
        psapi
        wininet
        shlwapi
        uxtheme
        dwmapi
        ole32
        oleaut32
        uuid
    )

    if(MSVC)
        target_link_options(${target_name} PRIVATE
            /MANIFEST:NO
            /STACK:4194304
            $<${AHK_LTO_CONFIG}:/LTCG>
            $<${AHK_OPT_CONFIG}:/OPT:REF>
            $<${AHK_OPT_CONFIG}:/OPT:ICF>
            $<${AHK_OPT_CONFIG}:/INCREMENTAL:NO>
        )
        if(CMAKE_SIZEOF_VOID_P EQUAL 4)
            target_link_options(${target_name} PRIVATE /SAFESEH:NO)
        endif()
    endif()

    if(MINGW)
        target_link_options(${target_name} PRIVATE
            -static -static-libgcc -static-libstdc++ -municode
            -Wl,--stack,4194304
            $<${AHK_LTO_CONFIG}:-flto=${AHK_MINGW_LTO_JOBS}>
            $<${AHK_OPT_CONFIG}:-Wl,--gc-sections>
            $<${AHK_STRIP_CONFIG}:-s>
        )
    endif()

    get_filename_component(output_dir "${output_dir}" ABSOLUTE BASE_DIR "${CMAKE_SOURCE_DIR}")
    set_target_properties(${target_name} PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${output_dir}"
        RUNTIME_OUTPUT_DIRECTORY_DEBUG "${output_dir}_debug"
        RUNTIME_OUTPUT_DIRECTORY_RELEASE "${output_dir}"
    )
endfunction()

# Standard GUI executable.
set(AHK_OUTPUT_DIR "bin" CACHE STRING "Runtime output directory (absolute or relative to source tree)")
add_executable(${OUTPUT_NAME} WIN32 source/AutoHotkey.cpp ${AHK_RESOURCES})
configure_ahk_executable(${OUTPUT_NAME} "${AHK_OUTPUT_DIR}")

# Shell-facing engine. The console subsystem gives PowerShell real stdin/stdout
# handles and makes interactive calls wait until the engine exits.
set(CONSOLE_OUTPUT_NAME "${OUTPUT_NAME}Console")
add_executable(${CONSOLE_OUTPUT_NAME} source/AutoHotkey.cpp ${AHK_RESOURCES})
configure_ahk_executable(${CONSOLE_OUTPUT_NAME} "${AHK_OUTPUT_DIR}")
target_compile_definitions(${CONSOLE_OUTPUT_NAME} PRIVATE AHK_CONSOLE_ENTRYPOINT)
if(MSVC)
    target_link_options(${CONSOLE_OUTPUT_NAME} PRIVATE /SUBSYSTEM:CONSOLE /ENTRY:wWinMainCRTStartup)
elseif(MINGW)
    target_link_options(${CONSOLE_OUTPUT_NAME} PRIVATE -municode -Wl,--subsystem,console)
endif()

# Harness test executable: console subsystem with the same WinMain entry point.
set(HARNESS_OUTPUT_NAME "${OUTPUT_NAME}Harness")
add_executable(${HARNESS_OUTPUT_NAME} EXCLUDE_FROM_ALL source/AutoHotkey.cpp ${AHK_RESOURCES})
configure_ahk_executable(${HARNESS_OUTPUT_NAME} bin_harness)
target_compile_definitions(${HARNESS_OUTPUT_NAME} PRIVATE AHK_HARNESS_CONSOLE)

if(MSVC)
    target_link_options(${HARNESS_OUTPUT_NAME} PRIVATE /SUBSYSTEM:CONSOLE /ENTRY:wWinMainCRTStartup)
elseif(MINGW)
    target_link_options(${HARNESS_OUTPUT_NAME} PRIVATE -municode -Wl,--subsystem,console)
endif()

if(MSVC)
    set_property(TARGET pcre16 PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    target_compile_options(pcre16 PRIVATE
        $<${AHK_LTO_C_OR_CXX}:/GL>
        $<${AHK_OPT_C_OR_CXX}:/Gy>
        $<${AHK_OPT_C_OR_CXX}:/Gw>
        $<${AHK_OPT_C_OR_CXX}:/GF>
        $<${AHK_OPT_C_OR_CXX}:/Oi>
    )
    set_property(TARGET pcre16 APPEND PROPERTY STATIC_LIBRARY_OPTIONS "$<${AHK_LTO_CONFIG}:/LTCG>")
endif()

if(MINGW)
    target_compile_options(pcre16 PRIVATE
        -fpermissive
        $<${AHK_OPT_C_OR_CXX}:-ffunction-sections>
        $<${AHK_OPT_C_OR_CXX}:-fdata-sections>
    )
endif()

message(STATUS "Building AutoHotkey with _ScriptGetLines support")
message(STATUS "GUI/Console output directory: ${AHK_OUTPUT_DIR}")
message(STATUS "Console target: ${CONSOLE_OUTPUT_NAME} (included in the default build)")
message(STATUS "Harness test output: ${CMAKE_SOURCE_DIR}/bin_harness/${HARNESS_OUTPUT_NAME}.exe")
