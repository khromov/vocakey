# The audio tap: an overlay component for listening-test builds. scripts/audio-tap/build.sh adds it with
# EXTRA_COMPONENT_DIRS; the shipping and bring-up builds never see it, and nothing under main/ knows it exists.
#
# It hooks in through the linker, not the source: --wrap=<fn> sends every call to <fn> made from another object
# file to __wrap_<fn>, and __real_<fn> reaches the original. See audio_tap.c for the seven calls it wraps.

idf_component_register(
    SRCS "audio_tap.c"
    PRIV_REQUIRES
        # For the wrapped functions' own headers: audio_tap.c declares its wrappers from their types, so a
        # signature that changes in main/ fails this build instead of mismatching silently at link time.
        main
        core
        esp_app_format
        esp_http_client
        esp_timer
        espressif__esp_codec_dev
)

# Below here runs only in the real configure: the first pass, which only collects requirements, returns from
# idf_component_register() and never sees -D variables.
if("${AUDIO_TAP_URL}" STREQUAL "")
    message(FATAL_ERROR "audio_tap: AUDIO_TAP_URL is not set. Build this with scripts/audio-tap/build.sh.")
endif()

target_link_libraries(${COMPONENT_LIB} INTERFACE
    "-Wl,--wrap=stt_start"
    "-Wl,--wrap=stt_body_ready"
    "-Wl,--wrap=app_sm_post"
    "-Wl,--wrap=esp_codec_dev_set_in_gain"
    "-Wl,--wrap=cleanup_stream_begin"
    "-Wl,--wrap=cleanup_stream_feed"
    "-Wl,--wrap=cleanup_stream_finish")

target_compile_definitions(${COMPONENT_LIB} PRIVATE
    "AUDIO_TAP_URL=\"${AUDIO_TAP_URL}\""
    "AUDIO_TAP_VARIANT=\"${AUDIO_TAP_VARIANT}\"")

# 0 dB is a real setting, so test for "set", not for truthiness (CMake reads "0" as false).
if(NOT "${AUDIO_TAP_GAIN_DB}" STREQUAL "")
    target_compile_definitions(${COMPONENT_LIB} PRIVATE "AUDIO_TAP_GAIN_DB=((float)(${AUDIO_TAP_GAIN_DB}))")
endif()
