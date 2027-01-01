# Check the resolved WebKit header. The preload cache alone does not prove the
# port honoured each option. ARM BBQ is enabled later by PlatformEnable.h.
cmake_minimum_required(VERSION 3.20)
file(STRINGS "${HEADER}" definitions REGEX "^#define [A-Z0-9_]+ [01]$")
set(disabled ENABLE_WEBGL ENABLE_WEBGPU ENABLE_WEBXR ENABLE_WEBXR_LAYERS
        ENABLE_WEBXR_HIT_TEST ENABLE_MODEL_ELEMENT USE_ANGLE USE_VULKAN
        ENABLE_C_LOOP ENABLE_WPE_LEGACY_API ENABLE_WPE_1_1_API USE_ATK
        USE_GSTREAMER_GL USE_GSTREAMER_WEBRTC ENABLE_WEB_AUDIO
        ENABLE_ENCRYPTED_MEDIA ENABLE_MEDIA_RECORDER ENABLE_MEDIA_STREAM)
set(enabled ENABLE_WPE_PLATFORM ENABLE_WPE_PLATFORM_WAYLAND ENABLE_WPE_PLATFORM_HEADLESS
        ENABLE_BUBBLEWRAP_SANDBOX ENABLE_JIT ENABLE_DFG_JIT ENABLE_WEBASSEMBLY)
set(media USE_GSTREAMER ENABLE_VIDEO ENABLE_MEDIA_SOURCE)
if(PLAYBACK)
    list(APPEND enabled ${media})
    list(APPEND disabled ENABLE_PDFJS)
else()
    list(APPEND disabled ${media})
endif()
foreach(name IN LISTS disabled)
    if(NOT "#define ${name} 0" IN_LIST definitions)
        message(FATAL_ERROR "Expected ${name} disabled in ${HEADER}")
    endif()
endforeach()
foreach(name IN LISTS enabled)
    if(NOT "#define ${name} 1" IN_LIST definitions)
        message(FATAL_ERROR "Expected ${name} enabled in ${HEADER}")
    endif()
endforeach()
message(STATUS "OPENFLIP_WPE_OPTIONS_OK")
