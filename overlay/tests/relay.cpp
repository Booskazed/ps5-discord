// SPDX-License-Identifier: GPL-3.0-or-later
#include "../src/core/relay_audio.hpp"
#include "../../src/voice_relay.h"
#include <cassert>
#include <cstdio>
#include <vector>
static unsigned frames,play_bytes;
static int frame(void*,std::uint8_t type,std::uint8_t flags,const std::uint8_t*,unsigned n){
    ++frames;
    if(type=='C')assert(flags==3&&n==0);
    if(type=='P'){assert(n%4==0);play_bytes+=n;}
    return 1;
}
static void framing(){
    // Fragment every boundary; unknown frames must not desynchronize subsequent PCM.
    const std::uint8_t wire[]={'C',3,0,0,'?',0,3,0,1,2,3,'P',0,4,0,1,0,2,0};
    for(unsigned split=0;split<=sizeof wire;split++){
        voice_relay_parser parser{};frames=play_bytes=0;
        assert(voice_relay_feed(&parser,wire,split,frame,nullptr));
        assert(voice_relay_feed(&parser,wire+split,sizeof wire-split,frame,nullptr));
        assert(frames==3&&play_bytes==4&&parser.used==0);
    }
    voice_relay_parser parser{};frames=0;
    for(auto byte:wire)assert(voice_relay_feed(&parser,&byte,1,frame,nullptr));
    assert(frames==3);
    const std::uint8_t oversized[]={'P',0,1,16};
    assert(!voice_relay_feed(&parser,oversized,sizeof oversized,frame,nullptr));
}
static std::vector<std::uint8_t> ramp(unsigned n){
    std::vector<std::uint8_t> bytes(n*4);
    for(unsigned i=0;i<n;i++)for(unsigned c=0;c<2;c++){
        const auto v=std::uint16_t(c?-(int)i:(int)i);
        bytes[4*i+2*c]=v&255;bytes[4*i+2*c+1]=v>>8;
    }
    return bytes;
}
static void drift(){
    overlay::RelayAudio audio;
    auto bytes=ramp(12000);std::int16_t out[512];
    audio.push(bytes.data(),1536*4);
    assert(audio.render(out)&&audio.ratio()==65536&&audio.count==1280);
    for(unsigned i=0;i<256;i++){assert(out[2*i]==int(i));assert(out[2*i+1]==-int(i));}
    audio.clear();audio.push(bytes.data(),6000*4);
    std::int16_t previous=-1;bool fractional=false;
    for(unsigned grain=0;grain<10;grain++){
        const unsigned head=audio.head,phase=audio.phase;
        assert(audio.render(out));
        // First sample retains the previous grain's fractional source position.
        assert(out[0]==int(head+(phase>>16)));
        assert(out[0]>previous&&out[0]<=previous+2);
        for(unsigned i=1;i<256;i++){
            assert(out[2*i]>=out[2*i-2]&&out[2*i]<=out[2*i-2]+2);
            assert(out[2*i+1]==-out[2*i]||out[2*i+1]==-out[2*i]-1);
        }
        previous=out[510];fractional|=audio.phase!=0;
    }
    assert(fractional&&audio.count<6000-2560&&audio.ratio()<65536);
    // Returning below target switches to 1:1, preserving fractional phase.
    while(audio.count>overlay::RelayAudio::target)audio.render(out);
    unsigned phase=audio.phase;audio.render(out);
    assert(audio.ratio()==65536&&audio.phase==phase);
    audio.clear();audio.push(bytes.data(),unsigned(bytes.size()));
    assert(audio.count==audio.capacity);
    audio.render(out);assert(out[0]==2400); // Oldest 50 ms discarded at cap.
    audio.clear();assert(audio.render(out)&&!audio.primed);
    for(auto sample:out)assert(sample==0);
}
static void priming(){
    overlay::RelayAudio audio;auto bytes=ramp(3000);std::int16_t out[512];
    audio.push(bytes.data(),1535*4);
    assert(audio.render(out)&&!audio.primed&&audio.count==1535);
    for(auto sample:out)assert(sample==0);
    audio.push(bytes.data(),4);
    assert(audio.render(out)&&audio.primed&&audio.count==1280);
    assert(out[2]==1);
    for(unsigned i=0;i<5;i++)assert(audio.render(out));
    assert(!audio.count&&!audio.primed); // Exact grain boundary: no dropout.
    audio.push(bytes.data(),960*4);
    assert(audio.render(out)&&!audio.primed&&audio.count==960);
    for(auto sample:out)assert(sample==0);
    audio.push(bytes.data(),600*4);
    for(unsigned i=0;i<6;i++)assert(audio.render(out));
    assert(!audio.render(out)&&!audio.primed&&!audio.count); // One mid-grain dropout.
    assert(audio.render(out)); // Idle silence does not count again.
    audio.push(bytes.data(),1536*4);assert(audio.render(out)&&audio.primed);
    audio.clear();assert(!audio.primed);
    // Fractional drift phase must not strand the last frame and prevent re-priming.
    audio.push(bytes.data(),1536*4);audio.phase=32768;
    for(unsigned i=0;i<6;i++)assert(audio.render(out));
    assert(!audio.count&&!audio.primed);
}
static void jitter(){
    overlay::RelayAudio audio;auto bytes=ramp(960);std::int16_t out[512];
    // Fixed 20 ms source cadence; arrival offsets span -10..+10 ms.
    const int offsets[]={0,480,0,-480,0};
    unsigned burst=0,played=0,primes=0;
    for(int at=0;at<48000*10;at+=256){
        while(int(burst*960)+offsets[burst%5]<=at){
            audio.push(bytes.data(),unsigned(bytes.size()));++burst;
        }
        const bool primed=audio.primed;
        assert(audio.render(out));
        if(!primed&&audio.primed)++primes;
        if(audio.primed)++played;
    }
    assert(played>1800&&primes==1);
}
int main(){framing();drift();priming();jitter();puts("PASS: relay fragmented/unknown/oversize frames, Q16 drift, phase continuity, queue cap, priming, jitter, dropout-only underruns");}
