set(srcs
    "src/purr_kernel.c"
    "src/purr_driver.c"
    "src/purr_epd_quant.c"
    "src/purr_gfx.c"
    "src/purr_console.c"
    "src/purr_cfgstore.c"
    "src/purr_io.c"
    "src/purr_fs.c"
    "src/purr_fs_flash.c"
    "src/purr_netrec.c"
    "src/purr_fetch.c"
    "src/purr_crypto_mbedtls.c"
    "src/purr_userstore.c"
    "src/purr_font_data.c"
    "src/purr_link_bus.c"
    "../../../Modules/proximity/esp/purr_px_esp.c")

# One network backend (purr_net.h). Wi-Fi unless the VM flavor selects the wired one.
if(CONFIG_PURR_NET_ETH_W5500)
    list(APPEND srcs "src/purr_net_eth.c")
else()
    list(APPEND srcs "src/purr_net_wifi.c" "src/purr_net_link.c")
endif()

# The Waveshare e-paper board runs the fast driver (src/epd_fast.c, on esp32-ws154); every other build, and a Waveshare build without it, keeps the stock one.
if(CONFIG_PURR_EPD_FAST)
    list(APPEND srcs "src/epd_fast.c")
else()
    list(APPEND srcs "src/epd1in54.c")
endif()

if(CONFIG_PURR_BOARD_TDECK)
    list(APPEND srcs "boards/tdeck.c")
endif()

if(CONFIG_PURR_BOARD_TDECK_PLUS)
    list(APPEND srcs "boards/tdeck_plus.c")
endif()

if(CONFIG_PURR_BOARD_WAVESHARE154)
    list(APPEND srcs "boards/waveshare154.c")
endif()

if(CONFIG_PURR_BOARD_HELTEC_V3)
    list(APPEND srcs "boards/heltec_v3.c")
endif()

if(CONFIG_PURR_BOARD_PLAYTIME)
    list(APPEND srcs "boards/playtime.c")
endif()

if(CONFIG_PURR_BOARD_STUDIO)
    list(APPEND srcs "boards/studio.c")
endif()

idf_component_register(SRCS ${srcs}
                       INCLUDE_DIRS "include" "../../../Modules/proximity/esp"
                       REQUIRES coreos littlefs esp_partition esp_wifi esp_netif esp_event nvs_flash lwip
                                mbedtls esp_http_client esp-tls esp_timer bootloader_support esp_app_format
                                driver esp_driver_gpio esp_driver_spi esp_driver_i2c esp_driver_i2s esp_driver_ledc esp_driver_uart esp_adc heap log
                                # Always listed: component requirements are expanded before
                                # the project's sdkconfig exists, so this cannot depend on the
                                # network backend. The linker drops it when the Wi-Fi one is used.
                                esp_eth efuse)

# The fast driver's components are in components/third_party/esp32-ws154 (EXTRA_COMPONENT_DIRS in the project's CMakeLists.txt). Requirements are expanded before the
# sdkconfig exists, so this is the optional form.
if(CONFIG_PURR_EPD_FAST)
    idf_component_optional_requires(PRIVATE epd_fast ssd1681_fast)
endif()
