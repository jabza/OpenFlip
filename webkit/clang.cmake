# clang on top of Buildroot's SDK: its C library, the C++ library of its GCC and
# its packages. engine.sh passes the SDK's folder as OPENFLIP_SDK.
# Why not the SDK's own compiler: see README.md, "The compiler".
if (NOT OPENFLIP_SDK)
    message(FATAL_ERROR "Set OPENFLIP_SDK to the Buildroot SDK")
endif ()
list(APPEND CMAKE_TRY_COMPILE_PLATFORM_VARIABLES OPENFLIP_SDK)
# clang 20 is the first that reads the C++ library of GCC 16.
find_program(OPENFLIP_CLANG NAMES clang-22 clang-21 clang-20 clang NO_CMAKE_FIND_ROOT_PATH REQUIRED)
string(REGEX REPLACE "clang([^/]*)$" "clang++\\1" cxx "${OPENFLIP_CLANG}")
set(CMAKE_C_COMPILER "${OPENFLIP_CLANG}")
set(CMAKE_CXX_COMPILER "${cxx}")
foreach (language C CXX ASM)
    set(CMAKE_${language}_COMPILER_TARGET arm-buildroot-linux-gnueabihf)
    set(CMAKE_${language}_COMPILER_EXTERNAL_TOOLCHAIN "${OPENFLIP_SDK}/host/opt/ext-toolchain")
endforeach ()
foreach (tool AR RANLIB STRIP OBJCOPY NM)
    string(TOLOWER ${tool} name)
    set(CMAKE_${tool} "${OPENFLIP_SDK}/host/bin/arm-linux-${name}" CACHE FILEPATH "")
endforeach ()
# Equal functions once, and short relocations: less to read and to keep in memory.
foreach (kind EXE SHARED MODULE)
    set(CMAKE_${kind}_LINKER_FLAGS "-fuse-ld=lld -Wl,--icf=safe -Wl,-z,pack-relative-relocs" CACHE STRING "")
endforeach ()
include("${OPENFLIP_SDK}/host/share/buildroot/toolchainfile.cmake")
