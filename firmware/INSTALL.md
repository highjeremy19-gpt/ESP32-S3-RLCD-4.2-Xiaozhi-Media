# ESP32-S3-RLCD-4.2 Xiaozhi Media

Full-install image for ESP32-S3-RLCD-4.2, 16 MB Flash / 8 MB Octal PSRAM.

This image includes the application, Chinese fonts, empty apps filesystem and WakeNet model.
See manifest.json for optional dictionary ROM inclusion. No device credentials are included.
No hardware flashing was performed.

Back up user data before installation: writing this full image ERASES existing NVS settings and apps.

```sh
python -m esptool --chip esp32s3 -b 460800 write-flash --flash-mode dio --flash-size 16MB --flash-freq 80m 0x0 ESP32-S3-RLCD-4.2-Xiaozhi-Media-16MB.bin
```
