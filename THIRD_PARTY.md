# Third-party dependencies and release review

The project builds against ESPHome (https://github.com/esphome/esphome), ESP-IDF (https://github.com/espressif/esp-idf), LVGL (https://github.com/lvgl/lvgl), Espressif usb_device_uac 1.3.2 (https://components.espressif.com/components/espressif/usb_device_uac), Sendspin and their transitive dependencies. Roboto is fetched by ESPHome. The build modifies the UAC source locally and uses ESPHome I2S linker wrappers. No upstream dependency binaries or font files are included in this archive.

Before public release, verify the exact dependency versions and their license/notice obligations, and the provenance of the custom code (including any material adapted from earlier projects such as yoRadio). The project owner has approved GPL-3.0-only for original Guition Streamer code; see LICENSE. This does not relicense third-party material. Provenance and attribution review remains pending before public release. Radio stream URLs are references, not grants of rights to redistribute audio or logos.

## Acknowledgements

The earlier yoRadio project served as a hardware configuration and battery ADC calibration reference for the Guition board. This acknowledgement does not assert that all code provenance or third-party notice obligations have been resolved.

## Upstream license review (2026-12-12)

The following upstream license files were inspected on their default branches:

| Project | License | Upstream license |
| --- | --- | --- |
| ESPHome | GPLv3 for C/C++ runtime; MIT for Python and other parts | https://github.com/esphome/esphome/blob/HEAD/LICENSE |
| ESP-IDF | Apache-2.0 (repository-level; individual components may differ) | https://github.com/espressif/esp-idf/blob/HEAD/LICENSE |
| LVGL | MIT | https://github.com/lvgl/lvgl/blob/HEAD/LICENCE.txt |
| yoRadio | GPLv3 | https://github.com/e2002/yoradio/blob/HEAD/LICENSE |

These license families are compatible with GPLv3 subject to their applicable notice and other conditions. Exact build-version licenses, the Guition-specific yoRadio derivative, USB UAC 1.3.2, Sendspin, fonts and transitive dependencies have not been independently verified in full. No blanket relicensing of upstream code is intended.

Release scope: source only, no compiled firmware or downloaded dependencies. Preserve upstream copyright and license notices for any copied material. A separate complete dependency and corresponding-source review is required before distributing firmware binaries.
