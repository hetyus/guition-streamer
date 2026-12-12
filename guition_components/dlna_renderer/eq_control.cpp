#include "eq_control.h"
#include "eq_dsp.h"
#include "esphome/components/i2s_audio/speaker/i2s_audio_speaker.h"
#include <nvs.h>
#include <cstddef>
#include <mutex>
#include <atomic>
#include <sstream>
#include <freertos/task.h>
namespace esphome { namespace streamer_eq {
static std::mutex lock;
static Settings settings;
static DSP dsp;
static DSP usb_dsp;
bool enabled(){std::lock_guard<std::mutex> g(lock);return settings.enabled;}
void toggle(){std::lock_guard<std::mutex> g(lock);settings.enabled=!settings.enabled;}
void process_usb(uint8_t *data,size_t len){static Settings s;{std::unique_lock<std::mutex> g(lock,std::try_to_lock);if(g.owns_lock())s=settings;}if(s.enabled){usb_dsp.process(data,len,48000,2,16,s);return;}
usb_dsp.reset();
if(!s.swap_lr && !s.mono)return;
for(size_t i=0;i+3<len;i+=4){int16_t l,r;memcpy(&l,data+i,2);memcpy(&r,data+i+2,2);if(s.swap_lr)std::swap(l,r);if(s.mono){int16_t m=s.mono==2?l:s.mono==3?r:(int32_t(l)+r)/2;l=r=m;}memcpy(data+i,&l,2);memcpy(data+i+2,&r,2);}}
static std::atomic<uint32_t> blocks{0}, active_blocks{0};
std::string probe(){return std::to_string(blocks.load(std::memory_order_relaxed))+" / "+std::to_string(active_blocks.load(std::memory_order_relaxed));}
static bool valid(const Settings &s){if(s.mono<0||s.mono>3||s.swap_lr<0||s.swap_lr>1||s.enabled<0||s.enabled>1||s.bass<0||s.bass>1||s.preamp< -24||s.preamp>0||s.balance< -100||s.balance>100)return false;for(int x:s.bands)if(x< -12||x>12)return false;return true;}
void load(){nvs_handle_t h;if(nvs_open("streamer_eq",NVS_READONLY,&h)!=ESP_OK)return;Settings s;size_t n=sizeof(s);auto rc=nvs_get_blob(h,"settings_v3",&s,&n);if(rc!=ESP_OK){s=Settings{};n=offsetof(Settings,mono);rc=nvs_get_blob(h,"settings_v2",&s,&n);if(rc==ESP_OK&&n==offsetof(Settings,mono)){s.mono=1;n=sizeof(s);}}if(rc!=ESP_OK){s=Settings{};n=offsetof(Settings,swap_lr);rc=nvs_get_blob(h,"settings_v1",&s,&n);if(rc==ESP_OK&&n==offsetof(Settings,swap_lr)){s.swap_lr=0;s.mono=1;n=sizeof(s);}}nvs_close(h);if(rc==ESP_OK&&n==sizeof(s)&&valid(s)){std::lock_guard<std::mutex> g(lock);settings=s;}}
std::string get(){std::lock_guard<std::mutex> g(lock);std::ostringstream o;o<<settings.enabled<<' '<<settings.preamp<<' '<<settings.balance<<' '<<settings.bass;for(int x:settings.bands)o<<' '<<x;o<<' '<<settings.swap_lr<<' '<<settings.mono;return o.str();}
bool set(const std::string &body,bool save){Settings s;std::istringstream in(body);if(!(in>>s.enabled>>s.preamp>>s.balance>>s.bass))return false;for(int &x:s.bands)if(!(in>>x))return false;if(!(in>>s.swap_lr>>s.mono))return false;in>>std::ws;if(!in.eof()||!valid(s))return false;if(save){nvs_handle_t h;if(nvs_open("streamer_eq",NVS_READWRITE,&h)!=ESP_OK)return false;auto rc=nvs_set_blob(h,"settings_v3",&s,sizeof(s));if(rc==ESP_OK)rc=nvs_commit(h);nvs_close(h);if(rc!=ESP_OK)return false;} {std::lock_guard<std::mutex> g(lock);settings=s;}return true;}
using Base=i2s_audio::I2SAudioSpeakerBase;
// Access the running stream format through a legal pointer-to-member, not a downcast.
struct Access:Base {static auto stream_member(){return &Access::current_stream_info_;}};
static void process(Base *speaker,uint8_t *data,size_t len){Settings s;{std::lock_guard<std::mutex> g(lock);s=settings;}blocks.fetch_add(1,std::memory_order_relaxed);if(s.enabled)active_blocks.fetch_add(1,std::memory_order_relaxed);auto &info=speaker->*Access::stream_member();dsp.process(data,len,info.get_sample_rate(),info.get_channels(),info.get_bits_per_sample(),s);}
} }
// GNU linker wrap: the 32-bit target's size_t may be unsigned int or unsigned long.
// Both ABI variants are supplied; only the one used by the stock speaker is retained.
using EQBase=esphome::i2s_audio::I2SAudioSpeakerBase;
extern "C" void __real__ZN7esphome9i2s_audio19I2SAudioSpeakerBase22apply_software_volume_EPhj(EQBase*,uint8_t*,unsigned int) __attribute__((weak));
extern "C" void __real__ZN7esphome9i2s_audio19I2SAudioSpeakerBase22apply_software_volume_EPhm(EQBase*,uint8_t*,unsigned long) __attribute__((weak));
extern "C" void __wrap__ZN7esphome9i2s_audio19I2SAudioSpeakerBase22apply_software_volume_EPhj(EQBase *s,uint8_t *d,unsigned int n){esphome::streamer_eq::process(s,d,n);__real__ZN7esphome9i2s_audio19I2SAudioSpeakerBase22apply_software_volume_EPhj(s,d,n);}
extern "C" void __wrap__ZN7esphome9i2s_audio19I2SAudioSpeakerBase22apply_software_volume_EPhm(EQBase *s,uint8_t *d,unsigned long n){esphome::streamer_eq::process(s,d,n);__real__ZN7esphome9i2s_audio19I2SAudioSpeakerBase22apply_software_volume_EPhm(s,d,n);}
