from pathlib import Path
import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.components import media_player, speaker, esp32
from esphome.const import CONF_ID
DEPENDENCIES = ['wifi', 'media_player']
ns = cg.esphome_ns.namespace('dlna_renderer')
Renderer = ns.class_('Renderer', cg.Component)
UsbAudio = ns.class_("UsbAudio", cg.Component)
CONFIG_SCHEMA = cv.Schema({cv.GenerateID(): cv.declare_id(Renderer), cv.Required('media_player_id'): cv.use_id(media_player.MediaPlayer), cv.Required("usb_id"): cv.declare_id(UsbAudio), cv.Required("speaker_id"): cv.use_id(speaker.Speaker)}).extend(cv.COMPONENT_SCHEMA)
async def to_code(config):
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)
    cg.add(var.set_player(await cg.get_variable(config['media_player_id'])))

    cg.add_build_flag("-Wl,--wrap=_ZN7esphome9i2s_audio19I2SAudioSpeakerBase22apply_software_volume_EPhj")
    cg.add_build_flag("-Wl,--wrap=_ZN7esphome9i2s_audio19I2SAudioSpeakerBase22apply_software_volume_EPhm")

    esp32.add_idf_component(name="espressif/usb_device_uac", ref="1.3.2")
    # Native IDF: run after dependency resolution, before compilation.
    esp32.add_extra_build_file("guition_patch_uac.py", Path(__file__).with_name("guition_patch_uac.py"))
    esp32.add_src_cmake(r'''
find_package(Python3 REQUIRED COMPONENTS Interpreter)
execute_process(
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/guition_patch_uac.py" "${CMAKE_SOURCE_DIR}"
    RESULT_VARIABLE guition_patch_result
)
if(NOT guition_patch_result EQUAL 0)
    message(FATAL_ERROR "Guition UAC patch failed: ${guition_patch_result}")
endif()
''')
    esp32.add_idf_sdkconfig_option("CONFIG_UAC_SPEAKER_CHANNEL_NUM", 2)
    esp32.add_idf_sdkconfig_option("CONFIG_UAC_MIC_CHANNEL_NUM", 0)
    esp32.add_idf_sdkconfig_option("CONFIG_UAC_SAMPLE_RATE", 48000)
    esp32.add_idf_sdkconfig_option("CONFIG_UAC_BIT_RESOLUTION_16", True)
    esp32.add_idf_sdkconfig_option("CONFIG_UAC_TUSB_PRODUCT", "Guition USB Audio")
    esp32.add_idf_sdkconfig_option("CONFIG_UAC_TUSB_PID", 32774)
    esp32.add_idf_sdkconfig_option("CONFIG_UAC_TINYUSB_TASK_CORE", 1)
    esp32.add_idf_sdkconfig_option("CONFIG_UAC_SPK_TASK_CORE", 1)
    esp32.add_idf_sdkconfig_option("CONFIG_UAC_TINYUSB_TASK_PRIORITY", 12)
    esp32.add_idf_sdkconfig_option("CONFIG_UAC_SPK_TASK_PRIORITY", 10)
    esp32.add_idf_sdkconfig_option("CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ_240", True)
    esp32.add_idf_sdkconfig_option("CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ", 240)
    usb = cg.new_Pvariable(config["usb_id"])
    await cg.register_component(usb, config)
    cg.add(usb.set_player(await cg.get_variable(config["media_player_id"])))
    cg.add(usb.set_speaker(await cg.get_variable(config["speaker_id"])))
    cg.add(var.set_usb(usb))
