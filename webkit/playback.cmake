# Optional HTML media profile. Load after the shared chip and lean presets.
# GStreamer chooses a decoder at runtime. HTML audio does not require Web Audio.
if (NOT MSM8905_CPU_FLAGS OR NOT PORT STREQUAL "WPE")
    message(FATAL_ERROR "Load the WPE MSM8905 preset before playback")
endif ()
foreach(opt USE_GSTREAMER ENABLE_VIDEO ENABLE_MEDIA_SOURCE)
    set(${opt} ON CACHE BOOL "OpenFlip playback" FORCE)
endforeach()
foreach(opt USE_GSTREAMER_GL USE_GSTREAMER_WEBRTC ENABLE_WEB_AUDIO ENABLE_PDFJS)
    set(${opt} OFF CACHE BOOL "OpenFlip playback" FORCE)
endforeach()
