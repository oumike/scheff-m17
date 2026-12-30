#pragma once

// The CardputerZero build's answers to the Kconfig options main/ reads. There
// is no menuconfig on Linux: settings are changed on screen, in the web
// config or at the console, and saved under ~/.config/scheff-m17.

#define CONFIG_M17_LINUX                1
#define CONFIG_M17_BOARD_CARDPUTER_ZERO 1

#define CONFIG_M17_CALLSIGN       ""
#define CONFIG_M17_WIFI_SSID      ""
#define CONFIG_M17_WIFI_PASSWORD  ""
#define CONFIG_M17_HOSTFILE_URL   "https://m17-project.github.io/hostfiles/M17Hosts.json"
#define CONFIG_M17_QRZ_LOG_BAND   "70cm"
#define CONFIG_M17_USE_BADGE_BSP  0
#define CONFIG_M17_OLED_SSD1309   0
#define CONFIG_M17_HOSTED_FORK    0

#define CONFIG_WL_SECTOR_SIZE 4096

// The web config's port (esp_http_server.h's default): 80 needs root.
#define CONFIG_M17_WEB_PORT 8573
