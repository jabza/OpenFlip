# Preload with -C for the WPE port only. Keep JSCOnly tests independent.
# The first profile targets keypad-driven web content with software presentation.
# WPE Platform uses AT-SPI directly. The legacy ATK bridge needs a second stack.
set(USE_ATK OFF CACHE BOOL "Exclude the legacy ATK bridge" FORCE)
set(USE_ATSPI ON CACHE BOOL "Retain the WPE Platform accessibility bus" FORCE)
set(USE_GSTREAMER OFF CACHE BOOL "No multimedia framework in the first web profile" FORCE)
# Do not inherit 3D features from a previous configure in the same directory.
foreach(opt ENABLE_WEBGL ENABLE_WEBGPU ENABLE_MODEL_ELEMENT
    ENABLE_WEBXR ENABLE_WEBXR_HIT_TEST ENABLE_WEBXR_LAYERS USE_ANGLE_EGL USE_VULKAN)
    set(${opt} OFF CACHE BOOL "OpenFlip excludes browser 3D APIs" FORCE)
endforeach()
foreach(opt
    ENABLE_API_TESTS ENABLE_WEBDRIVER ENABLE_WEBDRIVER_BIDI
    ENABLE_DOCUMENTATION ENABLE_INTROSPECTION ENABLE_WPE_1_1_API ENABLE_WPE_QT_API
    ENABLE_REMOTE_INSPECTOR ENABLE_SPELLCHECK ENABLE_SPEECH_SYNTHESIS
    ENABLE_GAMEPAD
    ENABLE_ENCRYPTED_MEDIA ENABLE_VIDEO ENABLE_MEDIA_SOURCE
    ENABLE_MEDIA_RECORDER ENABLE_MEDIA_STREAM ENABLE_MEDIA_SESSION
    ENABLE_WEB_AUDIO ENABLE_WEB_CODECS ENABLE_WEB_RTC
    ENABLE_WPE_LEGACY_API ENABLE_COG ENABLE_WPE_PLATFORM_DRM USE_JPEGXL
    USE_LIBHYPHEN USE_LIBBACKTRACE USE_SYSPROF_CAPTURE USE_SYSTEM_SYSPROF_CAPTURE)
    set(${opt} OFF CACHE BOOL "OpenFlip first web profile")
endforeach()
foreach(opt ENABLE_WPE_PLATFORM ENABLE_WPE_PLATFORM_HEADLESS
    ENABLE_WPE_PLATFORM_WAYLAND ENABLE_BUBBLEWRAP_SANDBOX
    ENABLE_JIT ENABLE_DFG_JIT ENABLE_WEBASSEMBLY OX62_NEVER_C_LOOP)
    set(${opt} ON CACHE BOOL "OpenFlip first web profile")
endforeach()
set(DEVELOPER_MODE OFF CACHE BOOL "Exclude developer tools")
# Cross builds cannot discover these runtime paths on the host.
set(BWRAP_EXECUTABLE "/usr/bin/bwrap" CACHE FILEPATH "Sandbox helper on the phone")
set(DBUS_PROXY_EXECUTABLE "/usr/bin/xdg-dbus-proxy" CACHE FILEPATH "Sandbox bus proxy on the phone")
