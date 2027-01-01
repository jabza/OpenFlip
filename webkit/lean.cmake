# Preload after the shared MSM8905 profile. Only the product owns the
# sandbox paths and the contract between the web service and native shell.
if (NOT MSM8905_CPU_FLAGS)
    message(FATAL_ERROR "Load the shared MSM8905 profile first")
endif ()
set(flags "${MSM8905_CPU_FLAGS} -g0")
set(CMAKE_ASM_FLAGS "${flags}" CACHE STRING "ARM assembler flags")
if (PORT STREQUAL "WPE")
    string(APPEND flags " -D_LARGEFILE_SOURCE -D_LARGEFILE64_SOURCE -D_FILE_OFFSET_BITS=64 -D_FORTIFY_SOURCE=1")
endif ()
set(CMAKE_C_FLAGS "${flags}" CACHE STRING "ARM C flags")
set(CMAKE_CXX_FLAGS "${flags}" CACHE STRING "ARM C++ flags")

if (PORT STREQUAL "WPE")
    foreach(opt ENABLE_WEBDRIVER_BIDI ENABLE_WPE_1_1_API ENABLE_WPE_QT_API
        ENABLE_GAMEPAD ENABLE_ENCRYPTED_MEDIA ENABLE_MEDIA_SOURCE
        ENABLE_MEDIA_RECORDER ENABLE_MEDIA_STREAM ENABLE_MEDIA_SESSION
        ENABLE_COG ENABLE_WPE_PLATFORM_DRM ENABLE_WEBXR_HIT_TEST
        ENABLE_WEBXR_LAYERS USE_SYSTEM_SYSPROF_CAPTURE)
        set(${opt} OFF CACHE BOOL "OpenFlip web service")
    endforeach()
    foreach(opt ENABLE_WPE_PLATFORM ENABLE_WPE_PLATFORM_HEADLESS
            ENABLE_WPE_PLATFORM_WAYLAND ENABLE_BUBBLEWRAP_SANDBOX)
        set(${opt} ON CACHE BOOL "OpenFlip web service")
    endforeach()
    set(DEVELOPER_MODE OFF CACHE BOOL "Exclude developer tools")
    set(BWRAP_EXECUTABLE "/usr/bin/bwrap" CACHE FILEPATH "Sandbox helper on the phone")
    set(DBUS_PROXY_EXECUTABLE "/usr/bin/xdg-dbus-proxy" CACHE FILEPATH "Sandbox bus proxy on the phone")
endif ()
