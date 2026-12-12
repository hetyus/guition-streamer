#pragma once
#include <esp_wifi.h>
#include <esp_netif.h>
#include <cstdio>
#include <lvgl.h>
#include <string>
#include <vector>
#include <algorithm>
namespace guition_wifi {
static std::vector<std::string> names;
inline void actual(lv_obj_t *label, bool connected) {
  wifi_ap_record_t ap{};
  esp_netif_ip_info_t ip{};
  auto *netif = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
  char buf[128];
  if (connected && esp_wifi_sta_get_ap_info(&ap) == ESP_OK && netif && esp_netif_get_ip_info(netif, &ip) == ESP_OK) {
    snprintf(buf, sizeof(buf), "Connected: %.32s\nIP: " IPSTR "  %d dBm", reinterpret_cast<const char*>(ap.ssid), IP2STR(&ip.ip), int(ap.rssi));
  } else {
    snprintf(buf, sizeof(buf), "Not connected\nIP: --");
  }
  if (std::string(lv_label_get_text(label)) != buf) lv_label_set_text(label, buf);
}
inline void scan(lv_obj_t *dropdown, lv_obj_t *status) {
  wifi_scan_config_t cfg{};
  cfg.show_hidden = false;
  esp_err_t err = esp_wifi_scan_start(&cfg, true);
  if (err != ESP_OK) { lv_label_set_text(status, esp_err_to_name(err)); return; }
  uint16_t count = 0;
  esp_wifi_scan_get_ap_num(&count);
  count = std::min<uint16_t>(count, 32);
  wifi_ap_record_t records[32]{};
  if (!count) { esp_wifi_clear_ap_list(); names.clear(); lv_dropdown_set_options(dropdown, "No networks"); lv_label_set_text(status,"No networks found"); return; }
  err = esp_wifi_scan_get_ap_records(&count, records);
  if (err != ESP_OK) { esp_wifi_clear_ap_list(); lv_label_set_text(status, esp_err_to_name(err)); return; }
  names.clear(); std::string options;
  for (uint16_t i=0;i<count;i++) {
    std::string ssid(reinterpret_cast<const char*>(records[i].ssid));
    if (ssid.empty() || ssid.find('\n') != std::string::npos || std::find(names.begin(),names.end(),ssid)!=names.end()) continue;
    names.push_back(ssid);
    if (!options.empty()) options += '\n';
    options += ssid + " (" + std::to_string(records[i].rssi) + " dBm)";
  }
  lv_dropdown_set_options(dropdown, options.empty()?"No networks":options.c_str());
  lv_label_set_text(status,"Select network or enter SSID");
}
inline void choose(lv_obj_t *dropdown, lv_obj_t *ssid, lv_obj_t *password) {
  auto i=lv_dropdown_get_selected(dropdown);
  if(i<names.size()) { lv_textarea_set_text(ssid,names[i].c_str()); lv_textarea_set_text(password,""); }
}
}
