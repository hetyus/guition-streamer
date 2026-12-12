#include "usb_audio.h"
#include "eq_control.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esphome/core/log.h"
#include "esphome/core/hal.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include <algorithm>
#include <cstring>
extern "C" uint32_t guition_uac_dropped(void);
namespace esphome { namespace dlna_renderer {
static const char *TAG="guition_usb";
// ESPHome 2026.11.2 software volume: -49 dB to 0 dB, zero is silence.
static constexpr int32_t volume_q16[101] = {
 0, 246, 260, 275, 291, 308, 326, 345, 365, 386,
 409, 432, 458, 484, 512, 542, 573, 607, 642, 679,
 719, 760, 804, 851, 900, 953, 1008, 1067, 1128, 1194,
 1263, 1337, 1414, 1496, 1583, 1675, 1772, 1875, 1984, 2099,
 2221, 2350, 2486, 2630, 2783, 2944, 3115, 3296, 3487, 3690,
 3904, 4130, 4370, 4624, 4892, 5176, 5476, 5794, 6130, 6486,
 6862, 7261, 7682, 8128, 8600, 9099, 9627, 10185, 10777, 11402,
 12064, 12764, 13505, 14288, 15117, 15995, 16923, 17905, 18944, 20044,
 21207, 22438, 23740, 25118, 26575, 28118, 29750, 31476, 33303, 35235,
 37280, 39444, 41733, 44155, 46718, 49429, 52297, 55332, 58544, 61941,
 65536
};
void UsbAudio::setup(){
 uac_device_config_t cfg{};cfg.output_cb=output;cfg.set_volume_cb=volume;cfg.set_mute_cb=mute;cfg.cb_ctx=this;
 auto err=uac_device_init(&cfg);if(err!=ESP_OK){ESP_LOGE(TAG,"UAC init failed: %s",esp_err_to_name(err));mark_failed();return;}enabled_=true; ESP_LOGI(TAG,"Patched UAC queue: dropped=%lu",(unsigned long)guition_uac_dropped());
}
bool UsbAudio::acquire(){
 if(tx_)return active_.load();
 i2s_chan_config_t ch=I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0,I2S_ROLE_MASTER);
 ch.auto_clear = true;
 auto err=i2s_new_channel(&ch,&tx_,nullptr);
 if(err==ESP_OK){i2s_std_config_t cfg{};cfg.clk_cfg=I2S_STD_CLK_DEFAULT_CONFIG(48000);cfg.slot_cfg=I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT,I2S_SLOT_MODE_STEREO);cfg.gpio_cfg.mclk=I2S_GPIO_UNUSED;cfg.gpio_cfg.bclk=GPIO_NUM_42;cfg.gpio_cfg.ws=GPIO_NUM_2;cfg.gpio_cfg.dout=GPIO_NUM_41;cfg.gpio_cfg.din=I2S_GPIO_UNUSED;err=i2s_channel_init_std_mode(tx_,&cfg);if(err==ESP_OK)err=i2s_channel_enable(tx_);}
 if(err!=ESP_OK){if(tx_){i2s_del_channel(tx_);tx_=nullptr;}ESP_LOGW(TAG,"I2S acquire failed: %s",esp_err_to_name(err));return false;}
 active_=true;ESP_LOGI(TAG,"USB owns I2S");return true;
}
void UsbAudio::stop(){
 active_=false;blocked_until_=millis()+1500;
 // Only the main loop changes ownership. Wait for any in-flight write.
 while (io_gate_.test_and_set(std::memory_order_acquire)) vTaskDelay(1);
 if(tx_){i2s_channel_disable(tx_);i2s_del_channel(tx_);tx_=nullptr;ESP_LOGI(TAG,"USB released I2S");}
 io_gate_.clear(std::memory_order_release);
}
esp_err_t UsbAudio::output(uint8_t *p,size_t n,void *ctx){
 auto *s=static_cast<UsbAudio*>(ctx);
 if(!p||n%4||n>16384){s->invalid_++;return ESP_ERR_INVALID_ARG;}
 s->packets_++;s->bytes_+=n;s->last_=millis();
 if(s->diagnostics_.load()){
 auto now=esp_timer_get_time();
 if(s->last_us_ && s->active_.load()){
  auto gap=uint32_t(now-s->last_us_);if(gap>2000)s->gap_count_++;
  auto old=s->gap_max_.load();while(gap>old&&!s->gap_max_.compare_exchange_weak(old,gap)){}
 }
 s->last_us_=now;
 } else s->last_us_=0;
 if(!s->active_.load()||s->io_gate_.test_and_set(std::memory_order_acquire)){s->skipped_+=n;return ESP_OK;}
 if(!s->active_.load()||!s->tx_){s->skipped_+=n;s->io_gate_.clear(std::memory_order_release);return ESP_OK;}
 static int16_t pcm[8192];
 const int32_t g=s->mute_.load()?0:s->gain_.load();
 std::memcpy(pcm,p,n);
 streamer_eq::process_usb(reinterpret_cast<uint8_t*>(pcm),n);
 // Smooth gain over approximately 10 ms, preserving stereo balance.
 const int32_t target=volume_q16[g];
 if(!s->gain_initialized_){s->gain_q16_=target;s->gain_initialized_=true;}
 for(size_t i=0;i<n/2;i+=2){
  int32_t delta=target-s->gain_q16_;
  s->gain_q16_+=std::max<int32_t>(-137,std::min<int32_t>(137,delta));
  pcm[i]=int32_t(pcm[i])*s->gain_q16_/65536;
  pcm[i+1]=int32_t(pcm[i+1])*s->gain_q16_/65536;
 }
 size_t written=0;auto start=s->diagnostics_.load()?esp_timer_get_time():0;auto err=i2s_channel_write(s->tx_,pcm,n,&written,100);
 if(start){auto duration=uint32_t(esp_timer_get_time()-start);auto old=s->write_max_.load();while(duration>old&&!s->write_max_.compare_exchange_weak(old,duration)){} }
 s->written_+=written;if(err!=ESP_OK||written!=n)s->errors_++;
 s->io_gate_.clear(std::memory_order_release);
 return err==ESP_OK&&written!=n?ESP_FAIL:err;
}
void UsbAudio::volume(uint32_t v,void *ctx){static_cast<UsbAudio*>(ctx)->gain_=std::min<uint32_t>(v,100);}
void UsbAudio::mute(uint32_t v,void *ctx){static_cast<UsbAudio*>(ctx)->mute_=v!=0;}
void UsbAudio::loop(){
 if(!enabled_)return;auto now=millis();auto last=last_.load();bool incoming=last&&now-last<350;bool idle=player_->state==media_player::MEDIA_PLAYER_STATE_IDLE;
 if(active()&&(!incoming||!idle||!allowed_||!selected())){ESP_LOGW(TAG,"USB stop: incoming=%d idle=%d allowed=%d selected=%d",int(incoming),int(idle),int(allowed_.load()),int(selected()));stop();}
 if(!active()&&incoming&&idle&&allowed_&&selected()&&speaker_->is_stopped()&&int32_t(now-blocked_until_)>=0){if(!acquire())blocked_until_=now+1000;}
 if(!diagnostics_.load())return;
 auto elapsed=now-report_at_;if(elapsed<1000)return;auto b=bytes_.load();if(b!=prev_bytes_)ESP_LOGI(TAG,"RX packets=%lu bytes=%lu written=%lu skipped=%lu errors=%lu invalid=%lu rx_Bps=%lu active=%d internal_free=%u",(unsigned long)packets_.load(),(unsigned long)b,(unsigned long)written_.load(),(unsigned long)skipped_.load(),(unsigned long)errors_.load(),(unsigned long)invalid_.load(),(unsigned long)(uint64_t(b-prev_bytes_)*1000/elapsed),int(active()),(unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL|MALLOC_CAP_8BIT));if(b!=prev_bytes_||active())ESP_LOGI(TAG,"gap_max_us=%lu gaps_gt_2ms=%lu write_max_us=%lu",(unsigned long)gap_max_.exchange(0),(unsigned long)gap_count_.exchange(0),(unsigned long)write_max_.exchange(0));if(b!=prev_bytes_) ESP_LOGI(TAG,"UAC queue dropped bytes=%lu",(unsigned long)guition_uac_dropped());prev_bytes_=b;report_at_=now;
}
}}
