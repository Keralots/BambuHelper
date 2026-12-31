# WiFi chip firmware

`esp32c6-v2.13.1.bin.zz` is the ESP-Hosted co-processor firmware for the ESP32-C6
that does WiFi on the ESP32-P4 boards. It is built into the firmware of those
boards, so an outdated chip can be updated before there is any network.

- Made by Espressif, unmodified, license Apache-2.0:
  https://github.com/espressif/esp-hosted-mcu
- Source: https://espressif.github.io/arduino-esp32/hosted/esp32c6-v2.13.1.bin
- SHA-256 of the unpacked file:
  `2d8a98801680f1feccdc8c20ace05617c425d4f8f5041fd5b17cb8dc802c643f`

The version has to match the ESP-Hosted host inside the Arduino core; the build
stops when it does not. To replace it, download the matching file and pack it:

    python -c "import sys,zlib; open(sys.argv[2],'wb').write(zlib.compress(open(sys.argv[1],'rb').read(),9))" in.bin out.bin.zz
