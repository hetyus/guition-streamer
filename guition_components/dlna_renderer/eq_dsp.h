#pragma once
#include <cmath>
#include <cstdint>
#include <algorithm>
#include <cstring>
namespace esphome { namespace streamer_eq {
struct Settings { int enabled=0, preamp=-6, balance=0, bass=0; int bands[10]={}; int swap_lr=0; int mono=1; };
struct Filter { float b0=1,b1=0,b2=0,a1=0,a2=0,z1[2]={},z2[2]={}; bool active=false;
 void configure(float f,float fs,float db,float q) { *this=Filter{}; if(db==0 || f>=fs*.48f)return; active=true; const float w=6.28318530718f*f/fs,A=powf(10,db/40),alpha=sinf(w)/(2*q),a0=1+alpha/A; b0=(1+alpha*A)/a0;b1=-2*cosf(w)/a0;b2=(1-alpha*A)/a0;a1=b1;a2=(1-alpha/A)/a0; }
 float process(float x,int c){if(!active)return x;float y=b0*x+z1[c];z1[c]=b1*x-a1*y+z2[c];z2[c]=b2*x-a2*y;return y;}
};
class DSP { Filter filters_[11]; float gain_[2]={1,1}; int rate_=0,channels_=0,bits_=0; Settings current_{}; bool initialized_=false;
 public:
 void reset(){initialized_=false;}
 static void swap_channels(uint8_t *data,size_t len,int channels,int bits){
  if(channels!=2||(bits!=8&&bits!=16&&bits!=24&&bits!=32))return;
  const size_t width=bits/8,frame=2*width;
  for(size_t p=0;p+frame<=len;p+=frame)for(size_t k=0;k<width;k++)std::swap(data[p+k],data[p+width+k]);
 }
 static void output_mode(uint8_t *data,size_t len,int channels,int bits,int mode){
  if(!mode||channels!=2||(bits!=8&&bits!=16&&bits!=24&&bits!=32))return;
  size_t w=bits/8; for(size_t p=0;p+2*w<=len;p+=2*w){
   int64_t v[2]={}; for(int c=0;c<2;c++){uint32_t u=0;for(size_t k=0;k<w;k++)u|=uint32_t(data[p+c*w+k])<<(8*k);v[c]=u;if(u&(uint32_t(1)<<(bits-1)))v[c]-=int64_t(1)<<bits;}
   uint32_t m=uint32_t(mode==2?v[0]:mode==3?v[1]:(v[0]+v[1])/2);for(int c=0;c<2;c++)for(size_t k=0;k<w;k++)data[p+c*w+k]=uint8_t(m>>(8*k));
  }
 }
 void process(uint8_t *data,size_t len,int rate,int channels,int bits,const Settings &s){
  if(!s.enabled){reset();if(s.swap_lr)swap_channels(data,len,channels,bits);output_mode(data,len,channels,bits,s.mono);return;} if(rate<16000||rate>192000||(channels!=1&&channels!=2)||(bits!=8&&bits!=16&&bits!=24&&bits!=32))return;
  if(!initialized_||rate!=rate_||channels!=channels_||bits!=bits_||memcmp(&current_,&s,sizeof(s))!=0){
   initialized_=true;rate_=rate;channels_=channels;bits_=bits;current_=s;
   const float f[]={31.25,62.5,125,250,500,1000,2000,4000,8000,16000};
   for(int i=0;i<10;i++)filters_[i].configure(f[i],rate,s.bands[i],1.41421356f);
   filters_[10].configure(80,rate,s.bass?6:0,.70710678f);
   float g=powf(10,s.preamp/20.f);gain_[0]=g*(channels==2&&s.balance>0?1-s.balance/100.f:1);gain_[1]=g*(channels==2&&s.balance<0?1+s.balance/100.f:1);
  }
  const int width=bits/8;const float scale=ldexpf(1.f,bits-1),inv_scale=1.f/scale;const int64_t limit=int64_t(1)<<(bits-1);const size_t frame=width*channels;
  for(size_t p=0;p+frame<=len;p+=frame)for(int c=0;c<channels;c++){
   uint8_t *b=data+p+c*width; uint32_t raw=0;for(int k=0;k<width;k++)raw|=uint32_t(b[k])<<(8*k);
   int64_t v=raw;if(raw&(uint32_t(1)<<(bits-1)))v-=int64_t(1)<<bits;
   float x=float(v)*inv_scale*gain_[c];for(auto &f:filters_)x=f.process(x,c);
   if(!std::isfinite(x))x=0;int64_t out=x>=1.f?limit-1:x<=-1.f?-limit:std::max(-limit,std::min(limit-1,int64_t(x*scale)));uint32_t u=uint32_t(out);for(int k=0;k<width;k++)b[k]=uint8_t(u>>(8*k));
  }
  if(s.swap_lr)swap_channels(data,len,channels,bits);
  output_mode(data,len,channels,bits,s.mono);
 }
};
} }
