#pragma once
#include <lvgl.h>
#include <esp_heap_caps.h>
#include <map>
#include <string>
#include <cstring>
namespace guition_logo_cache {
inline std::map<std::string, lv_image_dsc_t> entries;
inline const lv_image_dsc_t *get(const std::string &url) {
  auto it=entries.find(url); return it==entries.end()?nullptr:&it->second;
}
inline void save(const std::string &url, const void *src) {
  if (!src || url.empty() || get(url) || entries.size()>=40) return;
  if (lv_image_src_get_type(src)!=LV_IMAGE_SRC_VARIABLE) return;
  auto *d=static_cast<const lv_image_dsc_t *>(src);
  if (!d->data || !d->data_size || d->data_size>116*116*4 || d->header.w>116 || d->header.h>116) return;
  auto *data=static_cast<uint8_t *>(heap_caps_malloc(d->data_size,MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT));
  if (!data) return;
  memcpy(data,d->data,d->data_size);
  auto copy=*d; copy.data=data; entries.emplace(url,copy);
}
}
