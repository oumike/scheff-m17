set(COMMON_SRCS
     "app_main.c" "net_wifi.c" "settings.c" "m17_proto.c" "m17_client.c" "m17_hosts.c" "hostfile_scan.c" "qrz.c"
     "console_cmds.c" "lv_mem_psram.c" "server_list.c" "xml.c" "file_store.c"
     "onboard.c" "web_config.c" "ota.c" "ota_logic.c")

# The touch/keyboard LVGL UI. The Waveshare LR1121's OLED has its own.
set(UI_SRCS "ui.c" "ui_wifi.c" "ui_account.c" "ui_home.c" "ui_chat.c" "ui_saver.c")

if(IDF_TARGET STREQUAL "esp32s3")
     # Requirements are resolved before sdkconfig is applied, so they cover
     # every ESP32-S3 board; only the sources depend on the selected board.
     if(CONFIG_M17_BOARD_WIO_TRACKER_L2)
          set(PLATFORM_SRCS "board_wio_l2.c" "display_wio_l2.c" "audio_wio_l2.c"
                            "ptt.c" "sdcard_wio_l2.c" ${UI_SRCS})
     elseif(CONFIG_M17_BOARD_CARDPUTER_ADV)
          set(PLATFORM_SRCS "board_cardputer_adv.c" "display_cardputer_adv.c"
                            "audio_cardputer_adv.c" "keys_cardputer_adv.c" "ptt.c"
                            "sdcard_tdeck.c" ${UI_SRCS})
     elseif(CONFIG_M17_BOARD_WAVESHARE_LR1121)
          set(PLATFORM_SRCS "board_waveshare.c" "display_waveshare.c" "audio_waveshare.c"
                            "ptt.c" "sdcard_wio_l2.c" "ui_oled.c" "oled_logic.c")
     else()
          set(PLATFORM_SRCS "board_tdeck.c" "display_tdeck.c" "audio_tdeck.c"
                            "ptt_tdeck.c" "sdcard_tdeck.c" ${UI_SRCS})
     endif()
     set(PLATFORM_REQUIRES esp_adc esp_driver_spi esp_driver_sdspi esp_driver_sdmmc esp_driver_ledc
                           esp_rom)
elseif(IDF_TARGET STREQUAL "esp32p4")
     if(CONFIG_M17_BOARD_TAB5)
          set(PLATFORM_SRCS "board_tab5.c" "display_tab5.c" "audio_tab5.c" "ptt.c" "sdcard.c")
     elseif(CONFIG_M17_BOARD_TANMATSU)
          set(PLATFORM_SRCS "board_tanmatsu.c" "display_tanmatsu.c" "audio_tanmatsu.c" "keys_tanmatsu.c" "ptt.c" "sdcard.c")
     else()
          set(PLATFORM_SRCS "board.c" "display.c" "audio.c" "ptt.c" "sdcard.c")
     endif()
     list(APPEND PLATFORM_SRCS ${UI_SRCS})
     if(CONFIG_M17_USB_AUDIO)
          list(APPEND PLATFORM_SRCS "usb_audio.c")
     endif()
     # As on the S3: these cover every ESP32-P4 board.
     set(PLATFORM_REQUIRES esp_driver_sdmmc esp_driver_ledc usb usb_host_uac)
else()
     message(FATAL_ERROR "scheff-m17 supports only ESP32-P4 and ESP32-S3 targets")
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
