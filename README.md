# Guition Streamer

Experimental ESPHome audio streamer for the Guition JC3248W535 (ESP32-S3). Version **0.6.18 beta**.

## Features

- Internet radio with editable station list and logos.
- DLNA/UPnP renderer and browser-based media server browsing.
- Sendspin playback (including Music Assistant integration).
- USB Audio Class speaker, 48 kHz, 16-bit stereo input.
- 10-band EQ, channel controls and matched USB/network volume curves.
- 320 × 480 touchscreen, Wi-Fi scanning and credential configuration, artwork, screensaver and touch wake from deep sleep.

The web interface currently contains Hungarian labels. Spotify playback requires an external compatible source such as Music Assistant; this is not a native Spotify Connect client.

## Hardware and build

Target: JC3248W535, ESP32-S3, 16 MB flash, octal PSRAM (tested on 8 MB), AXS15231 display/touch configuration. Check your board revision before flashing. Back up the original firmware and configuration. Tested baseline: ESPHome Device Builder 2026.11.2, native ESP-IDF 5.5.6 on Windows. Other versions are not validated; the DSP linker hooks and USB patch are version-sensitive.

1. Copy the project files and `guition_components` directory into your ESPHome configuration directory.
2. Copy `secrets.example.yaml` to `secrets.yaml` (or merge its keys into your existing secrets file). Set your Wi-Fi credentials, a unique fallback AP password of at least eight characters, a unique OTA password, and a base64-encoded random 32-byte API encryption key. Generate the key locally, for example with `openssl rand -base64 32`. Replace all placeholders before validation. Existing devices may require USB flashing or an OTA migration using their existing credentials.
3. Validate `guition-streamer.yaml` and install using ESPHome Device Builder. For initial installation use a supported USB flashing method and bootloader mode if necessary. Subsequent updates can use OTA on a trusted LAN.
4. Open `http://DEVICE_IP/` for playback and `http://DEVICE_IP:8080/` for ESPHome diagnostics/settings. Select USB explicitly for USB audio; select Network to return to network playback.

The build automatically patches `espressif/usb_device_uac` 1.3.2 during CMake configuration. If manual recovery is needed, run `python patch_uac.py BUILD_ROOT` with the actual generated ESPHome build directory, not the configuration directory. The script refuses unexpected source layouts.

## Hardware pin reference

| Function | GPIO |
|---|---|
| I2S BCLK / LRCLK / DOUT | 42 / 2 / 41 |
| Display QSPI clock / data | 47 / 21, 48, 40, 39 |
| Touch I2C SDA / SCL | 4 / 8 |
| Backlight | 1 |
| Touch wake | 3 |
| Battery ADC | 5 |

## Security and known limitations

Use only on a trusted local network. Native ESPHome API encryption and OTA password protection are configured using local secrets. HTTP control interfaces and DLNA remain unauthenticated; do not expose them to the Internet or untrusted networks. Wi-Fi credentials may be stored in device flash. Never commit `secrets.yaml`.

- EQ at maximum volume has been associated with an intermittent freeze/display flicker; cause not established. Avoid maximum volume with EQ enabled; use negative preamp for boosts.
- Long-term deep-sleep current and battery protection are not validated.
- Multiple saved Wi-Fi networks and persistent artwork caching are not implemented. Credential persistence and rollback on connection failure need further testing.
- DLNA compatibility and artwork depend on the source/server. USB stability has been reported on the development unit, not independently validated across hardware.
- This source package does not include a prebuilt firmware binary. The publication source was successfully compiled on Windows using ESPHome Device Builder on 2026-12-12, with an isolated test configuration and local secrets. The updated configuration with API encryption and OTA password protection also passed validation and compilation on 2026-12-12, as reported by the project owner. Neither publication test build has been flashed or runtime-tested. Do not distribute binaries built with personal Wi-Fi credentials.

## Licensing status

Original Guition Streamer code is licensed under GPL-3.0-only (see `LICENSE`). Third-party material retains its applicable licenses. See `THIRD_PARTY.md`. Public release remains pending completion of source provenance and third-party notice review.
