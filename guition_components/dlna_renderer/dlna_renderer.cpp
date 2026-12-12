#include "usb_audio.h"
#include "dlna_renderer.h"
#include "esphome/core/log.h"
#include "esphome/core/hal.h"
#include <esp_netif.h>
#include <esp_netif_ip_addr.h>
#include <esp_mac.h>
#include <lwip/sockets.h>
#include <fcntl.h>
#include <unistd.h>
#include <algorithm>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <cctype>
#include <vector>
#include <utility>
#include "browser.h"
#include "eq_control.h"
#include <nvs.h>
#include <sstream>
#include <strings.h>
#include <esp_crt_bundle.h>
namespace esphome { namespace dlna_renderer {

static bool radio_url_ok(const std::string &u) {
  return u.size()<=2048 && (u.rfind("http://",0)==0 || u.rfind("https://",0)==0) &&
    u.find_first_of("\r\n\t ")==std::string::npos && u.size()>(u[4]=='s'?8:7);
}
static const char *DEFAULT_STATIONS="Jazzy Radio\thttps://radio.musorok.org/listen/jazzy/jazzy.mp3\nPetőfi Rádió\thttps://icast.connectmedia.hu/4738/mr2.mp3\n";
static std::vector<std::string> split_tabs(const std::string &s){std::vector<std::string> v;size_t pos=0;for(;;){auto t=s.find('\t',pos);v.push_back(s.substr(pos,t==std::string::npos?t:t-pos));if(t==std::string::npos)break;pos=t+1;}return v;}
static bool station_list_ok(const std::string &data) {
  if(data.size()>16384 || data.find('\0')!=std::string::npos) return false;
  std::istringstream in(data); std::string line; unsigned count=0;
  while(std::getline(in,line)) {auto f=split_tabs(line); if(++count>40 || f.size()<2 || f.size()>3 || f[0].empty() || f[0].size()>160 || line.find('\r')!=std::string::npos || !radio_url_ok(f[1]) || (f.size()==3&&!f[2].empty()&&!radio_url_ok(f[2]))) return false;}
  return true;
}
static bool stations_load(std::string &out) {
  nvs_handle_t h; auto rc=nvs_open("streamer_ui",NVS_READONLY,&h);
  if(rc==ESP_ERR_NVS_NOT_FOUND){out=DEFAULT_STATIONS;return true;} if(rc!=ESP_OK)return false;
  size_t n=0;rc=nvs_get_blob(h,"stations",nullptr,&n);
  if(rc==ESP_ERR_NVS_NOT_FOUND){nvs_close(h);out=DEFAULT_STATIONS;return true;}
  if(rc!=ESP_OK || n>16385 || n==0){nvs_close(h);return false;}
  std::string data(n,'\0');rc=nvs_get_blob(h,"stations",&data[0],&n);nvs_close(h);
  if(rc!=ESP_OK || data.back()!='\0')return false;data.pop_back();if(!station_list_ok(data))return false;out=std::move(data);return true;
}
static bool stations_save(const std::string &data) {
  nvs_handle_t h;if(nvs_open("streamer_ui",NVS_READWRITE,&h)!=ESP_OK)return false;
  auto rc=nvs_set_blob(h,"stations",data.c_str(),data.size()+1);if(rc==ESP_OK)rc=nvs_commit(h);nvs_close(h);return rc==ESP_OK;
}


struct IcyHeaders { size_t interval=0; };
static esp_err_t icy_headers(esp_http_client_event_t *e) {
  if(e->event_id==HTTP_EVENT_ON_HEADER && e->header_key && e->header_value && strcasecmp(e->header_key,"icy-metaint")==0) {
    auto n=strtoul(e->header_value,nullptr,10); if(n>0 && n<=262144) static_cast<IcyHeaders*>(e->user_data)->interval=n;
  }
  return ESP_OK;
}
static bool icy_read_exact(esp_http_client_handle_t h,char *buf,size_t len,uint32_t started) {
  size_t off=0; while(off<len && millis()-started<12000) {int n=esp_http_client_read(h,buf+off,len-off);if(n<=0)return false;off+=n;}return off==len;
}
static std::string icy_fetch(const std::string &url) {
  IcyHeaders headers; esp_http_client_config_t cfg{};cfg.url=url.c_str();cfg.timeout_ms=2500;cfg.disable_auto_redirect=true;
  cfg.crt_bundle_attach=esp_crt_bundle_attach;cfg.event_handler=icy_headers;cfg.user_data=&headers;
  auto h=esp_http_client_init(&cfg);if(!h)return {};
  esp_http_client_set_header(h,"Icy-MetaData","1");
  std::string result;uint32_t started=millis();
  if(esp_http_client_open(h,0)==ESP_OK) {
    esp_http_client_fetch_headers(h);
    if(esp_http_client_get_status_code(h)==200 && headers.interval) {
      char buf[1024];
      for(unsigned attempt=0;attempt<2 && millis()-started<12000 && result.empty();++attempt) {
        size_t left=headers.interval;while(left){size_t n=std::min(left,sizeof(buf));if(!icy_read_exact(h,buf,n,started))break;left-=n;}if(left)break;
        unsigned char n=0;if(!icy_read_exact(h,reinterpret_cast<char*>(&n),1,started))break;
        std::string data(size_t(n)*16,'\0');if(n&&!icy_read_exact(h,&data[0],data.size(),started))break;
        auto a=data.find("StreamTitle='");if(a!=std::string::npos){a+=13;auto b=data.find("';",a);if(b==std::string::npos)b=data.find('\0',a);if(b!=std::string::npos)result=data.substr(a,std::min<size_t>(b-a,512));}
      }
    }
    esp_http_client_close(h);
  }
  esp_http_client_cleanup(h);return result;
}
void Renderer::clear_radio_locked(){radio_stream_.clear();radio_name_.clear();radio_art_.clear();logo_wait_=0;prepared_logo_.clear();icy_title_.clear();++radio_generation_;}
void Renderer::icy_worker(void *arg){auto *self=static_cast<Renderer*>(arg);std::string url;uint32_t generation;
  {std::lock_guard<std::mutex> l(self->mutex_);url=self->radio_stream_;generation=self->radio_generation_;}
  auto title=url.empty()?std::string():icy_fetch(url);
  {std::lock_guard<std::mutex> l(self->mutex_);if(generation==self->radio_generation_&&!title.empty())self->icy_title_=std::move(title);self->icy_running_=false;}
  vTaskDelete(nullptr);
}
void Renderer::update_metadata(bool ss,bool hs,const std::string &artist,const std::string &title,const std::string &album){
  bool launch=false;{std::lock_guard<std::mutex> l(mutex_);if(ss&&!ss_active_){clear_radio_locked();clear_tracks_locked();}ss_active_=ss;http_active_=hs;ss_artist_=artist;ss_title_=title;ss_album_=album;
  if(hs&&!ss&&!radio_stream_.empty()&&!icy_running_&&(icy_at_==0||millis()-icy_at_>=25000)){icy_at_=millis();icy_running_=true;launch=true;}}
  if(launch&&xTaskCreate(icy_worker,"icy_metadata",8192,this,2,nullptr)!=pdPASS){std::lock_guard<std::mutex> l(mutex_);icy_running_=false;}
}
static std::string clean_line(std::string s){for(auto &ch:s)if(ch=='\r'||ch=='\n'||ch=='\t'||ch=='\0')ch=' ';return s;}

static std::string normalized(std::string s){std::string out;for(unsigned char ch:s){if(ch<128){if(std::isalnum(ch))out+=char(std::tolower(ch));}else out+=char(ch);}return out;}
void Renderer::observe_log(const char *message){
  if(!message||(usb_&&usb_->selected()))return;std::string line(message);if(line.find("micro_decoder.audio_reader:")==std::string::npos)return;
  auto a=line.find("Streaming ");if(a==std::string::npos)return;a+=10;auto z=line.find(" (",a);if(z==std::string::npos)return;auto url=line.substr(a,z-a);
  std::unique_lock<std::mutex> l(mutex_,std::try_to_lock);if(!l.owns_lock())return;
  if(url==radio_stream_){track_index_=-1;return;}
  for(size_t i=0;i<tracks_.size();i++)if(tracks_[i].url==url){track_index_=int(i);return;}
  track_index_=-1;
}
std::vector<std::string> Renderer::panel_info(){
 std::lock_guard<std::mutex> l(mutex_);
 std::string source="Idle",artist,title,album,art;
 if(usb_&&usb_->selected()){source="USB Audio";}else if(state_!="STOPPED" && ss_active_){source="Sendspin / MA";artist=ss_artist_;title=ss_title_;album=ss_album_;}
 else if(state_!="STOPPED" && http_active_ && !radio_stream_.empty()){source=radio_name_;title=icy_title_;art=radio_art_;auto sep=title.find(" - ");if(sep!=std::string::npos){artist=title.substr(0,sep);title=title.substr(sep+3);}}
 else if(state_!="STOPPED" && http_active_){source="DLNA / HTTP";if(track_index_>=0 && size_t(track_index_)<tracks_.size()){auto &t=tracks_[track_index_];artist=t.artist;title=t.title;album=t.album;art=t.art;}}
 return {source,artist,title,album,state_,art};
}
std::string Renderer::pending_logo(){std::lock_guard<std::mutex> l(mutex_);return logo_wait_ ? radio_art_ : std::string();}
void Renderer::logo_prepared(const std::string &url){std::lock_guard<std::mutex> l(mutex_);if(url==radio_art_)prepared_logo_=url;}
void Renderer::panel_command(const std::string &action){std::lock_guard<std::mutex> l(mutex_);if(action=="USB"||action=="Network"||action=="Stop"){queue_.clear();logo_wait_=0;}if(queue_.size()<110)queue_.push_back({action,""});}
void Renderer::panel_toggle(){std::lock_guard<std::mutex> l(mutex_);if(queue_.size()<110)queue_.push_back({state_=="PLAYING"?"Pause":"Resume",""});}
void Renderer::panel_volume(int delta){std::lock_guard<std::mutex> l(mutex_);if(usb_&&usb_->selected()){usb_->set_gain(usb_->gain()+delta);return;}int v=volume_+delta;if(v<0)v=0;if(v>100)v=100;if(queue_.size()<110)queue_.push_front({"SetVolume",std::to_string(v)});}
std::vector<std::vector<std::string>> Renderer::panel_stations(){std::vector<std::vector<std::string>> out;std::string data,line;if(!stations_load(data))return out;std::istringstream in(data);while(std::getline(in,line)){auto f=split_tabs(line);f.resize(3);out.push_back(std::move(f));}return out;}
void Renderer::panel_radio(const std::string &url,const std::string &name,const std::string &art){std::lock_guard<std::mutex> l(mutex_);clear_tracks_locked();clear_radio_locked();radio_stream_=url;radio_name_=name;radio_art_=art;icy_at_=0;queue_.clear();queue_.push_back({"Play",url});}
void Renderer::set_radio_context(const std::string &url,const std::string &name){std::lock_guard<std::mutex> l(mutex_);clear_tracks_locked();clear_radio_locked();radio_stream_=url;radio_name_=name;icy_at_=0;}
static const char *TAG="dlna_renderer";
static const std::string types[]={"urn:schemas-upnp-org:device:MediaRenderer:1","urn:schemas-upnp-org:service:AVTransport:1","urn:schemas-upnp-org:service:RenderingControl:1","urn:schemas-upnp-org:service:ConnectionManager:1"};
static const char *names[]={"AVTransport","RenderingControl","ConnectionManager"};
static const char *protocols="http-get:*:audio/mpeg:*,http-get:*:audio/flac:*,http-get:*:audio/wav:*";
static std::string escape(const std::string &s) { std::string o; for(char c:s) { switch(c){case '&':o+="&amp;";break;case '<':o+="&lt;";break;case '>':o+="&gt;";break;case '\"':o+="&quot;";break;default:o+=c;} } return o; }
static std::string decode(std::string s) { for(auto p: {std::pair<const char*,const char*>{"&lt;","<"},{"&gt;",">"},{"&quot;","\""},{"&apos;","'"},{"&amp;","&"}}) {size_t n=0;while((n=s.find(p.first,n))!=std::string::npos){s.replace(n,strlen(p.first),p.second);n+=strlen(p.second);}}return s; }
static std::string field(const std::string &s,const std::string &key) { auto a=s.find("<"+key+">"); if(a==std::string::npos)return {};a+=key.size()+2;auto b=s.find("</"+key+">",a);return b==std::string::npos?std::string():decode(s.substr(a,b-a)); }
static std::string el(const std::string &k,const std::string &v){return "<"+k+">"+escape(v)+"</"+k+">";}
struct Arg {const char *name;const char *var;bool out;};
struct Action {const char *name;std::vector<Arg> args;};
static const std::vector<Action> acts[]={
 {{"SetAVTransportURI",{{"InstanceID","A_ARG_TYPE_InstanceID",0},{"CurrentURI","AVTransportURI",0},{"CurrentURIMetaData","AVTransportURIMetaData",0}}},{"Play",{{"InstanceID","A_ARG_TYPE_InstanceID",0},{"Speed","TransportPlaySpeed",0}}},{"Stop",{{"InstanceID","A_ARG_TYPE_InstanceID",0}}},{"Pause",{{"InstanceID","A_ARG_TYPE_InstanceID",0}}},{"GetTransportInfo",{{"InstanceID","A_ARG_TYPE_InstanceID",0},{"CurrentTransportState","TransportState",1},{"CurrentTransportStatus","TransportStatus",1},{"CurrentSpeed","TransportPlaySpeed",1}}},{"GetPositionInfo",{{"InstanceID","A_ARG_TYPE_InstanceID",0},{"Track","CurrentTrack",1},{"TrackDuration","CurrentTrackDuration",1},{"TrackMetaData","CurrentTrackMetaData",1},{"TrackURI","CurrentTrackURI",1},{"RelTime","RelativeTimePosition",1},{"AbsTime","AbsoluteTimePosition",1},{"RelCount","RelativeCounterPosition",1},{"AbsCount","AbsoluteCounterPosition",1}}},{"GetMediaInfo",{{"InstanceID","A_ARG_TYPE_InstanceID",0},{"NrTracks","NumberOfTracks",1},{"MediaDuration","CurrentMediaDuration",1},{"CurrentURI","AVTransportURI",1},{"CurrentURIMetaData","AVTransportURIMetaData",1},{"NextURI","NextAVTransportURI",1},{"NextURIMetaData","NextAVTransportURIMetaData",1},{"PlayMedium","PlaybackStorageMedium",1},{"RecordMedium","RecordStorageMedium",1},{"WriteStatus","RecordMediumWriteStatus",1}}},{"GetCurrentTransportActions",{{"InstanceID","A_ARG_TYPE_InstanceID",0},{"Actions","CurrentTransportActions",1}}}},
 {{"GetVolume",{{"InstanceID","A_ARG_TYPE_InstanceID",0},{"Channel","A_ARG_TYPE_Channel",0},{"CurrentVolume","Volume",1}}},{"SetVolume",{{"InstanceID","A_ARG_TYPE_InstanceID",0},{"Channel","A_ARG_TYPE_Channel",0},{"DesiredVolume","Volume",0}}},{"GetMute",{{"InstanceID","A_ARG_TYPE_InstanceID",0},{"Channel","A_ARG_TYPE_Channel",0},{"CurrentMute","Mute",1}}},{"SetMute",{{"InstanceID","A_ARG_TYPE_InstanceID",0},{"Channel","A_ARG_TYPE_Channel",0},{"DesiredMute","Mute",0}}}},
 {{"GetProtocolInfo",{{"Source","SourceProtocolInfo",1},{"Sink","SinkProtocolInfo",1}}},{"GetCurrentConnectionIDs",{{"ConnectionIDs","CurrentConnectionIDs",1}}},{"GetCurrentConnectionInfo",{{"ConnectionID","A_ARG_TYPE_ConnectionID",0},{"RcsID","A_ARG_TYPE_RcsID",1},{"AVTransportID","A_ARG_TYPE_AVTransportID",1},{"ProtocolInfo","A_ARG_TYPE_ProtocolInfo",1},{"PeerConnectionManager","A_ARG_TYPE_ConnectionManager",1},{"PeerConnectionID","A_ARG_TYPE_ConnectionID",1},{"Direction","A_ARG_TYPE_Direction",1},{"Status","A_ARG_TYPE_ConnectionStatus",1}}}}
};
static std::string scpd(int i){std::string s="<?xml version=\"1.0\"?><scpd xmlns=\"urn:schemas-upnp-org:service-1-0\"><specVersion><major>1</major><minor>0</minor></specVersion><actionList>";std::vector<std::string> vars;for(auto &a:acts[i]){s+="<action>"+el("name",a.name)+"<argumentList>";for(auto &v:a.args){s+="<argument>"+el("name",v.name)+el("direction",v.out?"out":"in")+el("relatedStateVariable",v.var)+"</argument>";if(std::find(vars.begin(),vars.end(),v.var)==vars.end())vars.push_back(v.var);}s+="</argumentList></action>";}s+="</actionList><serviceStateTable>";for(auto &v:vars){std::string t="string";if(v=="Volume")t="ui2";else if(v=="Mute")t="boolean";else if(v=="A_ARG_TYPE_InstanceID"||v=="CurrentTrack"||v=="NumberOfTracks")t="ui4";else if(v=="RelativeCounterPosition"||v=="AbsoluteCounterPosition"||v=="A_ARG_TYPE_ConnectionID"||v=="A_ARG_TYPE_RcsID"||v=="A_ARG_TYPE_AVTransportID")t="i4";s+="<stateVariable sendEvents=\"no\">"+el("name",v)+el("dataType",t);if(v=="Volume")s+="<allowedValueRange><minimum>0</minimum><maximum>100</maximum><step>1</step></allowedValueRange>";if(v=="A_ARG_TYPE_Channel")s+="<allowedValueList><allowedValue>Master</allowedValue></allowedValueList>";s+="</stateVariable>";}return s+"</serviceStateTable></scpd>";}
void Renderer::dump_config(){ESP_LOGCONFIG(TAG,"Experimental DLNA renderer: HTTP port 80, SSDP 1900");}
bool Renderer::start(const std::string &ip){static bool eq_loaded=false;if(!eq_loaded){streamer_eq::load();eq_loaded=true;}ip_=ip;uint8_t mac[6];esp_read_mac(mac,ESP_MAC_WIFI_STA);char id[64];snprintf(id,sizeof(id),"uuid:53504e44-4c4e-4100-8000-%02x%02x%02x%02x%02x%02x",mac[0],mac[1],mac[2],mac[3],mac[4],mac[5]);uuid_=id;
 httpd_config_t cfg=HTTPD_DEFAULT_CONFIG();cfg.server_port=80;cfg.ctrl_port=32771;cfg.uri_match_fn=httpd_uri_match_wildcard;cfg.max_open_sockets=3;cfg.lru_purge_enable=true;cfg.stack_size=12288;cfg.recv_wait_timeout=2;cfg.send_wait_timeout=2;
 if(httpd_start(&http_,&cfg)!=ESP_OK){http_=nullptr;return false;}for(auto method:{HTTP_GET,HTTP_POST}){httpd_uri_t u={};u.uri="/*";u.method=method;u.handler=handle;u.user_ctx=this;if(httpd_register_uri_handler(http_,&u)!=ESP_OK){stop();return false;}}
 udp_=::socket(AF_INET,SOCK_DGRAM,IPPROTO_UDP);if(udp_<0){stop();return false;}int yes=1;setsockopt(udp_,SOL_SOCKET,SO_REUSEADDR,&yes,sizeof(yes));sockaddr_in a={};a.sin_family=AF_INET;a.sin_port=htons(1900);a.sin_addr.s_addr=htonl(INADDR_ANY);if(bind(udp_,(sockaddr*)&a,sizeof(a))<0){stop();return false;}ip_mreq m={};m.imr_multiaddr.s_addr=inet_addr("239.255.255.250");m.imr_interface.s_addr=inet_addr(ip.c_str());if(setsockopt(udp_,IPPROTO_IP,IP_ADD_MEMBERSHIP,&m,sizeof(m))<0){stop();return false;}fcntl(udp_,F_SETFL,O_NONBLOCK);announce_=0;ESP_LOGI(TAG,"Renderer ready at %s:80",ip.c_str());return true;}
void Renderer::stop(){if(udp_>=0){close(udp_);udp_=-1;}if(http_){httpd_stop(http_);http_=nullptr;}}
void Renderer::ssdp(){sockaddr_in peer={};socklen_t n=sizeof(peer);char buf[2048];std::vector<std::string> targets={"upnp:rootdevice",uuid_,types[0],types[1],types[2],types[3]};std::string loc="http://"+ip_+":80/device.xml";for(int k=0;k<4;k++){int len=recvfrom(udp_,buf,sizeof(buf)-1,0,(sockaddr*)&peer,&n);if(len<=0)break;buf[len]=0;std::string q(buf);if(q.find("M-SEARCH")!=0)continue;std::string low=q;std::transform(low.begin(),low.end(),low.begin(),[](unsigned char c){return std::tolower(c);});auto p=low.find("\r\nst:");if(p==std::string::npos)continue;p+=5;while(p<q.size()&&q[p]==' ')p++;auto e=q.find("\r\n",p);std::string st=q.substr(p,e-p);for(auto &t:targets){if(st!="ssdp:all"&&st!=t)continue;std::string usn=uuid_+(t==uuid_?"":"::"+t);std::string r="HTTP/1.1 200 OK\r\nCACHE-CONTROL: max-age=120\r\nEXT:\r\nLOCATION: "+loc+"\r\nSERVER: ESP32/1.0 UPnP/1.0 Sendspin/0.3\r\nST: "+t+"\r\nUSN: "+usn+"\r\n\r\n";sendto(udp_,r.data(),r.size(),0,(sockaddr*)&peer,n);}}
 if(announce_==0||millis()-announce_>60000){announce_=millis();sockaddr_in dest={};dest.sin_family=AF_INET;dest.sin_port=htons(1900);dest.sin_addr.s_addr=inet_addr("239.255.255.250");for(auto &t:targets){std::string r="NOTIFY * HTTP/1.1\r\nHOST: 239.255.255.250:1900\r\nCACHE-CONTROL: max-age=120\r\nLOCATION: "+loc+"\r\nNT: "+t+"\r\nNTS: ssdp:alive\r\nSERVER: ESP32/1.0 UPnP/1.0 Sendspin/0.3\r\nUSN: "+uuid_+(t==uuid_?"":"::"+t)+"\r\n\r\n";sendto(udp_,r.data(),r.size(),0,(sockaddr*)&dest,sizeof(dest));}}}
void Renderer::loop(){if(usb_profile_==2){if(http_||udp_>=0)stop();}else if(!http_&&millis()-retry_>5000){retry_=millis();auto *net=esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");esp_netif_ip_info_t info={};if(net&&esp_netif_get_ip_info(net,&info)==ESP_OK&&info.ip.addr){char b[20];snprintf(b,sizeof(b),IPSTR,IP2STR(&info.ip));start(b);}}if(udp_>=0&&usb_profile_==0)ssdp();std::deque<Command> cmds;{std::lock_guard<std::mutex> l(mutex_);if(!queue_.empty() && millis()-command_at_>=100){command_at_=millis(); auto &front=queue_.front(); bool radio=front.action=="Play" && front.value==radio_stream_ && !radio_art_.empty(); if(radio && !logo_wait_){logo_wait_=millis();cmds.push_back({"Stop",""});} else if(!radio || prepared_logo_==radio_art_ || millis()-logo_wait_>12000){logo_wait_=0;cmds.push_back(std::move(front));queue_.pop_front();}}volume_=int(player_->volume*100+0.5f);muted_=player_->is_muted();switch(player_->state){case media_player::MEDIA_PLAYER_STATE_PLAYING:state_="PLAYING";break;case media_player::MEDIA_PLAYER_STATE_PAUSED:state_="PAUSED_PLAYBACK";break;default:state_="STOPPED";}}
 for(auto &c:cmds){if(usb_ && c.action=="USB"){usb_->select();auto stop_call=player_->make_call();stop_call.set_command(media_player::MEDIA_PLAYER_COMMAND_STOP);stop_call.perform();continue;}if(usb_ && c.action=="Network"){usb_->deselect();continue;}if(usb_ && (c.action=="Play"||c.action=="Resume"||c.action=="Stop"))usb_->deselect();auto call=player_->make_call();if(c.action=="Play")call.set_media_url(c.value);else if(c.action=="Enqueue"){call.set_command(media_player::MEDIA_PLAYER_COMMAND_ENQUEUE);call.set_media_url(c.value);}else if(c.action=="Next")call.set_command(media_player::MEDIA_PLAYER_COMMAND_NEXT);else if(c.action=="Previous")call.set_command(media_player::MEDIA_PLAYER_COMMAND_PREVIOUS);else if(c.action=="Resume")call.set_command(media_player::MEDIA_PLAYER_COMMAND_PLAY);else if(c.action=="Stop")call.set_command(media_player::MEDIA_PLAYER_COMMAND_STOP);else if(c.action=="Pause")call.set_command(media_player::MEDIA_PLAYER_COMMAND_PAUSE);else if(c.action=="SetVolume")call.set_volume(std::atoi(c.value.c_str())/100.0f);else if(c.action=="SetMute")call.set_command(c.value=="1"?media_player::MEDIA_PLAYER_COMMAND_MUTE:media_player::MEDIA_PLAYER_COMMAND_UNMUTE);call.perform();}}
esp_err_t Renderer::handle(httpd_req_t *r){return static_cast<Renderer*>(r->user_ctx)->request(r);}
esp_err_t Renderer::request(httpd_req_t *r){std::string path=r->uri;if(path=="/"||path=="/browser"||path=="/browser/"){httpd_resp_set_type(r,"text/html; charset=utf-8");return httpd_resp_send(r,BROWSER_HTML,HTTPD_RESP_USE_STRLEN);}if(path.rfind("/browser/",0)==0&&r->method==HTTP_POST){if(r->content_len>(path=="/browser/playlist"?131072: path=="/browser/stations-save"?16384:8192))return httpd_resp_send_err(r,HTTPD_400_BAD_REQUEST,"Request too large");std::string b(r->content_len,'\0');size_t off=0;while(off<b.size()){int n=httpd_req_recv(r,&b[off],b.size()-off);if(n<=0)return ESP_FAIL;off+=n;}std::string result; if(path=="/browser/eq")result=streamer_eq::get();else if(path=="/browser/eq-probe")result=streamer_eq::probe();else if(path=="/browser/eq-set"||path=="/browser/eq-save"){if(!streamer_eq::set(b,path=="/browser/eq-save"))return httpd_resp_send_err(r,HTTPD_400_BAD_REQUEST,"EQ settings invalid or save failed");result=streamer_eq::get();}else if(path=="/browser/discover")result=browser_discover();else if(path=="/browser/describe"){if(!browser_url(b)||!browser_fetch(b,"","",result))return httpd_resp_send_err(r,HTTPD_400_BAD_REQUEST,"Device description unavailable (LAN IPv4 HTTP only)");}else if(path=="/browser/browse"){auto a=b.find('\n'),z=a==std::string::npos?a:b.find('\n',a+1);if(z==std::string::npos)return httpd_resp_send_err(r,HTTPD_400_BAD_REQUEST,"Invalid browse request");auto u=b.substr(0,a),svc=b.substr(a+1,z-a-1);if(!browser_url(u)||svc.rfind("urn:schemas-upnp-org:service:ContentDirectory:",0)!=0||svc.find_first_of("\r\n\"")!=std::string::npos||!browser_fetch(u,svc,b.substr(z+1),result))return httpd_resp_send_err(r,HTTPD_400_BAD_REQUEST,"ContentDirectory Browse failed");}else if(path=="/browser/stations"){if(!stations_load(result))return httpd_resp_send_err(r,HTTPD_500_INTERNAL_SERVER_ERROR,"Station storage read failed");}
else if(path=="/browser/stations-save"){if(!station_list_ok(b))return httpd_resp_send_err(r,HTTPD_400_BAD_REQUEST,"Invalid station list (max 40, 16 KiB)");if(!stations_save(b))return httpd_resp_send_err(r,HTTPD_500_INTERNAL_SERVER_ERROR,"Flash save failed");result="OK";}
else if(path=="/browser/usb"||path=="/browser/network"){panel_command(path=="/browser/usb"?"USB":"Network");result="OK";}
else if(path=="/browser/status"){std::lock_guard<std::mutex> l(mutex_);result=(usb_&&usb_->selected()?(usb_->active()?"PLAYING":"STOPPED"):state_)+"\n"+std::to_string(usb_&&usb_->selected()?usb_->gain():volume_)+"\n"+((usb_&&usb_->selected()?usb_->muted():muted_)?"1":"0");
  std::string source,artist,title,album,art;
  if(usb_&&usb_->selected()){source="USB Audio";}else if(state_!="STOPPED" && ss_active_){source="Sendspin / MA";artist=ss_artist_;title=ss_title_;album=ss_album_;}
  else if(state_!="STOPPED" && http_active_ && !radio_stream_.empty()){source="Webrádió · "+radio_name_;title=icy_title_;art=radio_art_;auto sep=title.find(" - ");if(sep!=std::string::npos){artist=title.substr(0,sep);title=title.substr(sep+3);}else{auto t=normalized(title),n=normalized(radio_name_);if(t==n||t=="bartokradio"||t=="petofiradio"||t=="kossuthradio")title.clear();}}
  else if(state_!="STOPPED" && http_active_ && !tracks_.empty()){source="DLNA könyvtár";if(track_index_>=0 && size_t(track_index_)<tracks_.size()){auto &t=tracks_[track_index_];title=t.title;artist=t.artist;album=t.album;art=t.art;}}
  else if(state_!="STOPPED" && http_active_)source="HTTP / DLNA renderer";
  result+="\n"+clean_line(source)+"\n"+clean_line(artist)+"\n"+clean_line(title)+"\n"+clean_line(album)+"\n"+clean_line(art)+"\n"+std::to_string(track_index_);}
else if(path=="/browser/queue"){std::lock_guard<std::mutex> l(mutex_);for(auto &t:tracks_)result+=clean_line(t.title)+"\t"+clean_line(t.artist)+"\t"+clean_line(t.album)+"\n";}
else if(path=="/browser/playlist"){
  std::istringstream in(b);std::string u;std::deque<Command> cmds;std::vector<Track> tracks;
  while(std::getline(in,u)){auto f=split_tabs(u);if(tracks.size()>=100||f.empty()||f.size()>5||!browser_url(f[0]))return httpd_resp_send_err(r,HTTPD_400_BAD_REQUEST,"Invalid playlist (max 100 LAN HTTP tracks)");f.resize(5);if(f[1].size()>512||f[2].size()>512||f[3].size()>512||(!f[4].empty()&&!radio_url_ok(f[4])))return httpd_resp_send_err(r,HTTPD_400_BAD_REQUEST,"Invalid metadata");cmds.push_back({tracks.empty()?"Play":"Enqueue",f[0]});tracks.push_back({f[0],f[1],f[2],f[3],f[4]});}
  if(tracks.empty())return httpd_resp_send_err(r,HTTPD_400_BAD_REQUEST,"Empty playlist");
  std::lock_guard<std::mutex> l(mutex_);clear_radio_locked();tracks_.swap(tracks);track_index_=-1;queue_.swap(cmds);result="OK";
}
else if(path=="/browser/play"||path=="/browser/radio"||path=="/browser/stop"||path=="/browser/pause"||path=="/browser/resume"||path=="/browser/next-track"||path=="/browser/previous-track"||path=="/browser/volume"||path=="/browser/mute"){
  std::string action;
  if(path=="/browser/play"||path=="/browser/radio"){if(!(path=="/browser/play"?browser_url(b):radio_url_ok(b)))return httpd_resp_send_err(r,HTTPD_400_BAD_REQUEST,"Invalid audio URL");action="Play";}
  else if(path=="/browser/stop")action="Stop";else if(path=="/browser/pause")action="Pause";else if(path=="/browser/resume")action="Resume";else if(path=="/browser/next-track")action="Next";else if(path=="/browser/previous-track")action="Previous";
  else if(path=="/browser/volume"){if(b.empty()||b.size()>3||b.find_first_not_of("0123456789")!=std::string::npos||atoi(b.c_str())>100)return httpd_resp_send_err(r,HTTPD_400_BAD_REQUEST,"Invalid volume");action="SetVolume";}
  else {if(b!="0"&&b!="1")return httpd_resp_send_err(r,HTTPD_400_BAD_REQUEST,"Invalid mute");action="SetMute";}
  if(usb_&&usb_->selected()&&(action=="SetVolume"||action=="SetMute")){if(action=="SetVolume")usb_->set_gain(atoi(b.c_str()));else usb_->set_muted(b=="1");return httpd_resp_sendstr(r,"OK");}
  std::string station_name,station_art;
  if(path=="/browser/radio"){std::string data;if(stations_load(data)){std::istringstream in(data);std::string line;while(std::getline(in,line)){auto f=split_tabs(line);if(f.size()>=2&&f[1]==b){station_name=f[0];if(f.size()==3)station_art=f[2];break;}}}if(station_name.empty())station_name="Webrádió";}
  std::lock_guard<std::mutex> l(mutex_);if(action=="Play"||action=="Stop"){queue_.clear();clear_radio_locked();clear_tracks_locked();if(path=="/browser/radio"){radio_stream_=b;radio_name_=station_name;radio_art_=station_art;icy_at_=0;}}if(queue_.size()>=110)return httpd_resp_send_err(r,HTTPD_500_INTERNAL_SERVER_ERROR,"Queue full");if(action=="SetVolume"||action=="SetMute")queue_.push_front({action,b});else queue_.push_back({action,b});result="OK";
}else return httpd_resp_send_err(r,HTTPD_404_NOT_FOUND,"Not found");httpd_resp_set_type(r,"text/plain; charset=utf-8");return httpd_resp_send(r,result.data(),result.size());}auto reply=[&](const std::string &s){httpd_resp_set_type(r,"text/xml; charset=utf-8");return httpd_resp_send(r,s.data(),s.size());};if(r->method==HTTP_GET){if(path=="/device.xml"){std::string s="<?xml version=\"1.0\"?><root xmlns=\"urn:schemas-upnp-org:device-1-0\"><specVersion><major>1</major><minor>0</minor></specVersion><device>"+el("deviceType",types[0])+el("friendlyName","Guition Streamer DLNA")+el("manufacturer","DIY")+el("modelName","Guition JC3248W535")+el("UDN",uuid_)+"<serviceList>";for(int i=0;i<3;i++){std::string n=names[i];s+="<service>"+el("serviceType",types[i+1])+el("serviceId","urn:upnp-org:serviceId:"+n)+el("SCPDURL","/"+n+".xml")+el("controlURL","/"+n+"/control")+el("eventSubURL","/"+n+"/event")+"</service>";}return reply(s+"</serviceList></device></root>");}for(int i=0;i<3;i++)if(path=="/"+std::string(names[i])+".xml")return reply(scpd(i));return httpd_resp_send_err(r,HTTPD_404_NOT_FOUND,"Not found");}
 int i=-1;for(int j=0;j<3;j++)if(path=="/"+std::string(names[j])+"/control")i=j;if(i<0)return httpd_resp_send_err(r,HTTPD_404_NOT_FOUND,"Not found");if(r->content_len>16384)return httpd_resp_send_err(r,HTTPD_400_BAD_REQUEST,"Too large");std::string body(r->content_len,'\0');size_t off=0;while(off<body.size()){int n=httpd_req_recv(r,&body[off],body.size()-off);if(n<=0)return ESP_FAIL;off+=n;}char h[256]={};httpd_req_get_hdr_value_str(r,"SOAPAction",h,sizeof(h));std::string action=h;auto hash=action.find('#');if(hash!=std::string::npos)action=action.substr(hash+1);if(!action.empty()&&action.back()=='\"')action.pop_back();std::string out;int error=0;
 {std::lock_guard<std::mutex> l(mutex_);auto push=[&](std::string a,std::string v){if(a=="Play"||a=="Stop"){queue_.clear();clear_radio_locked();clear_tracks_locked();}if(queue_.size()<110)queue_.push_back({a,v});else error=501;};if(usb_&&usb_->selected()&&(action=="Play"||action=="SetAVTransportURI"||action=="Stop"||action=="Pause"))error=701;else if(action=="SetAVTransportURI"){auto u=field(body,"CurrentURI");if(u.rfind("http://",0)!=0&&u.rfind("https://",0)!=0)error=714;else uri_=u;}else if(action=="Play"){if(uri_.empty())error=701;else push(action,uri_);}else if(action=="Stop"||action=="Pause")push(action,"");else if(action=="SetVolume"){auto v=field(body,"DesiredVolume");int x=atoi(v.c_str());if(v.empty()||x<0||x>100)error=402;else push(action,v);}else if(action=="SetMute"){auto v=field(body,"DesiredMute");if(v=="0"||v=="1"){muted_=v=="1";push(action,v);}else error=402;}else if(action=="GetVolume")out=el("CurrentVolume",std::to_string(volume_));else if(action=="GetMute")out=el("CurrentMute",muted_?"1":"0");else if(action=="GetTransportInfo")out=el("CurrentTransportState",state_)+el("CurrentTransportStatus","OK")+el("CurrentSpeed","1");else if(action=="GetPositionInfo")out=el("Track","1")+el("TrackDuration","00:00:00")+el("TrackMetaData","")+el("TrackURI",uri_)+el("RelTime","00:00:00")+el("AbsTime","00:00:00")+el("RelCount","2147483647")+el("AbsCount","2147483647");else if(action=="GetMediaInfo")out=el("NrTracks",uri_.empty()?"0":"1")+el("MediaDuration","00:00:00")+el("CurrentURI",uri_)+el("CurrentURIMetaData","")+el("NextURI","")+el("NextURIMetaData","")+el("PlayMedium","NETWORK")+el("RecordMedium","NOT_IMPLEMENTED")+el("WriteStatus","NOT_IMPLEMENTED");else if(action=="GetCurrentTransportActions")out=el("Actions","Play,Stop,Pause");else if(action=="GetProtocolInfo")out=el("Source","")+el("Sink",protocols);else if(action=="GetCurrentConnectionIDs")out=el("ConnectionIDs","0");else if(action=="GetCurrentConnectionInfo")out=el("RcsID","0")+el("AVTransportID","0")+el("ProtocolInfo","")+el("PeerConnectionManager","")+el("PeerConnectionID","-1")+el("Direction","Input")+el("Status","OK");else error=401;}
 std::string pre="<?xml version=\"1.0\"?><s:Envelope xmlns:s=\"http://schemas.xmlsoap.org/soap/envelope/\" s:encodingStyle=\"http://schemas.xmlsoap.org/soap/encoding/\"><s:Body>";if(error){httpd_resp_set_status(r,"500 Internal Server Error");return reply(pre+"<s:Fault><faultcode>s:Client</faultcode><faultstring>UPnPError</faultstring><detail><UPnPError xmlns=\"urn:schemas-upnp-org:control-1-0\">"+el("errorCode",std::to_string(error))+el("errorDescription","Action failed")+"</UPnPError></detail></s:Fault></s:Body></s:Envelope>");}return reply(pre+"<u:"+action+"Response xmlns:u=\""+types[i+1]+"\">"+out+"</u:"+action+"Response></s:Body></s:Envelope>");}
}}
