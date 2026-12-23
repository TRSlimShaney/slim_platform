# Helpers for adding a game to slim_platform.
#
# A game is one executable, from four kinds of source:
#   - its decomp's game source, compiled unchanged with PORT defined, in the game's own calling
#     convention;
#   - its glue (port_<game>/glue/): the stand-ins for the decomp's replaced platform files, in the
#     game's convention;
#   - its host (port_<game>/host/): the game's own code that talks to SDL and the system (main and
#     the window loop, its command line and settings list), in the normal C conventions;
#   - the engine (engine/): code shared by the games that reads their memory, in the game's
#     convention, as its glue is;
#   - the platform layer (platform/: GPU, audio, input, net, replays), game-agnostic, in the normal
#     C conventions.
# Host and platform code call the game only through functions declared with an explicit
# convention. (mingw's intrin.h, which SDL's headers include, can't be compiled with a fastcall
# default, so SDL code never takes the game's.)

file(GLOB SCALEFX_PLATFORM_SOURCES CONFIGURE_DEPENDS "${SCALEFX_ROOT}/platform/*.c")
# engine/: code that reads the game's memory (enhanced audio's room measure), shared by the games
# and compiled into each with the game's convention, as its glue is.
file(GLOB SCALEFX_ENGINE_SOURCES CONFIGURE_DEPENDS "${SCALEFX_ROOT}/engine/*.c")

# The flags every game's code needs. The games assume VC6: MSVC extensions; neither strict aliasing
# nor that signed arithmetic never overflows (type-punned buffers, wrapping sums). VC6 only warned
# about mismatched pointer types; they stay warnings here, so they can be fixed in the decomp one
# by one rather than hidden.
set(SCALEFX_GAME_FLAGS
    -fms-extensions
    -fno-strict-aliasing -fwrapv
    -Wno-error=incompatible-pointer-types
    -Wno-error=int-conversion
    -Wno-error=incompatible-function-pointer-types
    -Wno-writable-strings -Wno-unused-command-line-argument)

# scalefx_add_game(<target> OUTPUT_NAME <exe name> DIR <output folder>
#                  GAME_SOURCES <...> GLUE_SOURCES <...> HOST_SOURCES <...> [FASTCALL] INCLUDES <...>)
# FASTCALL: the game and its glue were built with VC6's /Gr, every function without an explicit
# convention __fastcall. clang applies -fdefault-calling-conv=fastcall only when the target has
# SSE2, so never add -march/-mno-sse2 (every unannotated function would silently become cdecl).
function(scalefx_add_game target)
    cmake_parse_arguments(G "FASTCALL" "OUTPUT_NAME;DIR" "GAME_SOURCES;GLUE_SOURCES;HOST_SOURCES;INCLUDES" ${ARGN})
    list(APPEND G_GLUE_SOURCES ${SCALEFX_ENGINE_SOURCES})
    add_executable(${target} ${G_GAME_SOURCES} ${G_GLUE_SOURCES} ${G_HOST_SOURCES} ${SCALEFX_PLATFORM_SOURCES})
    set_target_properties(${target} PROPERTIES OUTPUT_NAME "${G_OUTPUT_NAME}"
        RUNTIME_OUTPUT_DIRECTORY "${G_DIR}")
    target_include_directories(${target} PRIVATE ${G_INCLUDES} "${SCALEFX_ROOT}/platform/include"
                               "${SCALEFX_ROOT}/platform" "${SCALEFX_ROOT}/engine")
    target_compile_definitions(${target} PRIVATE PORT WIN32 _WINDOWS)
    target_compile_options(${target} PRIVATE ${SCALEFX_GAME_FLAGS})
    if(G_FASTCALL)
        set_property(SOURCE ${G_GAME_SOURCES} ${G_GLUE_SOURCES} TARGET_DIRECTORY ${target}
                     APPEND PROPERTY COMPILE_OPTIONS -Xclang -fdefault-calling-conv=fastcall)
    endif()
    scalefx_link_deps(${target})
endfunction()
