#pragma once
#include <string>
#include <cstdint>
#include <cstddef>
namespace esphome { namespace streamer_eq {
void load();
bool enabled();
void toggle();
void process_usb(uint8_t *data, size_t len);
std::string get();
std::string probe();
bool set(const std::string &body,bool save);
} }
