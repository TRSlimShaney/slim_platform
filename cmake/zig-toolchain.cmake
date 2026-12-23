# Cross toolchain for the port: zig's clang, from the ziglang package in the project venv.
#   cmake -S . -B build -G Ninja -DCMAKE_TOOLCHAIN_FILE=cmake/zig-toolchain.cmake
#         -DZIG_EXE=<path to zig> -DZIG_TARGET=x86-windows-gnu
# tools/build.py fills these in.

# try_compile projects re-read this file; pass the two settings on to them
list(APPEND CMAKE_TRY_COMPILE_PLATFORM_VARIABLES ZIG_EXE ZIG_TARGET)

if(NOT ZIG_TARGET)
    set(ZIG_TARGET "x86-windows-gnu")
endif()
if(NOT ZIG_EXE)
    message(FATAL_ERROR "ZIG_EXE is not set (tools/build.py sets it)")
endif()

if(ZIG_TARGET MATCHES "windows")
    set(CMAKE_SYSTEM_NAME Windows)
elseif(ZIG_TARGET MATCHES "linux")
    set(CMAKE_SYSTEM_NAME Linux)
endif()
if(ZIG_TARGET MATCHES "^x86-")
    set(CMAKE_SYSTEM_PROCESSOR x86)
elseif(ZIG_TARGET MATCHES "^x86_64-")
    set(CMAKE_SYSTEM_PROCESSOR x86_64)
endif()

# a compiler given as a list: the program, then arguments it always needs
set(CMAKE_C_COMPILER "${ZIG_EXE}" cc -target ${ZIG_TARGET})
set(CMAKE_CXX_COMPILER "${ZIG_EXE}" c++ -target ${ZIG_TARGET})
set(CMAKE_AR "${ZIG_EXE}" CACHE FILEPATH "")
set(CMAKE_C_ARCHIVE_CREATE "<CMAKE_AR> ar qc <TARGET> <LINK_FLAGS> <OBJECTS>")
set(CMAKE_CXX_ARCHIVE_CREATE "<CMAKE_AR> ar qc <TARGET> <LINK_FLAGS> <OBJECTS>")
set(CMAKE_RANLIB "" CACHE FILEPATH "")
