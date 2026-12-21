# ---------------------------------------------------------------------------
# Dwg3PPC: the recompiled game code (generated/ppc), compiled as one static lib.
# ---------------------------------------------------------------------------
file(GLOB DWG3_PPC_SOURCES CONFIGURE_DEPENDS ${DWG3_GENERATED_DIR}/ppc_recomp.*.cpp)
add_library(Dwg3PPC STATIC ${DWG3_PPC_SOURCES} ${DWG3_GENERATED_DIR}/ppc_func_mapping.cpp)

target_include_directories(Dwg3PPC PUBLIC
    ${DWG3_GENERATED_DIR}
    ${XR_DIR}/thirdparty/simde
    ${CMAKE_CURRENT_SOURCE_DIR}/include)

# Every generated file sees our hooks first (timebase, checked indirect calls).
set(DWG3_HOOKS_HEADER ${CMAKE_CURRENT_SOURCE_DIR}/include/dwg3_ppc_hooks.h)

if(MSVC) # clang-cl
    target_compile_options(Dwg3PPC PUBLIC /FI${DWG3_HOOKS_HEADER} -msse4.1)
    # Always optimise the generated code: unoptimised it uses enormous stack frames.
    target_compile_options(Dwg3PPC PRIVATE /W0 /O2 /clang:-fno-strict-aliasing)
else()
    target_compile_options(Dwg3PPC PUBLIC "SHELL:-include \"${DWG3_HOOKS_HEADER}\"" -msse4.1)
    target_compile_options(Dwg3PPC PRIVATE -w -O2 -fno-strict-aliasing)
endif()

# The 113k-line declarations header is included by all ~440 files.
target_precompile_headers(Dwg3PPC PRIVATE ${DWG3_GENERATED_DIR}/ppc_recomp_shared.h)

# ---------------------------------------------------------------------------
# DWG3Recomp: the host program
# ---------------------------------------------------------------------------
find_package(Python3 REQUIRED COMPONENTS Interpreter)
find_package(Threads REQUIRED)

file(GLOB_RECURSE DWG3_RUNTIME_SOURCES CONFIGURE_DEPENDS
    ${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/*.h)
file(GLOB_RECURSE DWG3_KERNEL_SOURCES CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/src/kernel/*.cpp)

# Logging stubs for every import not implemented under src/kernel.
set(DWG3_STUBS_CPP ${CMAKE_CURRENT_BINARY_DIR}/import_stubs.cpp)
add_custom_command(
    OUTPUT ${DWG3_STUBS_CPP}
    COMMAND Python3::Interpreter ${DWG3_ROOT}/tools/gen_import_stubs.py
            ${DWG3_GENERATED_DIR}/ppc_recomp_shared.h
            ${CMAKE_CURRENT_SOURCE_DIR}/src/kernel
            ${DWG3_STUBS_CPP}
    DEPENDS ${DWG3_ROOT}/tools/gen_import_stubs.py ${DWG3_GENERATED_DIR}/ppc_recomp_shared.h ${DWG3_KERNEL_SOURCES}
    COMMENT "Generating import stubs")

# The renderer bridge is compiled with Xenia's settings (C++17, its include paths).
list(FILTER DWG3_RUNTIME_SOURCES EXCLUDE REGEX "/src/(gpu/xenia_bridge|apu/xenia_apu_bridge)\\.cpp$")
if(DWG3_RENDERER)
    add_library(FrRenderer STATIC ${CMAKE_CURRENT_SOURCE_DIR}/src/gpu/xenia_bridge.cpp
                            ${CMAKE_CURRENT_SOURCE_DIR}/src/apu/xenia_apu_bridge.cpp)
    xe_target(FrRenderer)
    target_include_directories(FrRenderer PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src ${XE_TP}/stb ${DWG3_VERSION_INCLUDE})
    target_link_libraries(FrRenderer PUBLIC xe_gpu xe_apu)
    if(WIN32)
        target_link_libraries(FrRenderer PUBLIC xe_gpu_d3d12 dxguid)
        target_compile_definitions(FrRenderer PRIVATE DWG3_HAVE_D3D12=1)
    endif()
else()
    add_library(FrRenderer STATIC ${CMAKE_CURRENT_SOURCE_DIR}/renderer_stub/renderer_stub.cpp
                            ${CMAKE_CURRENT_SOURCE_DIR}/renderer_stub/apu_stub.cpp)
    target_include_directories(FrRenderer PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
endif()

add_executable(DWG3Recomp ${DWG3_RUNTIME_SOURCES} ${DWG3_STUBS_CPP})
if(WIN32)
    # The game's icon (launcher/game.ico): the exe and its window (Xenia loads MAINICON).
    target_sources(DWG3Recomp PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/dwg3recomp.rc)
    set_source_files_properties(${CMAKE_CURRENT_SOURCE_DIR}/dwg3recomp.rc PROPERTIES
                                OBJECT_DEPENDS "${CMAKE_SOURCE_DIR}/launcher/game.ico;${CMAKE_SOURCE_DIR}/launcher/versioninfo.rc")
endif()
# XenonUtils headers come via the XenonUtils link (after Dwg3PPC, so the generated
# ppc_context.h wins over the template of the same name).
target_include_directories(DWG3Recomp PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src ${XR_DIR}/thirdparty/TinySHA1 ${DWG3_VERSION_INCLUDE})
target_link_libraries(DWG3Recomp PRIVATE Dwg3PPC FrRenderer XenonUtils Threads::Threads)
if(DWG3_HAVE_SDL)
    target_link_libraries(DWG3Recomp PRIVATE SDL2::SDL2-static)
    target_compile_definitions(DWG3Recomp PRIVATE DWG3_HAVE_SDL=1)
endif()

if(WIN32)
    target_compile_definitions(DWG3Recomp PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN _CRT_SECURE_NO_WARNINGS)
    if(MINGW)
        target_link_libraries(DWG3Recomp PRIVATE xinput1_4 winmm dxgi mfplat mfreadwrite mfuuid ole32)
        # Guest code recurses deeply; give the main thread a big stack too.
        # The map file lets tools/resolve_profile.py name profiled addresses.
        target_link_options(DWG3Recomp PRIVATE -Wl,--stack,16777216 -Wl,-Map=$<TARGET_FILE_DIR:DWG3Recomp>/DWG3Recomp.map)
        # A windowed app (no console window); main() stays the entry point.
        target_link_options(DWG3Recomp PRIVATE -Wl,--subsystem,windows)
        # Release builds drop the symbol/debug sections (the .map above keeps the names for
        # tools/resolve_profile.py); smaller exe, fewer antivirus false positives.
        target_link_options(DWG3Recomp PRIVATE $<$<CONFIG:Release>:-s>)
    else()
        target_link_libraries(DWG3Recomp PRIVATE xinput winmm dxgi mfplat mfreadwrite mfuuid ole32)
        target_link_options(DWG3Recomp PRIVATE /MAP:$<TARGET_FILE_DIR:DWG3Recomp>/DWG3Recomp.map /SUBSYSTEM:WINDOWS /ENTRY:mainCRTStartup)
    endif()
endif()
if(MSVC)
    target_compile_options(DWG3Recomp PRIVATE /clang:-fno-strict-aliasing -Wno-unused-parameter)
    # Guest code recurses deeply; give the main thread a big stack too.
    target_link_options(DWG3Recomp PRIVATE /STACK:16777216)
else()
    target_compile_options(DWG3Recomp PRIVATE -fno-strict-aliasing -Wall -Wno-unused-parameter -Wno-unused-function)
endif()

# HD replacements for the game's button icons (assets/hd_textures, see prompts.cpp).
if(EXISTS ${CMAKE_SOURCE_DIR}/assets/hd_textures)
    add_custom_command(TARGET DWG3Recomp POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_SOURCE_DIR}/assets/hd_textures
                $<TARGET_FILE_DIR:DWG3Recomp>/hd_textures)
endif()
