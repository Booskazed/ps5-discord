// Preview real authored help when present; isolated host checkouts use test prose.
#if !__has_include("../../src/settings_help.h")
#endif
// SPDX-License-Identifier: AGPL-3.0-or-later
// The overlay's layout on a PC: runs the Discord UI (discord_app.inc) through a recording
// Builder for each scenario and writes every widget, back to front, to <dir>/<scenario>.txt.
// overlay/tools/preview.py draws them with the real art and font:
//   build/preview <dir> && python3 tools/preview.py <dir>
#include "../src/app/overlay_ui.hpp"
#include "../src/app/overlay_buttons.hpp"
#ifdef OVERLAY_APP_LAB
#include <cstdint>
#include <sys/stat.h>
static char lab_host_dir[160]="build/lab-preview-out/lab";
static std::uint64_t lab_host_ms=100000;
#define PILL_LAB_HOST
#define PILL_LAB_DIR lab_host_dir
#define PILL_LAB_LOG "build/lab-preview-worker.log"
#define PILL_LAB_NOW_MS() lab_host_ms
#include "../src/app/pill_lab.inc"
#else
#include "../src/app/discord_app.inc"
#endif
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sys/stat.h>

namespace {
struct Widget {
    char kind='p';
    bool visible=true;
    oui::Rect r{};
    char path[200]="", text[700]="";
    oui::Color tint{1,1,1,1}, ink{1,1,1,1};
    float size=20;int weight=0,align=0,valign=0;
};
Widget widgets[256];
int used=0;

void* add(char kind,const oui::Rect* r,const char* s){
    if(used>=256)return nullptr;
    Widget& w=widgets[used++];
    w.kind=kind;w.r=*r;
    std::snprintf(kind=='i'?w.path:w.text,kind=='i'?200:700,"%s",s?s:"");
    return &w;
}
void* add_panel(void*,const oui::Rect* r,const oui::Color* c){
    auto* w=static_cast<Widget*>(add('p',r,nullptr));if(w)w->tint=*c;return w;}
void* add_label(void*,void*,const oui::Rect* r,const char* t){return add('l',r,t);}
void* add_image(void*,const oui::Rect* r,const char* p){return add('i',r,p);}
bool set_text(void*,void* w,const char* t){std::snprintf(static_cast<Widget*>(w)->text,700,"%s",t);return true;}
bool set_visible(void*,void* w,bool on){if(w)static_cast<Widget*>(w)->visible=on;return true;}
bool set_color(void*,void* w,const oui::Color* c){static_cast<Widget*>(w)->tint=*c;return true;}
bool set_image(void*,void* w,const char* p){std::snprintf(static_cast<Widget*>(w)->path,200,"%s",p);return true;}
bool set_tint(void*,void* w,const oui::Color* c){static_cast<Widget*>(w)->tint=*c;return true;}
bool set_style(void*,void* w,float size,int weight,const oui::Color* c,int align){
    Widget* x=static_cast<Widget*>(w);x->size=size;x->weight=weight;x->ink=*c;x->align=align;return true;}
bool set_rect(void*,void* w,const oui::Rect* r){static_cast<Widget*>(w)->r=*r;return true;}
bool set_capture(void*,bool){return true;}
bool send(void*,const char*){return true;}
bool send_text(void*,const char*,const char*){return true;}
bool set_hold(void*,int){return true;}
bool set_valign(void*,void* w,int v){if(w)static_cast<Widget*>(w)->valign=v;return true;}
std::uint32_t fake_held=0;
std::uint64_t fake_now=100000;
std::uint32_t configured_mask=0x100;
bool recorder_active=false;
bool set_open(void*,int mode,std::uint32_t combo){configured_mask=oui::open_buttons(mode,combo);return true;}
bool set_recording(void*,bool on){recorder_active=on;return true;}
std::uint32_t held_buttons(void*){return fake_held;}
std::uint64_t clock_ms(void*){return fake_now;}
float sw(void*){return 1920;}
float sh(void*){return 1080;}
const oui::Builder::Vt vt{add_panel,add_label,set_text,set_visible,set_color,sw,sh,set_capture,send,
                          add_image,set_image,set_tint,set_style,set_rect,set_hold,send_text,nullptr,set_valign,set_open,set_recording,held_buttons,clock_ms};

bool dump(const char* dir,const char* name){
    char path[300];
    const int n=std::snprintf(path,sizeof path,"%s/%s.txt",dir,name);
    if(n<0||std::size_t(n)>=sizeof path){std::fprintf(stderr,"preview: path too long for %s\n",name);return false;}
    FILE* f=std::fopen(path,"w");
    if(!f){std::fprintf(stderr,"preview: cannot open %s\n",path);return false;}
    bool ok=true;
    for(int i=0;ok&&i<used;i++){
        const Widget& w=widgets[i];
        if(!w.visible)continue;
        char escaped[1400];unsigned len=0;
        for(const char* p=w.text;*p&&len+2<sizeof escaped;++p){
            if(*p=='\n'){escaped[len++]='\\';escaped[len++]='n';}else escaped[len++]=*p;
        }
        escaped[len]=0;
        if(std::fprintf(f,"%c\t%.1f\t%.1f\t%.1f\t%.1f\t%s\t%.3f,%.3f,%.3f,%.3f\t%.1f\t%d\t%.3f,%.3f,%.3f,%.3f\t%d\t%s\t%d\n",
            w.kind,w.r.x,w.r.y,w.r.w,w.r.h,w.path,w.tint.r,w.tint.g,w.tint.b,w.tint.a,w.size,w.weight,
            w.ink.r,w.ink.g,w.ink.b,w.ink.a,w.align,escaped,w.valign)<0)ok=false;}
    if(std::ferror(f))ok=false;
    if(std::fclose(f)!=0)ok=false;
    if(!ok)std::fprintf(stderr,"preview: write/close failed for %s\n",path);
    return ok;
}

#ifndef OVERLAY_APP_LAB
char kSet[64]="0.5.5.1.0.3.1.1.1.0.0.1.1";
#endif
}

#ifndef PILL_LAB_TEST
int main(int argc,char** argv){
    const char* dir=argc>1?argv[1]:".";
#ifndef OVERLAY_APP_LAB
    // In a theme: build/preview <dir> <id>, with its art from overlay-paint-test in <dir>/art.
    if(argc>2)std::snprintf(kSet,sizeof kSet,"0.5.5.1.0.3.1.1.1.0.0.1.1.10.0.0.0.0.0.0.%s",argv[2]);
#endif
#ifdef OVERLAY_APP_LAB
    const int dn=std::snprintf(lab_host_dir,sizeof lab_host_dir,"%s/lab",dir);
    if(dn<0||std::size_t(dn)>=sizeof lab_host_dir)return 1;
    (void)mkdir(dir,0700);(void)mkdir(lab_host_dir,0700);
#else
    (void)mkdir(dir,0700);
#endif
    using namespace oui::app;
    oui::Builder b{&vt,nullptr};
    reset();used=0;
    if(!build(b))return 1;
#ifdef OVERLAY_APP_LAB
    // These snapshots exercise the actual app, not a second layout implementation.
    auto snapshot=[&](const char* name){
        lab_host_ms+=200;on_tick(1,b);on_tick(2,b);on_tick(3,b);
        lab_host_ms+=200;on_tick(4,b);
        while(pump_io()){on_tick(5,b);}
        // The app retires its previous PNG after swapping. Preserve each snapshot's art.
        auto* image=static_cast<Widget*>(background);
        char archived[200];
        const int an=std::snprintf(archived,sizeof archived,"%s/%s-pill.png",dir,name);
        if(an<0||std::size_t(an)>=sizeof archived)return false;
        FILE* src=std::fopen(image->path,"rb");FILE* dst=std::fopen(archived,"wb");
        if(!src||!dst){if(src)std::fclose(src);if(dst)std::fclose(dst);return false;}
        unsigned char buf[4096];std::size_t n=0;bool ok=true;
        while((n=std::fread(buf,1,sizeof buf,src))>0)if(std::fwrite(buf,1,n,dst)!=n){ok=false;break;}
        ok=ok&&!std::ferror(src);std::fclose(src);if(std::fclose(dst)!=0)ok=false;
        if(!ok)return false;
        char prior[200];std::snprintf(prior,sizeof prior,"%s",image->path);
        std::snprintf(image->path,sizeof image->path,"%s",archived);
        const bool dumped=dump(dir,name);
        std::snprintf(image->path,sizeof image->path,"%s",prior);return dumped;
    };
    pill_lab::preset(0);render(b);if(!snapshot("lab-original-editor"))return 1;
    on_pad(kSquare,0,0,b);if(!snapshot("lab-original-alone"))return 1;
    on_pad(kTriangle,0,0,b);if(!snapshot("lab-notch-alone"))return 1;
    on_pad(kSquare,0,0,b);if(!snapshot("lab-notch-editor"))return 1;
    for(int c=0;c<4;c++){
        pill_lab::preset(1);pill_lab::set(pill_lab::Corner,float(c));render(b);
        char name[40];std::snprintf(name,sizeof name,"lab-notch-corner-%d",c);
        if(!snapshot(name))return 1;
    }
    for(int c=0;c<4;c++){
        pill_lab::preset(2);pill_lab::set(pill_lab::Corner,float(c));editor_visible=false;render(b);
        char name[40];std::snprintf(name,sizeof name,"lab-tuned-corner-%d",c);
        if(!snapshot(name))return 1;
    }
    editor_visible=true;
    pill_lab::preset(0);pill_lab::set(pill_lab::LongTime,1);pill_lab::set(pill_lab::Viewers,128);
    pill_lab::set(pill_lab::Muted,1);render(b);if(!snapshot("lab-long-muted"))return 1;
#else
    using oui::app::open; // disambiguate from POSIX ::open brought in by <fcntl.h>
    char line[1024];
    auto feed=[&](const char* people,const char* live="",const char* set=kSet,char me='o',int viewers=3,int glance=1){
        std::snprintf(line,sizeof line,"3|c|%c|%d|%s|%d|Raid Night|42:10|720p \xc2\xb7 30 fps|%s|2~68:A5~68:A5^AirPods Pro;00:1B^Buds|%s",
            me,glance,live,live[0]?viewers:0,set,people);
        std::strcat(line,"|4660.22136;in:0:0.0.0~Automatic (TV / Controller),1.0.0~TV / Controller,3.0.0~AirPods Pro,4.4660.22136~USB microphone;out:0:0.0.0~Automatic (Headphone Zone x ddHiFi DAC),1.0.0~TV / Controller,3.0.0~AirPods Pro,4.4660.22136~USB headset");
        on_text(line,b);};
    bool dump_ok=true;
    const int id=argc>2?std::atoi(argv[2]):0; // also where a scene has no settings
    auto snap=[&](const char* name){wear_theme(b,id);if(!dump(dir,name))dump_ok=false;};
    auto settle=[&]{for(int i=0;i<kSlide;i++)on_tick(frame_now+1,b);};
    const char* four="11~11_ab~Mira~t,12~~Theo~-,13~13_cd~Ana~m,14~~Kenji~d";

    feed("11~11_ab~Mira~t,12~~Kenji~t");snap("card-two");
    const char* styles[]={"full","compact","avatar-only"};
    for(int style=0;style<3;style++)for(int opacity=0;opacity<=4;opacity+=4){
        char settings[80],name[40];
        std::snprintf(settings,sizeof settings,"0.5.5.2.0.3.1.1.1.0.0.1.1.10.0.0.%d.%d",style,opacity);
        std::snprintf(name,sizeof name,"card-%s-%s",styles[style],opacity?"none":"100");
        feed(four,"",settings);snap(name);
    }
    feed(four,"18:42");for(int i=0;i<=kLiveGrow;i++)on_tick(frame_now+1,b); // the notch is open in the next ones
    for(int place=4;place<8;place++)for(int style=0;style<3;style++){
        char settings[80],name[40];
        std::snprintf(settings,sizeof settings,"0.5.5.2.0.3.1.1.1.0.0.1.%d.10.0.0.%d.0",place,style);
        std::snprintf(name,sizeof name,"card-place-%d-%s",place,styles[style]);
        feed(four,"18:42",settings);snap(name);
    }
    feed("11~11_ab~Mira~t","18:42");snap("card-live");
    const char* two="11~11_ab~Mira~t,12~~Kenji~t";
    // The live badge at both places: growing, open, shrinking and the bar that stays; alone and with a card there.
    for(int place=0;place<2;place++){
        char settings[80],name[40];
        std::snprintf(settings,sizeof settings,"0.5.5.2.0.3.1.1.1.0.0.%d.%d",place,6+place);
        const int frames[]={6,kLiveGrow,kLiveHold+6,kLiveHold+kLiveGrow};const char* phase[]={"growing","notch","shrinking","bar"};
        feed("","",settings);feed("","0:01",settings);
        for(int i=0;i<4;i++){
            while(frame_now<live_from+std::uint64_t(frames[i]))on_tick(frame_now+1,b);
            std::snprintf(name,sizeof name,"live-%s-%s",place?"bottom":"top",phase[i]);snap(name);
        }
        feed(two,"12:34",settings);std::snprintf(name,sizeof name,"live-%s-card",place?"bottom":"top");snap(name);
    }
    feed("");on_gesture(oui::Gesture::Chord,b);snap("call-empty");on_gesture(oui::Gesture::Chord,b);
    feed("11~11_ab~Mira~t");on_gesture(oui::Gesture::Chord,b);snap("call-one");on_gesture(oui::Gesture::Chord,b);
    feed(four);on_gesture(oui::Gesture::Chord,b);snap("call-four");
    feed(four,"12:34",kSet,'m');snap("call-four-muted");
    {
        on_text("3|c|o|1||0|Ember Run|18:42|720p · 30 fps||0~~|12~~Zavi~t,13~~Pimra~m,14~~Fennix~-",b);
        const char* first="U\t11\t\tNilo\t-\t100\t0\t1\nU\t12\t\tZavi\t-\t100\t0\t0\n"
                          "U\t13\t\tPimra\tm\t80\t1\t0\nU\t14\t\tFennix\t-\t130\t0\t0\n";
        char people[1024];
        std::snprintf(people,sizeof people,"H\t-\t\t\t\t\t12\t\t0\nC\t4\t555\t123\n%s",first);
        on_chat(people,b);
        for(int i=0;i<3;i++)on_pad(kUp,0,0,b);
        snap("call-person-focused");
        on_pad(kCross,0,0,b);snap("call-person-volume");
        on_pad(kCircle,0,0,b);
        on_text("3|c|o|1||0|Ember Run|18:42|720p · 30 fps||0~~|18~~Vexa~t,17~~Orryn~m",b);
        std::snprintf(people,sizeof people,"H\t-\t\t\t\t\t12\t\t0\nC\t9\t555\t123\n%s"
            "U\t15\t\tMira\t-\t100\t0\t0\nU\t16\t\tTheo\t-\t100\t0\t0\n"
            "U\t17\t\tOrryn\tm\t80\t0\t0\nU\t18\t\tVexa\t-\t150\t0\t0\nU\t19\t\tKipo\t-\t100\t1\t0\n",first);
        on_chat(people,b);
        for(int i=0;i<6;i++)on_pad(kDown,0,0,b);
        on_pad(kCross,0,0,b);person_top=6;render(b);snap("call-person-scrolled");
        // Rooms e–i, tmp/mockups/overlay-people-rooms.html.
        auto live_rooms=[&](bool ended){
            std::snprintf(people,sizeof people,"H\t-\t\t\t\t\t12\t\t0\nC\t4\t555\t123\tCinder Circuit\tEmber Run\n%sL\t0\t%d\tc\n"
                "R\t10\t555\t4\tCinder Circuit\tEmber Run\tYou, Zavi, Pimra\n%s"
                "R\t\t22\t2\tGroup call\tMidnight Crew\tVexa, Orryn\n"
                "R\t12\t23\t7\tLumen Yard\tAfter Hours\tNemi, Lox, Kipo\n"
                "R\t13\t24\t2\tNight Shift\tRaid Night\tMira, Theo\n"
                "R\t14\t25\t1\tCo-op Club\tLobby\tKenji\nR\t15\t26\t1\tLab\tVoice\tNova\n",
                first,ended?6:7,ended?"":"R\t11\t21\t3\tDrift Club\tMoonwell\tSovi, Tallow, Ryn\n");
            on_chat(people,b);
        };
        // Names the console's font lacks: 0.png ... 9.png in the output folder, from
        // text-picture-test <folder> overlay/tests/preview_names.txt (missing ones stay empty).
        {
            const auto name_scene=[&](const char* settings){
                std::snprintf(line,sizeof line,"3|c|o|1||0|\x1f""0|1:18:42|720p · 30 fps|%s|0~~|12~~\x1f""1~t,13~~\x1f""2~t,14~~\x1f""9~t",settings);
                on_text(line,b);
                std::snprintf(people,sizeof people,"H\t-\t\t\t\t\t12\t\t0\nC\t6\t555\t123\tCinder Circuit\t\x1f""5\n%s"
                    "U\t12\t\t\x1f""3\t-\t100\t0\t0\nU\t13\t\t\x1f""4\tm\t80\t1\t0\nU\t14\t\tFennix\t-\t130\t0\t0\nU\t15\t\t\x1f""3\t-\t100\t0\t0\nU\t16\t\t\x1f""4\t-\t100\t0\t0\n"
                    "L\t0\t4\tc\t3\nR\t10\t555\t6\t\x1f""6\t\x1f""5\tYou, \x1f""7\nR\t11\t21\t3\tDrift Club\t\x1f""8\t\x1f""7\n"
                    "R\t12\t23\t2\t\x1f""6\tAfter Hours\tNemi, Lox\nR\t12\t24\t0\t\x1f""6\t\x1f""8\t\n","U\t11\t\tNilo\t-\t100\t0\t1\n");
                on_chat(people,b);render(b);
            };
            on_gesture(oui::Gesture::Chord,b);
            for(int style=0;style<2;style++)for(int opacity=0;opacity<=4;opacity+=4){
                char settings[80],name[40];
                std::snprintf(settings,sizeof settings,"0.5.5.2.0.3.1.1.1.0.0.1.1.10.0.0.%d.%d",style,opacity);
                std::snprintf(name,sizeof name,"names-card-%d-%d",style,opacity);
                name_scene(settings);snap(name);
            }
            on_gesture(oui::Gesture::Chord,b);name_scene(kSet);snap("names-call");
            on_pad(kL1,0,0,b);settle();snap("names-rooms");
            on_pad(kDown,0,0,b);on_pad(kCross,0,0,b);snap("names-switch");
            on_pad(kCircle,0,0,b);on_pad(kDown,0,0,b);on_pad(kDown,0,0,b);on_pad(kCross,0,0,b);snap("names-switch-quiet");
            on_pad(kCircle,0,0,b);on_pad(kR1,0,0,b);settle();
            on_text("3|c|o|1||0|Ember Run|18:42|720p · 30 fps||0~~|12~~Zavi~t,13~~Pimra~m,14~~Fennix~-",b);
        }
        live_rooms(false);on_pad(kL1,0,0,b);settle();snap("rooms-e-active");
        on_pad(kCross,0,0,b);snap("rooms-f-switch");
        auto question=[&](const char* room,const char* from,const char* to,const char* picture){
            std::snprintf(people,sizeof people,"3|c|o|1||0|%s|18:42|720p|||",room);
            on_text(people,b);
            std::snprintf(people,sizeof people,"H\t-\t\t\t\t\t12\t\t0\nC\t0\t555\t123\t%s\t%s\nL\t0\t1\tc\n"
                "R\t11\t21\t3\t%s\t%s\tSovi, Tallow, Ryn\n",from,room,to,room);
            on_chat(people,b);on_pad(kCross,0,0,b);snap(picture);
        };
        question("General","Kalamadan server","Starcraft's server","rooms-switch-general");
        question("Weekend tournament planning and practice room","Kalamadan competitive gaming community",
                 "Starcraft's international strategy club","rooms-switch-long");
        on_text("3|c|o|1||0|Ember Run|18:42|720p · 30 fps||0~~|18~~Vexa~t,17~~Orryn~m",b);
        live_rooms(false);on_pad(kCross,0,0,b);
        on_pad(kDown,0,0,b);on_pad(kCross,0,0,b);snap("rooms-h-joining");
        rooms.join_until=0;live_rooms(true);snap("rooms-i-ended"); // the join gave up first
        on_pad(kCross,0,0,b);
        on_chat("H\t-\t\t\t\t\t12\t\t0\nL\t0\t0\t-\n",b);
        on_pad(kR1,0,0,b);settle();on_pad(kL1,0,0,b);settle();snap("rooms-g-empty");
        on_pad(kR1,0,0,b);settle();

        // Rooms a–d, tmp/mockups/rooms-sections.png. Each feed carries eight rows.
        const char* crew="R\t\t22\t2\tGroup call\tMidnight Crew\tVexa, Orryn\n";
        const char* quiet="R\t10\t31\t0\tCinder Circuit\tLantern Loft\t\n"
                          "R\t10\t32\t0\tCinder Circuit\tWarmup\t\n"
                          "R\t11\t33\t0\tDrift Club\tMoonwell\t\n"
                          "R\t11\t34\t0\tDrift Club\tSun Deck\t\n";
        const char* later="R\t41\t81\t0\tMosslight\tNorth Pier\t\n"
                          "R\t41\t82\t0\tMosslight\tTide Pool\t\n"
                          "R\t42\t83\t0\tNimbus Arcade\tDoubles\t\n"
                          "R\t42\t84\t0\tNimbus Arcade\tFree Play\t\n";
        auto sections=[&](const char* header,const char* rows,int tail){
            std::snprintf(people,sizeof people,"H\t-\t\t\t\t\t12\t\t0\n%s%s",header,rows);
            for(int i=0;i<tail;i++){
                const auto n=std::strlen(people);
                std::snprintf(people+n,sizeof people-n,"R\t50\t9%d\t0\tVale\tVoice %d\t\n",i,i);
            }
            on_chat(people,b);
        };
        char mixed[512];
        std::snprintf(mixed,sizeof mixed,"C\t4\t555\t123\n%sL\t0\t128\tc\t2\n"
                      "R\t10\t555\t4\tCinder Circuit\tEmber Run\tYou, Zavi, Pimra\n%s",first,crew);
        sections(mixed,quiet,2);on_pad(kL1,0,0,b);settle();snap("rooms-a-mixed");
        load_rooms(64,3,b,3);sections("C\t0\t555\t123\nL\t64\t128\tc\t2\n",later,4);snap("rooms-b-other");
        on_pad(kR1,0,0,b);settle();on_text("3|-|o|0||0||||||",b);
        sections("L\t0\t126\t-\t0\n",quiet,4);on_pad(kL1,0,0,b);settle();snap("rooms-c-no-live");
        std::snprintf(mixed,sizeof mixed,"L\t0\t127\t-\t1\n%s",crew);
        sections(mixed,quiet,3);on_pad(kCross,0,0,b);snap("rooms-d-joining");
        rooms.join_until=0;on_pad(kR1,0,0,b);settle();
        on_chat("H\t-\t\t\t\t\t0\t\t0\n",b);
    }
    feed(four);
    on_pad(kOptionsButton,0,0,b);snap("settings-voice");
    {
        const State saved=st;
        st.audio[0].selected=st.audio[1].selected=1;render(b);snap("settings-voice-tv");
        tab=1;st.set[0]=2;render(b);snap("settings-golive-1080p");
        tab=2;st.set[kOpenCombo]=kL3|kR3;st.set[kCardCorner]=st.set[kBadgePlace]=3;
        render(b);snap("settings-overlay-combo");
        row=4;expanded=true;option=6;render(b);snap("settings-card-position");expanded=false;row=0;
        st=saved;tab=0;render(b);
    }
    on_pad(kTriangle,0,0,b);snap("settings-help-microphone");on_pad(kCircle,0,0,b);
    row=3;on_pad(kTriangle,0,0,b);snap("settings-help-chat-audio");on_pad(kCircle,0,0,b);
    row=4;on_pad(kCross,0,0,b);snap("settings-voice-input");on_pad(kCircle,0,0,b);
    row=5;on_pad(kCross,0,0,b);snap("settings-voice-output");on_pad(kCircle,0,0,b);
    on_pad(kR1,0,0,b);snap("settings-golive");
    on_pad(kTriangle,0,0,b);snap("settings-help-stream");on_pad(kCircle,0,0,b);
    on_pad(kCross,0,0,b);snap("settings-golive-open");
    on_pad(kDown,0,0,b);snap("settings-golive-nitro");on_pad(kCircle,0,0,b);
    on_pad(kR1,0,0,b);snap("settings-overlay");
    on_pad(kTriangle,0,0,b);snap("settings-help-overlay-button");on_pad(kCircle,0,0,b);
    row=4;on_pad(kCross,0,0,b);snap("settings-card-open");on_pad(kCircle,0,0,b);
    on_pad(kR1,0,0,b);snap("settings-alerts");
    row=3;on_pad(kCross,0,0,b);snap("settings-alerts-open");on_pad(kCircle,0,0,b);
    on_pad(kR1,0,0,b);snap("settings-headset");
    on_pad(kCross,0,0,b);snap("settings-headset-open");on_pad(kCircle,0,0,b);
    std::snprintf(line,sizeof line,"3|c|o|1||0|Raid Night|42:10|720p|%s|0~~|%s",kSet,four);on_text(line,b);
    snap("settings-headset-off");
    on_pad(kL1,0,0,b);on_pad(kL1,0,0,b);
    row=1;render(b);on_pad(kTriangle,0,0,b);snap("settings-help-record-combo");on_pad(kCircle,0,0,b);
    // Recorder preview: release the selection press, then show a held combo.
    fake_held=0x80;on_pad(0x80,0,0,b);snap("settings-record-buttons");
    fake_held=0;on_tick(frame_now+1,b);
    fake_held=0x840;fake_now=100100;on_tick(frame_now+1,b);snap("settings-record-held");
    fake_held=0x40;fake_now=100200;on_tick(frame_now+1,b);
    fake_now=102200;on_tick(frame_now+1,b);snap("settings-record-cancelled");
    fake_held=0;on_tick(frame_now+1,b);
    // The tabs, Chat and Mentions fixtures (shared with keyboard snapshots).
    const char* mentions="N\t901\t555\tNight Shift \xc2\xb7 #raid-night\t14_ef\tKenji\t2m\tyou coming?\n"
        "N\t902\t556\tDirect message\t\tTheo\t14m\tcan you stream it later?\n"
        "N\t903\t557\tSpeedrun Lab \xc2\xb7 #routes\t11_ab\tSam\t1h\tcheck this skip, it saves a whole lot of time on the second floor\n"
        "N\t904\t558\tCo-op Club \xc2\xb7 #general\t\tNova\t3h\tgg last night\n"
        "N\t905\t559\tCo-op Club \xc2\xb7 #general\t\tMiro\t5h\tolder one\n";
    const char* convo="M\t1\t11_ab\tMira\t6:14 PM\t0\tboss at 9, bring fire res\n"
        "M\t2\t\tTheo\t6:15 PM\t0\twho has the key?\n"
        "M\t3\t13_cd\tAna\t6:16 PM\t0\tme, omw\n"
        "M\t4\t14_ef\tKenji\t6:17 PM\t1\tyou coming?\n";
    auto chat_feed=[&](const char* head,const char* body){
        static char text[8000];std::snprintf(text,sizeof text,"%s%s",head,body);on_chat(text,b);};
    // The keyboard: seed valid Chat, navigate to Chat through input, and open via Triangle.
    feed(four);chat_feed("H\tc\t555\t#raid-night\tNight Shift\t\t0\t\n",convo);
    if(open)on_gesture(oui::Gesture::Chord,b);
    on_gesture(oui::Gesture::Chord,b);
    on_pad(kR1,0,0,b);settle();
    on_pad(kTriangle,0,0,b);
    if(!kb){std::fprintf(stderr,"preview: keyboard failed to open\n");return 1;}
    snap("kb-empty");
    for(const char* c="hey, are you coming to the raid? 8pm";*c;c++){char one[2]={*c,0};kb_type(one);}
    kb_row=2;kb_col=3;kb_x=key_center(2,3);render_kb(b);snap("kb-lower");
    on_pad(0x1000,0,0,b);snap("kb-upper");
    on_pad(0x1000,0,0,b);snap("kb-caps");on_pad(0x1000,0,0,b);
    kb_page=1;kb_row=3;kb_col=9;kb_x=key_center(3,9);render_kb(b);snap("kb-symbols");kb_page=0;
    kb_type("\xe2\x82\xac");on_pad(0x400,0,0,b);on_pad(0x400,0,0,b);
    kb_row=4;kb_col=2;kb_x=key_center(4,2);render_kb(b);snap("kb-space");
    kb_col=6;render_kb(b);snap("kb-send");
    kb_len=kb_chars=kb_caret=0;kb_text[0]=0;
    for(int i=0;i<150;i++){const char* w="wide words Mmm and narrow illi ";char one[2]={w[i%31],0};kb_type(one);}
    for(int i=0;i<60;i++)kb_move_caret(-1);
    render_kb(b);snap("kb-long");
    kb_len=kb_chars=kb_caret=0;kb_text[0]=0;kb_clear_draft_slot("555");
    // The tabs, Chat and Mentions.
    feed(four);if(open)on_gesture(oui::Gesture::Chord,b);
    chat_feed("H\tc\t555\t#raid-night\tNight Shift\t\t2\t\n",convo);
    on_gesture(oui::Gesture::Chord,b);snap("call-four-badge");
    on_pad(kR1,0,0,b);settle();snap("chat-mention");
    on_pad(kTriangle,0,0,b);snap("chat-kb");on_pad(kCircle,0,0,b);
    chat_feed("H\td\t777\tTheo\tDirect message\t14_ef\t2\t\n","M\t1\t\tTheo\t6:15 PM\t0\tlong message with plenty of words that goes on and on past the end of the line\n");
    snap("chat-dm");
    chat_feed("H\tc\t555\t#raid-night\tNight Shift\t\t2\t\n","");snap("chat-empty");
    chat_feed("H\t-\t\t\t\t\t0\t\n","");snap("chat-none");
    {static char many[4000];many[0]=0;
     for(int i=1;i<=9;i++){char one[200];std::snprintf(one,sizeof one,"M\t%d\t1%d_ab\tPerson %d\t6:%02d PM\t%d\tmessage number %d\n",i,i,i,10+i,i==3,i);std::strcat(many,one);}
     chat_feed("H\tc\t555\t#raid-night\tNight Shift\t\t0\t\n",many);}
    for(int i=0;i<5;i++)on_pad(kUp,0,0,b);snap("chat-scrolled");
    snap("r20-18-history-selected");
    for(int i=0;i<30;i++)on_pad(kUp,0,0,b);snap("r20-18-oldest-selected");
    on_pad(kR2,0,0,b);snap("r20-18-latest-selected");
    on_pad(kUp,0,0,b);snap("r20-18-selection-within-page");
    chat_feed("H\tc\t555\t#raid-night\tNight Shift\t\t0\t\n","");
    chat_feed("H\tc\t555\t#raid-night\tNight Shift\t\t3\t\n",mentions);
    on_pad(kR1,0,0,b);settle();snap("mentions");
    on_pad(0x8,0,0,b);snap("mentions-second");
    on_pad(0x8,0,0,b);on_pad(0x8,0,0,b);on_pad(0x8,0,0,b);snap("mentions-scrolled");
    chat_feed("H\tc\t555\t#raid-night\tNight Shift\t\t0\t\n","");snap("mentions-empty");
    chat_feed("H\tc\t555\t#raid-night\tNight Shift\t\t0\t\n",mentions);
    // R20-16: full mention reader states, including wrapping and final scroll position.
    static char reader_feed[10000];
    std::snprintf(reader_feed,sizeof reader_feed,"H\tc\t555\t#raid-night\tNight Shift\t\t0\t\n%sB\t901\t",mentions);
    for(int i=0;i<30;i++)std::strcat(reader_feed,"Bring fire resistance for the second phase. Wait for everyone near the gate before starting. ");
    on_chat(reader_feed,b);men_sel=men_top=0;
    on_pad(kCross,0,0,b);settle();snap("r20-16-reader-start");
    on_pad(kDown,0,0,b);on_pad(kDown,0,0,b);snap("r20-16-reader-scrolled");
    for(int i=0;i<200;i++)on_pad(kDown,0,0,b);snap("r20-16-reader-end");
    on_pad(kCircle,0,0,b);snap("r20-16-reader-collapsed");
    std::snprintf(reader_feed,sizeof reader_feed,"H\tc\t555\t#raid-night\tNight Shift\t\t0\t\n%sB\t901\tMeet by the gate.\n",mentions);
    on_chat(reader_feed,b);on_pad(kCross,0,0,b);snap("r20-16-reader-short");on_pad(kCircle,0,0,b);
    chat_feed("H\tc\t999\t#previous\tNight Shift\t\t0\t\n",mentions);
    on_pad(kCross,0,0,b);snap("r20-16-reader-loading");
    on_pad(kTriangle,0,0,b);settle();snap("chat-loading");
    chat_feed("H\tc\t556\t#gta-online\tRockstar Games\t\t0\t2\t1\n",convo);snap("chat-other");
    // R20-17: source-backed picker loading, server/DM rows, later page, empty, pinned target.
    on_pad(kSquare,0,0,b);snap("r20-17-picker-loading");
    chat_feed("H\tc\t556\t#gta-online\tRockstar Games\t\t0\t\n",
        "P\t0\t7\t1\nT\t555\t#raid-night\tNight Shift\t0\nT\t556\t#general\tNight Shift\t0\nT\t557\t#announcements\tRead only - Night Shift\t1\nT\t777\tTheo\tDirect message\t0\n");
    snap("r20-17-picker-channels");
    on_pad(kDown,0,0,b);on_pad(kDown,0,0,b);snap("r20-17-picker-read-only");
    on_pad(kDown,0,0,b);snap("r20-17-picker-dm-selected");
    on_pad(kRight,0,0,b);snap("r20-17-picker-page-loading");
    chat_feed("H\tc\t556\t#gta-online\tRockstar Games\t\t0\t\n",
        "P\t4\t7\t2\nT\t778\tRaid group\tDirect message\t0\nT\t779\t#general\tCo-op Club\t0\nT\t780\tMira\tDirect message\t0\n");
    snap("r20-17-picker-page-two");
    on_pad(kCross,0,0,b);snap("r20-17-target-loading");
    chat_feed("H\td\t778\tRaid group\tDirect message\t\t0\t\n",convo);snap("r20-17-target-pinned");
    on_pad(kSquare,0,0,b);
    chat_feed("H\td\t778\tRaid group\tDirect message\t\t0\t\n","P\t0\t0\t3\n");snap("r20-17-picker-empty");
    on_pad(kCircle,0,0,b);snap("r20-17-picker-cancelled");
    // Review: Automatic is reachable even from an empty or failed picker.
    on_pad(kSquare,0,0,b);snap("review-picker-auto-loading");
    on_pad(kTriangle,0,0,b);snap("review-auto-command-pending");
    chat_feed("H\td\t778\tRaid group\tDirect message\t\t0\t\t1\t\t700\n",convo);
    snap("review-auto-history-loading");
    chat_feed("H\tc\t700\tVoice chat\tNight Shift\t\t0\t\t1\t\t700\n",convo);
    snap("review-auto-voice-chat");
    feed(four);on_pad(kSquare,0,0,b);on_tick(picker_retry_at,b);snap("review-picker-retrying");
    on_tick(picker_deadline,b);snap("review-picker-timeout");
    on_pad(kCross,0,0,b);snap("review-picker-manual-retry");
    chat_feed("H\tc\t700\tVoice chat\tNight Shift\t\t0\t\t1\n",
        "A\t1\nP\t0\t7\t4\nT\t555\t#raid-night\tNight Shift\t0\n");
    snap("review-picker-recovered");
    on_pad(kRight,0,0,b);snap("review-picker-account-pending");
    chat_feed("H\t-\t\t\t\t\t0\t\n","A\t2\n");snap("review-account-reset");
    feed(four);on_pad(kSquare,0,0,b);on_pad(kTriangle,0,0,b);on_tick(picker_deadline,b);
    snap("review-auto-command-timeout");
    // An optional B omitted for budget must show a clean fallback, not endless loading.
    feed(four);chat_feed("H\tc\t700\tVoice chat\tNight Shift\t\t0\t\t1\n",mentions);
    set_page(2,b);settle();on_pad(kCross,0,0,b);on_tick(reader_deadline,b);
    snap("review-reader-unavailable");
    on_pad(kL1,0,0,b);settle();snap("review-reader-tab-exit");
    on_text("3|x|o|0||0||||||",b);snap("review-core-stopped");
    // R2 review: neutral automatic loading header, request title, and account isolation.
    feed(four);if(!open)on_gesture(oui::Gesture::Chord,b);set_page(1,b);settle();
    chat_feed("H\t-\t\t\t\t\t0\t\t10\t\t700\n","A\t10\n");snap("r2-loading-neutral");
    on_pad(kSquare,0,0,b);
    chat_feed("H\tc\t555\t#general\tServer\t\t0\t\t10\n",
        "A\t10\nP\t0\t1\t40\nT\t20\tAlice\tDirect message\t0\n");
    on_pad(kCross,0,0,b);snap("r2-loading-explicit-dm");
    chat_feed("H\t-\t\t\t\t\t0\t\t11\t\t800\n","A\t11\n");snap("r2-loading-new-account");
    // Retry state survives an unrelated live message and remains actionable.
    feed(four);on_pad(kSquare,0,0,b);on_tick(picker_deadline,b);snap("r2-picker-first-timeout");
    chat_feed("H\tc\t800\t#general\tServer\t\t0\t\t11\n",
        "A\t11\nM\t1\t\tMira\tNow\t0\tNew message\n");snap("r2-picker-error-after-message");
    on_pad(kCross,0,0,b);
    chat_feed("H\tc\t800\t#general\tServer\t\t0\t\t11\n",
        "A\t11\nP\t0\t1\t41\nT\t800\t#general\tServer\t0\n");snap("r2-picker-retry-recovered");
    on_pad(kCircle,0,0,b);
    // Returning to the same channel follows latest even when old focus is still in flight.
    static char older[3000],newer[3000];older[0]=newer[0]=0;
    for(int i=1;i<=20;i++){
        char one[120];std::snprintf(one,sizeof one,"M\t%d\t\tMira\t6:14 PM\t0\tEarlier message %d\n",i,i);std::strcat(older,one);
        std::snprintf(one,sizeof one,"M\t%d\t\tMira\t6:20 PM\t0\tLatest message %d\n",100+i,i);std::strcat(newer,one);
    }
    chat_feed("H\tc\t800\t#general\tServer\t\t0\t10\t20\n",older);snap("r2-same-channel-history");
    on_pad(kSquare,0,0,b);
    static char picker_body[3400];
    std::snprintf(picker_body,sizeof picker_body,"%sA\t11\nP\t0\t1\t42\nT\t800\t#general\tServer\t0\n",older);
    chat_feed("H\tc\t800\t#general\tServer\t\t0\t10\t20\n",picker_body);
    on_pad(kCross,0,0,b);snap("r2-repick-immediate-latest");
    chat_feed("H\tc\t800\t#general\tServer\t\t0\t10\t20\n",older);snap("r2-repick-stale-focus");
    chat_feed("H\tc\t800\t#general\tServer\t\t0\t\t21\n",newer);snap("r2-repick-refetched-latest");
    chat_feed("H\tc\t800\t#general\tServer\t\t0\t10\t22\n",older);
    on_pad(kSquare,0,0,b);on_pad(kTriangle,0,0,b);snap("r2-auto-same-channel-pending");
    chat_feed("H\tc\t800\t#general\tServer\t\t0\t\t23\n",newer);snap("r2-auto-same-channel-latest");
    if(!dump_ok)return 1;
#endif
    std::printf("preview: %d widgets\n",used);
    return 0;
}

#endif // PILL_LAB_TEST
