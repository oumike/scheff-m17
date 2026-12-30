# The M5Stack CardputerZero build: main/'s portable M17 client, UI and
# web config over compat/ (the ESP-IDF and FreeRTOS calls they make, on
# POSIX), with src/'s Linux board, display (the LCD or a desktop window),
# keyboard, audio and network in place of the ESP32 ones. Built in docker/'s Debian trixie arm64 container by
# scripts/build-cardputer-zero.sh.
cmake_minimum_required(VERSION 3.25)
project(scheff_m17 LANGUAGES C CXX ASM)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_EXTENSIONS ON)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

get_filename_component(REPO "${CMAKE_CURRENT_SOURCE_DIR}/.." ABSOLUTE)
set(MAIN "${REPO}/main")

set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${REPO}/VERSION")
file(READ "${REPO}/VERSION" M17_VERSION)
string(STRIP "${M17_VERSION}" M17_VERSION)
string(REGEX REPLACE "^v" "" M17_VERSION "${M17_VERSION}")

# LVGL as on the ESP32 builds (main/idf_component.yml), with lv_conf.h here.
include(FetchContent)
FetchContent_Declare(lvgl
  URL https://github.com/lvgl/lvgl/archive/refs/tags/v9.3.0.tar.gz
  SOURCE_SUBDIR _none)
FetchContent_MakeAvailable(lvgl)

file(GLOB_RECURSE LVGL_SOURCES CONFIGURE_DEPENDS "${lvgl_SOURCE_DIR}/src/*.c")
add_library(lvgl STATIC ${LVGL_SOURCES})
target_include_directories(lvgl PUBLIC "${lvgl_SOURCE_DIR}" "${CMAKE_CURRENT_SOURCE_DIR}")
target_compile_definitions(lvgl PUBLIC LV_CONF_INCLUDE_SIMPLE)

# Codec 2, unmodified (components/codec2/CMakeLists.txt).
file(GLOB CODEC2_SOURCES "${REPO}/components/codec2/src/*.cpp")
add_library(codec2 STATIC ${CODEC2_SOURCES})
target_include_directories(codec2 PUBLIC "${REPO}/components/codec2/include" PRIVATE "${REPO}/components/codec2/src")
target_compile_options(codec2 PRIVATE -O2 -Wno-unused-variable -Wno-unused-but-set-variable
  -Wno-maybe-uninitialized -Wno-unused-function)

add_library(m17_compat STATIC
  compat/esp_compat.c
  compat/freertos_compat.c
  compat/nvs_compat.c
  compat/console_compat.c
  compat/http_client_compat.c
  compat/httpd_compat.cpp)
target_include_directories(m17_compat PUBLIC compat)
target_compile_definitions(m17_compat PUBLIC _GNU_SOURCE "M17_VERSION=\"${M17_VERSION}\"")
find_package(Threads REQUIRED)
find_package(PkgConfig REQUIRED)
pkg_check_modules(CURL REQUIRED IMPORTED_TARGET libcurl)
target_link_libraries(m17_compat PUBLIC Threads::Threads PkgConfig::CURL)

# The web config page; index_html.S .incbin's it.
set_source_files_properties(src/index_html.S PROPERTIES
  COMPILE_DEFINITIONS "INDEX_HTML=\"${MAIN}/web/index.html\""
  OBJECT_DEPENDS "${MAIN}/web/index.html")

set(PORTABLE_SOURCES
  app_main.c console_cmds.c file_store.c hostfile_scan.c m17_client.c m17_hosts.c
  m17_proto.c onboard.c qrz.c server_list.c settings.c ui.c ui_account.c ui_chat.c
  ui_home.c ui_saver.c ui_wifi.c web_config.c xml.c)
list(TRANSFORM PORTABLE_SOURCES PREPEND "${MAIN}/")

add_executable(scheff-m17
  ${PORTABLE_SOURCES}
  src/index_html.S
  src/main.c
  src/board_cp0.c
  src/display_cp0.c
  src/sdl_window.c
  src/keys_cp0.c
  src/audio_cp0.c
  src/net_cp0.c
  src/sdcard_cp0.c
  src/ptt_cp0.c)
target_include_directories(scheff-m17 PRIVATE "${MAIN}" src)
# ESP-IDF's headers bring sdkconfig.h into every file; compat's don't all.
target_compile_options(scheff-m17 PRIVATE -include sdkconfig.h)
target_compile_options(scheff-m17 PRIVATE -Wall -Wno-unused-parameter -Wno-unused-function
  -Wno-format-truncation -Wno-missing-braces -Wno-deprecated-declarations)

find_package(PkgConfig REQUIRED)
pkg_check_modules(PULSE REQUIRED IMPORTED_TARGET libpulse libpulse-simple)
pkg_check_modules(EXPAT REQUIRED IMPORTED_TARGET expat)
pkg_check_modules(CJSON REQUIRED IMPORTED_TARGET libcjson)
pkg_check_modules(SDL2 REQUIRED IMPORTED_TARGET sdl2)
target_link_libraries(scheff-m17 PRIVATE lvgl codec2 m17_compat PkgConfig::PULSE PkgConfig::EXPAT PkgConfig::SDL2
  PkgConfig::CJSON m)

enable_testing()
find_package(Python3 REQUIRED COMPONENTS Interpreter)
add_test(NAME linux-controls COMMAND "${CMAKE_COMMAND}" -E env
  "M17_LVGL_LIBRARY=$<TARGET_FILE:lvgl>"
  "M17_LVGL_INCLUDE=${lvgl_SOURCE_DIR}"
  "PYTHONDONTWRITEBYTECODE=1"
  "${Python3_EXECUTABLE}" -m unittest discover -s "${REPO}/tests" -p test_linux_controls.py -v)

# The package: cpack -G DEB in build/cp0 gives
# scheff-m17-cardputer-zero-v<version>_arm64.deb, laid out for the
# CardputerZero's launcher (APPLaunch), which notices the .desktop file
# within 3 s, so there are no maintainer scripts.
install(TARGETS scheff-m17 RUNTIME DESTINATION share/APPLaunch/bin)
install(FILES packaging/scheff-m17.desktop DESTINATION share/APPLaunch/applications)
install(FILES packaging/icon.png DESTINATION share/APPLaunch/share/images RENAME scheff-m17.png)
# The desktop session's menu entry and its icon; the app copies the entry to
# ~/.local/share/applications at each start.
install(FILES packaging/scheff-m17-desktop.desktop DESTINATION share/scheff-m17
  RENAME scheff-m17.desktop)
install(FILES packaging/icon.png DESTINATION share/scheff-m17 RENAME scheff-m17.png)
# The desktop menu's Radio submenu, which the app merges into ~/.config/menus
# at each start alongside the entry.
install(FILES packaging/scheff-m17-radio.menu packaging/scheff-m17-radio.directory
  DESTINATION share/scheff-m17)
install(FILES packaging/copyright DESTINATION share/doc/scheff-m17)

set(CPACK_GENERATOR DEB)
set(CPACK_PACKAGE_NAME scheff-m17)
set(CPACK_PACKAGE_VERSION "${M17_VERSION}")
set(CPACK_PACKAGE_FILE_NAME "scheff-m17-cardputer-zero-v${M17_VERSION}_arm64")
set(CPACK_PACKAGING_INSTALL_PREFIX /usr)
# The store matches this email to the publisher's GitHub account.
set(CPACK_PACKAGE_CONTACT "oumike <michael.cojocari@gmail.com>")
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "Scheff M17: an M17 reflector client")
set(CPACK_DEBIAN_PACKAGE_DESCRIPTION
  "An M17 digital voice client for licensed amateur radio operators: pick
a reflector and module from the M17 hostfile, link to it over the
internet and talk with the Space bar (Codec 2), through the speaker or a
USB headset.")
set(CPACK_DEBIAN_PACKAGE_SECTION APPLaunch)
set(CPACK_DEBIAN_PACKAGE_ARCHITECTURE arm64)
set(CPACK_DEBIAN_PACKAGE_HOMEPAGE "https://github.com/oumike/scheff-m17")
set(CPACK_DEBIAN_PACKAGE_DEPENDS "libpulse0, libexpat1, libcjson1, libsdl2-2.0-0 (>= 2.26), libcurl4t64 | libcurl4, ca-certificates")
set(CPACK_STRIP_FILES ON)
include(CPack)
