# Third-party dependencies and release review

The project builds against ESPHome (https://github.com/esphome/esphome), ESP-IDF (https://github.com/espressif/esp-idf), LVGL (https://github.com/lvgl/lvgl), Espressif usb_device_uac 1.3.2 (https://components.espressif.com/components/espressif/usb_device_uac), Sendspin and their transitive dependencies. Roboto is fetched by ESPHome. The build modifies the UAC source locally and uses ESPHome I2S linker wrappers. No upstream dependency binaries or font files are included in this archive.

Before public release, verify the exact dependency versions and their license/notice obligations, and the provenance of the custom code (including any material adapted from earlier projects such as yoRadio). The project owner has approved GPL-3.0-only for original Guition Streamer code; see LICENSE. This does not relicense third-party material. Provenance and attribution review remains pending before public release. Radio stream URLs are references, not grants of rights to redistribute audio or logos.

## Acknowledgements

The earlier yoRadio project served as a hardware configuration and battery ADC calibration reference for the Guition board. This acknowledgement does not assert that all code provenance or third-party notice obligations have been resolved.
