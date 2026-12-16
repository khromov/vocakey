# Bring-up builds only: the measurement harness's console commands, the canned dictation `stt bench` uploads
# (perf_bench.h, test/device/README.md), and the counters behind `radio` (radio_probe.h). The shipping build has none
# of them.
set(harness_srcs)
set(harness_files)
if(NOT CONFIG_VOCAKEY_ENABLE_HID)
    set(harness_srcs "perf_bench.c" "radio_probe.c")
    set(harness_files "../test/device/bench_speech.wav")
endif()

# The settings page (provisioning.c) is built from frontend/ by Bun (`bun run build` there), outside this build:
# tools/idf.sh does it on the host first, and CI in a job of its own. It is not in git.
if(NOT EXISTS "${COMPONENT_DIR}/settings_page.html")
    message(FATAL_ERROR "main/settings_page.html is missing: build it with `bun run build` in frontend/ "
                        "(tools/idf.sh build does that before it builds the firmware)")
endif()

idf_component_register(
    SRCS
        ${harness_srcs}
        "app_main.c"
        "app_sm.c"
        "board.c"
        "config_store.c"
        "provisioning.c"
        "pmic.c"
        "ui/ui.cpp"
        "ui/src/halo_assets.cpp"
        "audio_capture.c"
        "beeper.c"
        "diagnostics.c"
        "net_wifi.c"
        "stt_client.c"
        "flac_upload.cpp"
        "hid_kbd.c"
        "hw_button.c"
        "ble_kbd.c"
        "orient.c"
        "sleep_gate.c"
    INCLUDE_DIRS "."
    EMBED_FILES "settings_page.html" ${harness_files}
    LDFRAGMENTS "linker.lf"
    REQUIRES
        core
        halo
        esp_wifi
        esp_netif
        esp_http_server
        esp_http_client
        esp_app_format
        nvs_flash
        esp-tls
        tcp_transport
        esp_timer
        esp_pm
        esp_hw_support
        lwip
        esp_driver_i2c
        esp_driver_i2s
        esp_driver_gpio
        esp_driver_usb_serial_jtag
        vfs
        bt
        esp_hid
)

# The screens draw every frame, and the big button's wave is rasterised per pixel by code in this file: built at
# ESP-IDF's debug level (-Og, once the project's) one frame of it took the whole 16 ms. -O2 for this one file whatever
# the project's level (-Os, sdkconfig.defaults), as the display engine (components/halo) sets its own. Unlike
# core/cleanup.c it keeps the two flags ESP-IDF adds with -Os (-freorder-blocks, -mno-target-align): the screens' frame
# times and Halo's `bench` measured no slower with them.
set_source_files_properties("ui/ui.cpp" PROPERTIES COMPILE_OPTIONS "-O2")

# `radio` (radio_probe.c, bring-up builds) counts the radios' wake-ups, the packets between the Bluetooth host and
# the controller and the I2C transfers by standing in front of these calls: the linker sends each to its __wrap_ there, which
# counts and passes it on. A shipping build links them as they are.
if(NOT CONFIG_VOCAKEY_ENABLE_HID)
    target_link_options(${COMPONENT_LIB} INTERFACE
        "-Wl,--wrap=esp_phy_enable" "-Wl,--wrap=esp_phy_disable" "-Wl,--wrap=esp_vhci_host_send_packet"
        "-Wl,--wrap=ble_transport_to_hs_evt_impl" "-Wl,--wrap=ble_transport_to_hs_acl_impl"
        "-Wl,--wrap=i2c_master_transmit" "-Wl,--wrap=i2c_master_transmit_receive")
endif()
