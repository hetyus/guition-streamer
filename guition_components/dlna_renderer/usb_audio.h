#pragma once
#include "esphome/core/component.h"
#include "esphome/components/speaker/speaker.h"
#include "esphome/components/media_player/media_player.h"
#include "driver/i2s_std.h"
#include "usb_device_uac.h"
#include <atomic>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/stream_buffer.h"

namespace esphome { namespace dlna_renderer {
class UsbAudio : public Component {
 public:
  void set_speaker(speaker::Speaker *s){speaker_=s;}
  void set_player(media_player::MediaPlayer *p){player_=p;}
  int gain() const {return gain_.load();}
  bool muted() const {return mute_.load();}
  void set_gain(int v){gain_=v<0?0:v>100?100:v;}
  void set_muted(bool v){mute_=v;}
  void set_diagnostics(bool v){diagnostics_=v;}
  bool active() const{return active_.load();}
  void setup() override;
  void loop() override;
  void stop();
  bool selected() const {return selected_.load();}
  void select(){selected_=true;}
  void deselect(){selected_=false;stop();}
  void set_allowed(bool v){allowed_=v;if(!v)deselect();}
 private:
  speaker::Speaker *speaker_{};
  media_player::MediaPlayer *player_{};
  i2s_chan_handle_t tx_{};
  std::atomic<uint32_t> gap_max_{0}, gap_count_{0}, write_max_{0};
  int64_t last_us_{0};
  std::atomic_flag io_gate_ = ATOMIC_FLAG_INIT;
  std::atomic<bool> active_{false}, selected_{false}, allowed_{true}, mute_{false};
  std::atomic<uint32_t> last_{0}, gain_{75}, packets_{0}, bytes_{0}, written_{0}, errors_{0}, invalid_{0}, skipped_{0};
  uint32_t report_at_{0}, prev_bytes_{0}, blocked_until_{0};
  std::atomic<bool> diagnostics_{false};
  bool enabled_{false};
  int32_t gain_q16_{0};
  bool gain_initialized_{false};
  bool acquire();
  static esp_err_t output(uint8_t *,size_t,void *);
  static void volume(uint32_t,void *);
  static void mute(uint32_t,void *);
};
}}
