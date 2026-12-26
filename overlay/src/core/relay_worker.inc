// SPDX-License-Identifier: AGPL-3.0-or-later
// Included inside the worker namespace. No Mono, no strong socket/pthread imports.
struct RelayWorker {
    std::atomic<bool> stop{false},done{false};
    pthread_t thread{};
    bool started=false;
    int fd=-1,out=-1,in=-1;
    unsigned wanted=0;
    std::uint32_t mic_generation=0,identity_generation=0,opened_identity=0;
    std::int32_t mic_user=-1,opened_user=-1;
    // Output port. out_user is the chat user it was opened for (-1: MAIN). PERSONAL stays
    // off for failed_user until the chat flag or the identity changes, or a new connection.
    std::int32_t out_user=-1,failed_user=-1;
    std::uint32_t out_identity=0,failed_identity=0;
    // The PERSONAL port while it is wanted. Without a headset it reaches nobody: it stays open
    // to see one plugged in, and out is MAIN meanwhile.
    int chat=-1;
    std::uint64_t chat_check_at=0;
    char port_state[65]{}; // last logged, as hex
    bool mic_ack_pending=false;
    bool unavailable=false,protocol_refused=false;
    std::uint64_t mic_retry_at=0;
    voice_relay_parser parser{};
    RelayAudio audio;
    std::uint8_t tx[8192]{};
    unsigned tx_len=0;
    std::uint64_t grains=0,underruns=0,primes=0,mic_grains=0,mic_errors=0,last_log=0;
    using Open=int(*)(int,int,int,unsigned,unsigned,unsigned);
    using Close=int(*)(int);
    using Output=int(*)(int,const void*);
    using Input=int(*)(int,void*);
    using Send=ssize_t(*)(int,const void*,size_t,int);
    using Recv=ssize_t(*)(int,void*,size_t,int);
    using Poll=int(*)(pollfd*,nfds_t,int);
    int error()const{return *fn<int*(*)()>(RelayError)();}
    bool flush(){
        while(tx_len){
            const auto n=fn<Send>(RelaySend)(fd,tx,tx_len,MSG_DONTWAIT);
            if(n<0&&error()==EINTR)continue;
            if(n<0&&(error()==EAGAIN||error()==EWOULDBLOCK))return true;
            if(n<=0)return false;
            std::memmove(tx,tx+n,tx_len-unsigned(n));tx_len-=unsigned(n);
        }
        return true;
    }
    bool send_frame(unsigned char type,unsigned flags,const void* bytes,unsigned n){
        if(tx_len+4+n>sizeof tx)return false;
        voice_relay_header(tx+tx_len,type,std::uint8_t(flags),n);
        if(n)std::memcpy(tx+tx_len+4,bytes,n);
        tx_len+=4+n;return flush();
    }
    unsigned status()const{return (out>=0?1:0)|(in>=0?2:0)|(unavailable?4:0);}
    bool report(){return send_frame('S',status(),nullptr,0);}
    void close_port(int port){note("RELAY AudioOut close rc=0x%x",unsigned(fn<Close>(AudioOutClose)(port)));}
    void close_out(){
        if(out!=chat)close_port(out);
        if(chat>=0)close_port(chat);
        out=chat=-1;
    }
    int open_main(){
        const int port=fn<Open>(AudioOutOpen)(0xff,0,0,256,48000,1);
        note("RELAY AudioOut open MAIN rc=0x%x",unsigned(port));
        return port;
    }
    std::int32_t chat_user()const{
        if(!(wanted&4)||mic_user<0||(mic_user==failed_user&&identity_generation==failed_identity))return -1;
        return mic_user;
    }
    void chat_failed(){failed_user=out_user;failed_identity=out_identity;}
    // Does the PERSONAL port reach anyone? The first 16-bit field says where a port plays. On
    // 13.00 it is 0x40 ("headphones" in PS4 headers) with a jack headset and 0 without. Other
    // firmware is unverified, so only a plain 0 counts as nobody; no answer changes nothing.
    bool chat_heard(){
        if(!request.functions[AudioOutGetPortState])return out==chat;
        alignas(256) std::uint8_t state[256]={};
        const int rc=fn<int(*)(int,void*)>(AudioOutGetPortState)(chat,state);
        char hex[sizeof port_state];
        for(unsigned i=0;i<32;i++)std::snprintf(hex+2*i,3,"%02x",state[i]);
        if(std::strcmp(port_state,hex)){
            std::memcpy(port_state,hex,sizeof port_state);
            note("RELAY AudioOut state rc=0x%x %s",unsigned(rc),hex);
        }
        return rc<0?out==chat:state[0]||state[1];
    }
    // Headset unplugged: voices move to MAIN (the TV). Plugged in: back to PERSONAL.
    void follow_headset(){
        if(chat<0||now_ms()<chat_check_at)return;
        chat_check_at=now_ms()+500;
        const bool heard=chat_heard();
        if(heard==(out==chat))return;
        if(heard){close_port(out);out=chat;}
        else if(const int port=open_main();port>=0)out=port;
    }
    void close_mic(){
        if(in<0)return;
        int rc=0;
        for(unsigned attempt=0;attempt<3;attempt++){
            rc=fn<Close>(AudioInClose)(in);
            if(rc>=0)break;
            if(attempt<2)usleep(5000);
        }
        if(rc<0)note("RELAY AudioIn close failed after 3 attempts rc=0x%x; treating as closed",unsigned(rc));
        else note("RELAY AudioIn close rc=0x%x",unsigned(rc));
        in=-1;
    }
    bool close_audio(){
        if(in>=0){close_mic();if(fd>=0)(void)report();}
        if(out>=0){close_out();if(fd>=0)(void)report();}
        audio.clear();return true;
    }
    void reset_link(){
        wanted=0;unavailable=false;tx_len=0;parser={};
        mic_ack_pending=false;mic_generation=0;identity_generation=opened_identity=0;
        mic_user=opened_user=failed_user=-1; // A call may have ended while the link was down.
    }
    bool update_audio(){
        if(!(wanted&1)&&out>=0){close_out();audio.clear();if(!report())return false;}
        // Wrong port for the chat flag or the user: reopen below, keeping the queued audio.
        if(out>=0&&(chat_user()!=out_user||(chat>=0&&identity_generation!=out_identity)))close_out();
        if(in>=0&&(!(wanted&2)||mic_user<0||mic_user!=opened_user||identity_generation!=opened_identity)){
            close_mic();if(!report())return false;
        }
        if(!(wanted&2)&&in<0&&mic_ack_pending){
            std::uint8_t generation[4];
            for(unsigned i=0;i<4;i++)generation[i]=std::uint8_t(mic_generation>>(8*i));
            if(!send_frame('A',0,generation,4))return false;
            mic_ack_pending=false;
        }
        if((wanted&1)&&out<0){
            int rc=fn<int(*)()>(AudioOutInit)();note("RELAY AudioOut init rc=0x%x",unsigned(rc));
            // PERSONAL is the PS5's chat audio. It is opt-in; MAIN otherwise, whenever PERSONAL
            // fails, and while it reaches no headset (follow_headset).
            out_user=chat_user();out_identity=identity_generation;
            if(out_user>=0){
                out=fn<Open>(AudioOutOpen)(out_user,3,0,256,48000,1);
                note("RELAY AudioOut open PERSONAL user=0x%x rc=0x%x",unsigned(out_user),unsigned(out));
                if(out<0){chat_failed();out_user=-1;}
                else{chat=out;chat_check_at=0;port_state[0]=0;}
            }
            if(out<0)out=open_main();
            if(!report()||out<0)return false;
        }
        follow_headset();
        // Probe availability even after the core revoked the failed input.
        // No AudioIn is opened without a new exclusive grant.
        if(unavailable&&now_ms()>=mic_retry_at){unavailable=false;if(!report())return false;}
        if((wanted&2)&&mic_user>=0&&in<0&&!unavailable){
            in=fn<Open>(AudioInOpen)(mic_user,0,0,256,48000,1);
            opened_user=mic_user;opened_identity=identity_generation;
            note("RELAY AudioIn open user=0x%x identity=%u rc=0x%x",unsigned(mic_user),identity_generation,unsigned(in));
            if(in<0){wanted&=~2u;unavailable=true;mic_retry_at=now_ms()+2000;}
            if(!report())return false;
        }
        return true;
    }
    static int frame(void* context,std::uint8_t type,std::uint8_t flags,const std::uint8_t* data,unsigned n){
        auto& r=*static_cast<RelayWorker*>(context);
        if(type=='C'){
            if(n!=12)return 0; // No capture without the core's effective owner.
            const auto unpack=[](const std::uint8_t* p){
                return std::uint32_t(p[0])|(std::uint32_t(p[1])<<8)|
                       (std::uint32_t(p[2])<<16)|(std::uint32_t(p[3])<<24);
            };
            r.mic_generation=unpack(data);
            r.mic_user=std::int32_t(unpack(data+4));
            r.identity_generation=unpack(data+8);
            r.mic_ack_pending=!(flags&2);
            r.wanted=flags&7;note("RELAY C play=%u mic=%u chat=%u",flags&1,(flags>>1)&1,(flags>>2)&1);
            if(!(flags&4))r.failed_user=-1; // Turning it off and on tries PERSONAL again.
            if(!(r.wanted&1))r.audio.clear();
        }else if(type=='P'){
            if(n&3)return 0;
            if(r.wanted&1)r.audio.push(data,n);
        }
        return 1;
    }
    bool read_frames(){
        std::uint8_t bytes[4096];
        for(unsigned budget=0;budget<16;budget++){
            const auto n=fn<Recv>(RelayRecv)(fd,bytes,sizeof bytes,MSG_DONTWAIT);
            if(n>0){if(!voice_relay_feed(&parser,bytes,size_t(n),frame,this))return false;}
            else if(n<0&&error()==EINTR)continue;
            else return n<0&&(error()==EAGAIN||error()==EWOULDBLOCK);
        }
        return true;
    }
    bool connect_socket(const sockaddr* address,socklen_t size,std::uint64_t deadline){
        auto control=fn<int(*)(int,int,...)>(RelayFcntl);
        const int flags=control(fd,F_GETFL,0);
        if(flags>=0)(void)control(fd,F_SETFL,flags|O_NONBLOCK);
        const int rc=fn<int(*)(int,const sockaddr*,socklen_t)>(RelayConnect)(fd,address,size);
        if(rc==0)return !stop.load()&&now_ms()<deadline;
        if(error()!=EINPROGRESS&&error()!=EINTR)return false;
        while(!stop.load()&&now_ms()<deadline){
            pollfd p{fd,POLLOUT,0};
            const int ready=fn<Poll>(RelayPoll)(&p,1,20);
            if(ready<0){if(error()==EINTR)continue;return false;}
            if(!ready)continue;
            if(p.revents&(POLLERR|POLLHUP|POLLNVAL))return false;
            if(!(p.revents&POLLOUT))continue;
            int error_code=0;socklen_t n=sizeof error_code;
            return fn<int(*)(int,int,int,void*,socklen_t*)>(RelayGetSockOpt)(fd,SOL_SOCKET,SO_ERROR,&error_code,&n)==0
                &&!error_code&&!stop.load()&&now_ms()<deadline;
        }
        return false;
    }
    bool connect_core(){
        const auto deadline=now_ms()+2000;
        reset_link(); // No previous connection's ACK or generation can escape.
        char key[64];std::size_t got=0;
        if(!read_regular("/user/data/dcord/overlay/control.key",key,sizeof key,got,false)||got!=sizeof key){
            got=0;
            if(!read_regular("/user/data/homebrew/PPSA99072/control.key",key,sizeof key,got,false)||got!=sizeof key)return false;
        }
        fd=fn<int(*)(int,int,int)>(RelaySocket)(AF_INET,SOCK_STREAM,0);if(fd<0)return false;
        const int one=1;
        auto option=fn<int(*)(int,int,int,const void*,socklen_t)>(RelaySetSockOpt);
#ifdef SO_NOSIGPIPE
        if(option(fd,SOL_SOCKET,SO_NOSIGPIPE,&one,sizeof one))return false;
#endif
        if(option(fd,IPPROTO_TCP,TCP_NODELAY,&one,sizeof one))return false;
        sockaddr_in address{};address.sin_family=AF_INET;
        // Network order constants, avoiding new htons/htonl imports in the blob.
        auto* port=reinterpret_cast<unsigned char*>(&address.sin_port);port[0]=9046>>8;port[1]=9046&255;
        auto* ip=reinterpret_cast<unsigned char*>(&address.sin_addr);ip[0]=127;ip[3]=1;
        if(!connect_socket(reinterpret_cast<sockaddr*>(&address),sizeof address,deadline))return false;
        tx[0]='@';tx[1]=VOICE_RELAY_VERSION;
        std::memcpy(tx+2,key,sizeof key);tx_len=sizeof key+2;
        char ack[2]{};unsigned have=0;
        while(!stop.load()&&now_ms()<deadline&&(have<2||tx_len)){
            if(!flush())return false;
            auto n=fn<Recv>(RelayRecv)(fd,ack+have,2-have,MSG_DONTWAIT);
            if(n>0)have+=unsigned(n);
            else if(!n)return false;
            else if(error()!=EAGAIN&&error()!=EWOULDBLOCK&&error()!=EINTR)return false;
            if(have<2){pollfd p{fd,short(POLLIN|(tx_len?POLLOUT:0)),0};fn<Poll>(RelayPoll)(&p,1,20);}
        }
        if(have!=2||stop.load())return false;
        if(ack[0]!='O'||ack[1]!='K'){protocol_refused=true;return false;}
        note("RELAY connected");return report();
    }
    void run(){
        note("RELAY thread start");last_log=now_ms();
        while(!stop.load()){
            if(fd<0){
                // Protocol rejection is terminal for this injected worker.
                // A newer core/overlay pair can start a new worker after update.
                if(protocol_refused){usleep(20000);continue;}
                if(!connect_core()){
                    if(fd>=0)close(fd);fd=-1;tx_len=0;
                    for(unsigned i=0;i<50&&!stop.load();i++)usleep(20000);
                    continue;
                }
            }
            bool ok=read_frames()&&update_audio()&&flush();
            if(ok){
                // Exactly one playback and one capture grain per pass.
                std::int16_t playback[512],mic[256];
                if(out>=0){const bool primed=audio.primed;
                    if(!audio.render(playback))++underruns;
                    if(!primed&&audio.primed)++primes;
                    int rc=fn<Output>(AudioOutOutput)(out,playback);++grains;
                    if(rc<0){note("RELAY AudioOut output rc=0x%x",unsigned(rc));
                        // PERSONAL: the next pass opens MAIN on the same connection.
                        if(out==chat){chat_failed();close_out();ok=report()&&ok;}
                        else ok=false;}}
                if(in>=0&&(wanted&2)){int rc=fn<Input>(AudioInInput)(in,mic);
                    if(rc<0){++mic_errors;unavailable=true;mic_retry_at=now_ms()+2000;note("RELAY AudioIn read rc=0x%x",unsigned(rc));
                        close_mic();
                        wanted&=~2u;ok=report()&&ok;}
                    else{++mic_grains;ok=send_frame('M',0,mic,sizeof mic)&&ok;}}
                if(out<0&&in<0){pollfd p{fd,short(POLLIN|(tx_len?POLLOUT:0)),0};if(fn<Poll>(RelayPoll)(&p,1,20)<0&&error()!=EINTR)ok=false;}
            }
            if(now_ms()-last_log>=5000){
                note("RELAY grains=%llu underruns=%llu primes=%llu queue=%u ratio_q16=%u mic=%llu errors=%llu",
                    (unsigned long long)grains,(unsigned long long)underruns,(unsigned long long)primes,audio.count,audio.ratio(),
                    (unsigned long long)mic_grains,(unsigned long long)mic_errors);
                std::uint8_t telemetry[12];
                const std::uint32_t values[]={std::uint32_t(underruns),std::uint32_t(primes),audio.count};
                for(unsigned i=0;i<3;i++)for(unsigned b=0;b<4;b++)telemetry[4*i+b]=std::uint8_t(values[i]>>(8*b));
                ok=send_frame('T',0,telemetry,sizeof telemetry)&&ok;
                hook_diag::report(note); // relay thread only; hooks never log diagnostics
                grains=underruns=primes=mic_grains=mic_errors=0;last_log=now_ms();
            }
            if(!ok){close_audio();close(fd);fd=-1;reset_link();note("RELAY disconnected");
                for(unsigned i=0;i<50&&!stop.load();i++)usleep(20000);}
        }
        close_audio();
        if(fd>=0)close(fd);fd=-1;done.store(true,std::memory_order_release);
    }
    static void* entry(void* context){static_cast<RelayWorker*>(context)->run();return nullptr;}
    void start(){
        if(started)return; // A timed-out worker still owns this static context.
        for(unsigned i=AudioOutInit;i<FunctionCount;i++)if(i!=UserGetForegroundUser&&i!=AudioOutGetPortState&&!request.functions[i]){
            note("RELAY thread skipped missing %s",symbols[i]);return;}
        int rc=fn<int(*)(pthread_t*,const pthread_attr_t*,void*(*)(void*),void*)>(RelayThreadCreate)(&thread,nullptr,entry,this);
        started=rc==0;note("RELAY thread create rc=%d",rc);
    }
    bool finish(){
        if(!started)return true;
        stop.store(true);
        for(unsigned i=0;i<100&&!done.load(std::memory_order_acquire);i++)usleep(20000);
        if(done.load(std::memory_order_acquire)){
            const int rc=fn<int(*)(pthread_t,void**)>(RelayThreadJoin)(thread,nullptr);
            note("RELAY thread join rc=%d",rc);if(rc==0)started=false;return rc==0;
        }
        note("RELAY thread stop timed out; static context retained until ShellUI restart");
        return false;
    }
};
static RelayWorker relay_worker;
