set(COMMON_SRCS
     "app_main.c" "net_wifi.c" "settings.c" "m17_proto.c" "m17_client.c" "m17_hosts.c" "qrz.c"
     "console_cmds.c" "lv_mem_psram.c" "server_list.c" "xml.c" "file_store.c"
     "ui.c" "ui_wifi.c" "ui_account.c" "ui_home.c" "ui_chat.c" "ui_saver.c"
     "onboard.c" "web_config.c" "ota.c" "ota_logic.c")

if(IDF_TARGET STREQUAL "esp32p4")
     set(PLATFORM_SRCS "board_tab5.c" "display_tab5.c" "audio_tab5.c" "sdcard.c")
     if(CONFIG_M17_USB_AUDIO)
          list(APPEND PLATFORM_SRCS "usb_audio.c")
     endif()
     set(PLATFORM_REQUIRES esp_driver_sdmmc esp_driver_ledc usb usb_host_uac)
else()
     message(FATAL_ERROR "scheff-m17 currently supports only the ESP32-P4 (M5Stack Tab5)")
endif()

idf_component_register(
    SRCS ${COMMON_SRCS} ${PLATFORM_SRCS}
    INCLUDE_DIRS "."
    EMBED_TXTFILES "web/index.html"
    PRIV_REQUIRES codec2 esp_driver_i2c esp_driver_i2s esp_driver_gpio
                  esp_netif esp_event esp_wifi nvs_flash console lwip esp_timer
                  esp_lcd esp_lvgl_port lvgl fatfs wear_levelling
                  esp_http_server esp_http_client esp-tls mbedtls json sdmmc expat esp_app_format
                  app_update esp_partition ${PLATFORM_REQUIRES})
