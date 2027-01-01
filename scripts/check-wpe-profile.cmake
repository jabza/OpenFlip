# Check the resolved WebKit header. The preload cache alone does not prove the
# port honoured each option. ARM BBQ is enabled later by PlatformEnable.h.
cmake_minimum_required(VERSION 3.20)
file(STRINGS "${HEADER}" definitions REGEX "^#define [A-Z0-9_]+ [01]$")
foreach(name ENABLE_WEBGL ENABLE_WEBGPU ENABLE_WEBXR ENABLE_WEBXR_LAYERS
        ENABLE_WEBXR_HIT_TEST ENABLE_MODEL_ELEMENT USE_ANGLE USE_VULKAN
        ENABLE_C_LOOP ENABLE_WPE_LEGACY_API ENABLE_WPE_1_1_API USE_ATK USE_GSTREAMER)
    if(NOT "#define ${name} 0" IN_LIST definitions)
        message(FATAL_ERROR "Expected ${name} disabled in ${HEADER}")
    endif()
endforeach()
foreach(name ENABLE_WPE_PLATFORM ENABLE_WPE_PLATFORM_WAYLAND ENABLE_WPE_PLATFORM_HEADLESS
        ENABLE_BUBBLEWRAP_SANDBOX ENABLE_JIT ENABLE_DFG_JIT ENABLE_WEBASSEMBLY)
    if(NOT "#define ${name} 1" IN_LIST definitions)
        message(FATAL_ERROR "Expected ${name} enabled in ${HEADER}")
    endif()
endforeach()
message(STATUS "OPENFLIP_WPE_OPTIONS_OK")
