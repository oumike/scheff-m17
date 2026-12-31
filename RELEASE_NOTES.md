Louder audio, no captive portal, and a better Waveshare ESP32-S3-LR1121-OLED-1.54.

- **Speaker boost:** a new Audio setting on the web config page makes received audio up to 24 dB louder, for boards whose speaker is quiet even at 100% volume. Loud peaks are rounded off gently instead of clipping. Works on every board and is kept in backups.
- **No captive portal:** the setup hotspot no longer redirects your phone. Join it and browse to `http://192.168.4.1`.
- **Waveshare OLED board:**
  - The screen is the right way up.
  - On the home screen BOOT turns the volume down and PWR turns it up.
  - In menus the left button (BOOT) moves up, the right button (PWR) moves down, and MENU selects (hold to go back).
  - A long reflector name or talker callsign scrolls across the screen.
  - The Info page shows the full IP address.
  - The board has no microSD slot, so the web page no longer offers SD card backups on it.
- **CardputerZero:** the home header fits on one line, with the full callsign and icon-only buttons. The app is now submitted to the CardputerZero App Store with each release.
