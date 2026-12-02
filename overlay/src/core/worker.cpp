// SPDX-License-Identifier: GPL-3.0-or-later
#include "protocol.hpp"
#include "hook.hpp"
#include "../app/overlay_ui.hpp"
#include "../app/overlay_app.cpp"
#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cmath>
#include <cstdarg>
#include <fcntl.h>
#include <sys/file.h>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
using namespace overlay;
#ifndef OVERLAY_BUILD
#define OVERLAY_BUILD 0ULL
#endif
namespace {
using Object=void;using Method=void;using Update=void(*)(Object*);
using PadCall=PadData(*)(int);
using ShareCall=void(*)(void*);
using AudioOutInitCall=int(*)();
using AudioOutOpenCall=int(*)(int,int,int,unsigned int,unsigned int,unsigned int);
using AudioOutOutputCall=int(*)(int,const void*);
using AudioOutCloseCall=int(*)(int);
using AudioInOpenCall=int(*)(int,int,int,unsigned int,unsigned int,unsigned int);
using AudioInInputCall=int(*)(int,void*);
using AudioInCloseCall=int(*)(int);
using UserForegroundCall=int(*)(int*);
constexpr int kind_void=1,kind_class=0x12,kind_valuetype=0x11;
constexpr std::uint32_t bit_l3=0x4000,bit_r3=0x8000;
// Hold Options: the game takes the press first (most open their pause menu), then the
// panel opens over it: the pause for games that do not pause for the system menu.
constexpr std::uint32_t bit_options=0x100;
std::atomic<std::uint64_t> options_hold_ms{600}; // the app's setting (Builder::set_hold)
constexpr unsigned create_attempt_limit=3,create_delay_ticks=30,text_period_ticks=12;
Request request;
Hook update_hook_store,pad_hook_store,share_hook_store;
void* domain=nullptr;
void* resolved_update_entry=nullptr;
Method* find_scene=nullptr;
Method* root_getter=nullptr;
void* class_widget=nullptr,*class_panel=nullptr,*class_label=nullptr,*class_font=nullptr;
void* class_application=nullptr,*class_scene=nullptr;
Method* method_append=nullptr,*method_find=nullptr,*method_font_ctor=nullptr;
// Pictures (optional: without them the overlay has panels and text only).
void* class_image=nullptr,*class_asset=nullptr;Method* method_asset_ctor=nullptr;
Method* method_text_width=nullptr; // Label.GetTextWidth(): where the keyboard's caret goes
std::atomic<Update> original{nullptr};
std::atomic<PadCall> pad_original{nullptr};
std::atomic<ShareCall> share_original{nullptr};
std::atomic<bool> enabled{false},input_enabled{false},teardown{false};
std::atomic<std::uint64_t> updates{0},pad_polls{0};
std::atomic<unsigned> scene_attempts{0},create_attempts{0},text_updates{0},share_events{0},chords{0},double_presses{0};
std::atomic<std::uint32_t> last_buttons{0};
std::atomic<std::uint64_t> last_share_at{0};
std::atomic<int> game_found{0},root_found{0},widgets_created{0},widget_removed{0};
std::atomic<bool> chord_held{false},gesture_requested{false},options_fired{false};
std::atomic<std::uint64_t> options_since{0};
// Capture (the app's panel is open): pad_hook ORs newly pressed buttons in and keeps the
// left stick; the UI thread hands them to app::on_pad.
std::atomic<bool> capture{false};
std::atomic<std::uint32_t> pending_down{0},stick_x{0},stick_y{0};
std::atomic<unsigned> pad_logged{0};
std::uint64_t command_seq=0;                 // UI thread only
// Holding the game while the panel is open (the system menu's way): the impose status set
// and controller focus with the system. game_app is whose focus to give back.
std::atomic<bool> holding{false};
std::atomic<bool> repeat_reset{false}; // capture went on: no button counts as held from before
std::atomic<int> game_app{-1};
std::atomic<std::uint64_t> last_input_ms{0};
#ifndef OVERLAY_APP_LAB
constexpr std::uint64_t hold_idle_ms=30000;  // no button reaches us this long: give it back
#endif
// UI thread only. Pinned (1) handles like the reference: scene graph objects
// and the captured Application instance survive GC moves.
std::uint32_t app_handle=0,root_scene_handle=0,scene_handle=0,scene_root_handle=0;
bool removal_requested=false,cleanup_retry_used=false;
constexpr std::size_t text_limit=2048;      // text.bin, bytes
constexpr std::size_t chat_limit=16384;     // chat.bin, bytes
char last_text[text_limit]{};                // UI thread only
char last_chat[chat_limit]{};                // UI thread only
float ui_screen_w=1920,ui_screen_h=1080;     // UI thread only
struct WidgetSlot{std::uint32_t handle=0,asset=0;bool label=false;char path[160]{};};
// 208: the Chat and Mentions tabs add 44 widgets (the Discord UI builds 170), the redesign's shadow
// and talking ripples 8 more (197). A slot is a 172-byte record, a pinned GC handle for the widget and
// one more for a picture's asset: 208 slots are 35 KB and at most 416 handles, the same kind of cost
// as the 192 before.
constexpr std::uint32_t widget_limit=208;
WidgetSlot widget_slots[widget_limit];       // UI thread only, app-facing ids
static_assert(std::atomic<Update>::is_always_lock_free&&std::atomic<PadCall>::is_always_lock_free&&
    std::atomic<ShareCall>::is_always_lock_free&&std::atomic<std::uint64_t>::is_always_lock_free);
static_assert(sizeof(PadData)==36&&offsetof(PadData,buttons)==4&&offsetof(PadData,down)==12&&
    offsetof(PadData,lx)==20&&offsetof(PadData,ry)==32);
template<class T>T fn(Function which){return reinterpret_cast<T>(request.functions[which]);}
void note(const char* format,...){
    char p[256];if(!path(p,sizeof p,worker_dir,"worker.log"))return;
    FILE* f=std::fopen(p,"a");if(!f)return;
    std::fprintf(f,"[overlay-worker pid=%d token=%llu ms=%llu] ",getpid(),(unsigned long long)request.token,(unsigned long long)now_ms());
    va_list ap;va_start(ap,format);std::vfprintf(f,format,ap);va_end(ap);std::fputc('\n',f);std::fclose(f);
}
void* invoke(Method* method,void* instance,void** args,bool& ok){
    void* exception=nullptr;void* result=fn<void*(*)(void*,void*,void**,void**)>(RuntimeInvoke)(method,instance,args,&exception);
    ok=exception==nullptr;return result;
}
bool signature(Method* m,bool instance,unsigned count,int return_kind){
    void* sig=fn<void*(*)(void*)>(MethodSignature)(m);if(!sig)return false;
    if(bool(fn<int(*)(void*)>(SignatureInstance)(sig))!=instance||fn<unsigned(*)(void*)>(SignatureCount)(sig)!=count)return false;
    void* type=fn<void*(*)(void*)>(SignatureReturn)(sig);return type&&fn<int(*)(void*)>(TypeKind)(type)==return_kind;
}
void* image(const char* path){
    void* assembly=fn<void*(*)(void*,const char*)>(AssemblyOpen)(domain,path);
    return assembly?fn<void*(*)(void*)>(AssemblyImage)(assembly):nullptr;
}
Method* method(void* img,const char* ns,const char* klass,const char* name,int count){
    if(!img)return nullptr;void* type=fn<void*(*)(void*,const char*,const char*)>(ClassFromName)(img,ns,klass);
    return type?fn<void*(*)(void*,const char*,int)>(MethodFromName)(type,name,count):nullptr;
}
// Property access: the compiled accessor is called directly for ABI-simple
// parameters and through mono_runtime_invoke for value-type parameters, which
// boxes from the pointed-to bytes.
// kabuki-style: every accessor through mono_runtime_invoke (13.x-proven);
// managed exceptions are logged with their type name.
void* invoke_ex(Method* method,void* instance,void** args,bool& ok,void** exception){
    void* result=fn<void*(*)(void*,void*,void**,void**)>(RuntimeInvoke)(method,instance,args,exception);
    ok=*exception==nullptr;return result;
}
bool describe_exception(const char* what,void* exception){
    if(!exception)return true;
    void* type=fn<void*(*)(void*)>(ObjectClass)(exception);
    const char* name=type?fn<const char*(*)(void*)>(ClassNameGet)(type):nullptr;
    note("EXC %s type=%s",what,name?name:"?");
    return false;
}
// value: for value-type parameters a pointer to the bytes; for reference
// parameters (string, font) the object pointer itself.
Method* method_inherited(void* klass,const char* name,int count){
    for(void* walk=klass;walk;){
        if(Method* m=fn<Method*(*)(void*,const char*,int)>(MethodFromName)(walk,name,count))return m;
        walk=fn<void*(*)(void*)>(ClassParent)(walk);}
    return nullptr;
}
// The overload of name whose one parameter has this type (ImageAsset has two 1-argument
// constructors: a file's URI and a texture).
Method* method_taking(void* klass,const char* name,const char* param){
    void* iter=nullptr;
    for(int i=0;klass&&i<400;i++){
        Method* m=fn<Method*(*)(void*,void**)>(ClassMethods)(klass,&iter);if(!m)break;
        const char* n=fn<const char*(*)(void*)>(MethodName)(m);
        if(!n||std::strcmp(n,name))continue;
        void* sig=fn<void*(*)(void*)>(MethodSignature)(m);
        if(!sig||fn<unsigned(*)(void*)>(SignatureCount)(sig)!=1)continue;
        void* piter=nullptr;void* type=fn<void*(*)(void*,void**)>(SignatureParams)(sig,&piter);
        const char* t=type?fn<const char*(*)(void*)>(TypeName)(type):nullptr;
        if(t&&!std::strcmp(t,param))return m;}
    return nullptr;
}
bool prop_get_object(void* klass,void* obj,const char* name,void** out){
    if(!klass||!obj||!out)return false;
    void* prop=fn<void*(*)(void*,const char*)>(ClassProperty)(klass,name);
    if(!prop){note("PROP miss get %s",name);return false;}
    Method* getter=fn<Method*(*)(void*)>(PropertyGetter)(prop);
    if(!getter){note("PROP write-only %s",name);return false;}
    void* exception=nullptr;bool ok=false;
    void* result=invoke_ex(getter,obj,nullptr,ok,&exception);
    if(!ok){describe_exception(name,exception);return false;}
        *out=result;return result!=nullptr;
}
bool prop_get_bool(void* klass,void* obj,const char* name,bool* out){
    void* result=nullptr;
    if(!prop_get_object(klass,obj,name,&result))return false;
    void* unboxed=fn<void*(*)(void*)>(ObjectUnbox)(result);
    if(!unboxed)return false;
    *out=*static_cast<unsigned char*>(unboxed)!=0;return true;
}
bool prop_set(void* klass,void* obj,const char* name,void* value){
    if(!klass||!obj)return false;
    void* prop=fn<void*(*)(void*,const char*)>(ClassProperty)(klass,name);
    if(!prop){note("PROP miss %s",name);return false;}
    Method* setter=fn<Method*(*)(void*)>(PropertySetter)(prop);
    if(!setter){note("PROP read-only %s",name);return false;}
    void* args[1];args[0]=value;void* exception=nullptr;bool ok=false;
    invoke_ex(setter,obj,args,ok,&exception);
    if(!ok){describe_exception(name,exception);return false;}
    return true;
}
bool prop_set_float(void* k,void* o,const char* n,float v){return prop_set(k,o,n,&v);}
bool prop_set_int(void* k,void* o,const char* n,int v){return prop_set(k,o,n,&v);}
bool prop_get_float(void* klass,void* obj,const char* name,float& out){
    if(!klass||!obj)return false;
    void* prop=fn<void*(*)(void*,const char*)>(ClassProperty)(klass,name);
    if(!prop){note("PROP miss get %s",name);return false;}
    Method* getter=fn<Method*(*)(void*)>(PropertyGetter)(prop);
    if(!getter){note("PROP write-only %s",name);return false;}
    void* exception=nullptr;bool ok=false;
    void* result=invoke_ex(getter,obj,nullptr,ok,&exception);
    if(!ok||!result){describe_exception(name,exception);return false;}
    void* unboxed=fn<void*(*)(void*)>(ObjectUnbox)(result);
    if(!unboxed)return false;
    out=*static_cast<float*>(unboxed);return true;
}
// Sce.PlayStation.PUI.UIColor on 13.00 (logged by describe_types, 2026-11-03): four floats
// and an HDR flag, 20 bytes. 12.x's float[4] left the flag to whatever followed on the
// stack, and a set flag turned every colour white.
struct UiColor {float r,g,b,a;bool hdr;char pad[3];};
static_assert(sizeof(UiColor)==20);
// The app's colours are sRGB (as on any screen); PUI blends in linear light, so dark ones
// came out light (#22252c showed as a pale grey-blue on 13.00). Alpha stays as it is.
float linear(float v){return v<=0.04045f?v/12.92f:std::pow((v+0.055f)/1.055f,2.4f);}
UiColor ui_color(const oui::Color& c){return UiColor{linear(c.r),linear(c.g),linear(c.b),c.a,false,{}};}
// Our colours, not the system skin's (Widget.FollowSkin*).
void no_skin(void* klass,void* widget){
    int no=0;
    (void)prop_set_int(klass,widget,"FollowSkinBackgroundColor",no);
    (void)prop_set_int(klass,widget,"FollowSkinFontColor",no);
}
void observe_scene(){
    scene_attempts.fetch_add(1,std::memory_order_relaxed);
    auto text=fn<void*(*)(void*,const char*)>(StringNew)(domain,"Game");if(!text)return;
    void* args[]={text};bool ok=false;void* scene=invoke(find_scene,nullptr,args,ok);if(!ok||!scene)return;
    auto handle=fn<std::uint32_t(*)(void*,int)>(GcNew)(scene,0);if(!handle)return;
    scene=fn<void*(*)(std::uint32_t)>(GcTarget)(handle);
    if(scene){game_found.store(1,std::memory_order_release);
        void* root=invoke(root_getter,scene,nullptr,ok);if(ok&&root)root_found.store(1,std::memory_order_release);}
    fn<void(*)(std::uint32_t)>(GcFree)(handle);
}
bool append_child(void* parent,void* child){
    void* args[1];args[0]=child;bool ok=false;invoke(method_append,parent,args,ok);return ok;
}
// A feed file into out (NUL-terminated): false when it is missing, too long for limit, or holds a NUL.
template<std::size_t Limit>bool load_feed(const char* name,char* out,std::size_t n){
    char p[256];if(!path(p,sizeof p,worker_dir,name))return false;
    FILE* f=std::fopen(p,"rb");if(!f)return false;
    static char raw[Limit]; // UI thread only; the chat feed is too big for the stack
    std::size_t got=std::fread(raw,1,sizeof raw,f);
    // A full buffer means the file is too long: never display a silent prefix.
    bool ok=!std::ferror(f)&&got<sizeof raw&&!std::memchr(raw,0,got);
    std::fclose(f);if(!ok||!got)return false;
    while(got&&(raw[got-1]=='\n'||raw[got-1]=='\r'))--got;
    if(got&&(raw[got-1]&0xc0)==0x80){ // may end inside a multi-byte sequence
        std::size_t run=1;
        while(run<got&&run<4&&(raw[got-run]&0xc0)==0x80)++run;
        std::uint8_t lead=raw[got-run];
        std::size_t need=(lead&0xe0)==0xc0?2:(lead&0xf0)==0xe0?3:(lead&0xf8)==0xf0?4:0;
        if(need!=run)got-=(need==0?run-1:run); // orphan continuations vs truncated/malformed sequence
    }
    if(!got||got+1>n)return false;
    std::memcpy(out,raw,got);out[got]=0;return true;
}
// ---- oui::Builder engine implementation (all UI-thread) --------------------
void* slot_object(std::uint32_t index){
    return index&&index<=widget_limit&&widget_slots[index-1].handle?
        fn<void*(*)(std::uint32_t)>(GcTarget)(widget_slots[index-1].handle):nullptr;}
std::uint32_t slot_store(void* object,bool label){
    for(auto& slot:widget_slots){
        if(slot.handle)continue;
        slot.handle=fn<std::uint32_t(*)(void*,int)>(GcNew)(object,1);
        slot.label=label;slot.asset=0;slot.path[0]=0;
        return slot.handle?std::uint32_t(&slot-widget_slots)+1:0;}
    return 0;}
void slots_release(){
    for(auto& slot:widget_slots){
        if(slot.asset){fn<void(*)(std::uint32_t)>(GcFree)(slot.asset);slot.asset=0;}
        if(slot.handle){fn<void(*)(std::uint32_t)>(GcFree)(slot.handle);slot.handle=0;}}
}
// Log-only: the value type a property takes on this firmware, field by field (offsets
// include the 16-byte object header), and the class's property names. Colours and fonts
// did not render on 13.00 with 12.x's float[4]; this says what they are.
void describe_property(void* klass,const char* cls,const char* name){
    void* prop=klass?fn<void*(*)(void*,const char*)>(ClassProperty)(klass,name):nullptr;
    Method* setter=prop?fn<Method*(*)(void*)>(PropertySetter)(prop):nullptr;
    void* sig=setter?fn<void*(*)(void*)>(MethodSignature)(setter):nullptr;
    void* iter=nullptr;void* type=sig?fn<void*(*)(void*,void**)>(SignatureParams)(sig,&iter):nullptr;
    const char* type_name=type?fn<const char*(*)(void*)>(TypeName)(type):nullptr;
    note("TYPE %s.%s = %s (kind %d)",cls,name,type_name?type_name:"?",type?fn<int(*)(void*)>(TypeKind)(type):-1);
    void* k=type?fn<void*(*)(void*)>(ClassFromType)(type):nullptr;
    void* fields=nullptr;
    for(int i=0;k&&i<16;i++){
        void* f=fn<void*(*)(void*,void**)>(ClassFields)(k,&fields);if(!f)break;
        void* ft=fn<void*(*)(void*)>(FieldType)(f);
        const char* fname=fn<const char*(*)(void*)>(FieldName)(f);
        const char* ftype=ft?fn<const char*(*)(void*)>(TypeName)(ft):nullptr;
        note("TYPE   field %s : %s @%u",fname?fname:"?",ftype?ftype:"?",fn<unsigned(*)(void*)>(FieldOffset)(f));}
}
void describe_properties(void* klass,const char* cls){
    char line[900];int at=std::snprintf(line,sizeof line,"PROPS %s:",cls);
    void* iter=nullptr;
    for(int i=0;klass&&i<120;i++){
        void* p=fn<void*(*)(void*,void**)>(ClassProperties)(klass,&iter);if(!p)break;
        const char* n=fn<const char*(*)(void*)>(PropertyName)(p);
        if(n&&at>0&&at<int(sizeof line)-40)at+=std::snprintf(line+at,sizeof line-at," %s",n);}
    note("%s",line);
}
// Log-only reflection, once per Service start: how ShellUI itself moves controller focus on this
// firmware. On 13.60 sceLncUtilSetControllerFocus answers 0 and yet the game, the home menu or the
// app behind the open panel still get the buttons; ShellUI's ProcessFocusController / LayerManager
// keep their own focus state. Each method with static-ness, parameter and return types; fields and
// properties. Nothing is called. words: only names containing one of them (nullptr: all).
bool name_has(const char* n,const char* const* words){
    if(!words)return true;
    for(auto w=words;*w;w++)if(std::strstr(n,*w))return true;
    return false;
}
const char* type_name_of(void* type){
    const char* t=type?fn<const char*(*)(void*)>(TypeName)(type):nullptr;return t?t:"?";}
void describe_methods(void* klass,const char* cls,const char* const* words){
    void* iter=nullptr;int shown=0;
    for(int i=0;klass&&i<800&&shown<80;i++){
        Method* m=fn<Method*(*)(void*,void**)>(ClassMethods)(klass,&iter);if(!m)break;
        const char* n=fn<const char*(*)(void*)>(MethodName)(m);if(!n||!name_has(n,words))continue;
        void* sig=fn<void*(*)(void*)>(MethodSignature)(m);if(!sig)continue;
        char line[700];
        int at=std::snprintf(line,sizeof line,"METHOD %s.%s%s(",cls,n,fn<int(*)(void*)>(SignatureInstance)(sig)?"":" static");
        const unsigned count=fn<unsigned(*)(void*)>(SignatureCount)(sig);void* piter=nullptr;
        for(unsigned k=0;k<count&&k<8&&at>0&&at<int(sizeof line)-120;k++)
            at+=std::snprintf(line+at,sizeof line-at,"%s%s",k?", ":"",type_name_of(fn<void*(*)(void*,void**)>(SignatureParams)(sig,&piter)));
        if(at>0&&at<int(sizeof line)-100)std::snprintf(line+at,sizeof line-at,") -> %s",type_name_of(fn<void*(*)(void*)>(SignatureReturn)(sig)));
        note("%s",line);shown++;}
}
void describe_fields(void* klass,const char* cls,const char* const* words){
    void* iter=nullptr;
    for(int i=0;klass&&i<200;i++){
        void* f=fn<void*(*)(void*,void**)>(ClassFields)(klass,&iter);if(!f)break;
        const char* n=fn<const char*(*)(void*)>(FieldName)(f);if(!n||!name_has(n,words))continue;
        note("FIELD %s.%s : %s",cls,n,type_name_of(fn<void*(*)(void*)>(FieldType)(f)));}
}
// The type of a method's parameter (index) or, with index -1, of its return value.
void* signature_type(Method* m,int index){
    void* sig=m?fn<void*(*)(void*)>(MethodSignature)(m):nullptr;if(!sig)return nullptr;
    if(index<0)return fn<void*(*)(void*)>(SignatureReturn)(sig);
    void* iter=nullptr;void* type=nullptr;
    for(int k=0;k<=index;k++){type=fn<void*(*)(void*,void**)>(SignatureParams)(sig,&iter);if(!type)return nullptr;}
    return type;
}
// ClassVtable and FieldStaticGetValue are optional in the request (0 when ShellUI's Mono lacks them).
bool can_read_statics(){return request.functions[ClassVtable]&&request.functions[FieldStaticGetValue];}
// An enum's names and values (its literal fields, read with mono_field_static_get_value), or a
// struct's or class's instance fields. Reads only.
void describe_type_values(void* type,const char* label){
    const int kind=type?fn<int(*)(void*)>(TypeKind)(type):-1;
    void* k=type?fn<void*(*)(void*)>(ClassFromType)(type):nullptr;
    note("TYPEDESC %s = %s kind=%d",label,type_name_of(type),kind);
    if(!k)return;
    bool is_enum=false;void* iter=nullptr;
    for(int i=0;i<200;i++){void* f=fn<void*(*)(void*,void**)>(ClassFields)(k,&iter);if(!f)break;
        const char* n=fn<const char*(*)(void*)>(FieldName)(f);if(n&&!std::strcmp(n,"value__"))is_enum=true;}
    void* vt=is_enum&&can_read_statics()?fn<void*(*)(void*,void*)>(ClassVtable)(domain,k):nullptr;
    iter=nullptr;
    for(int i=0;i<200;i++){
        void* f=fn<void*(*)(void*,void**)>(ClassFields)(k,&iter);if(!f)break;
        const char* n=fn<const char*(*)(void*)>(FieldName)(f);if(!n||!std::strcmp(n,"value__"))continue;
        if(is_enum&&vt){std::int64_t v=0;fn<void(*)(void*,void*,void*)>(FieldStaticGetValue)(vt,f,&v);
            note("TYPEDESC   %s.%s = %lld",label,n,(long long)v);}
        else note("TYPEDESC   %s.%s : %s @%u",label,n,type_name_of(fn<void*(*)(void*)>(FieldType)(f)),
                  fn<unsigned(*)(void*)>(FieldOffset)(f));}
}
// ShellUI's focus state, from LayerManager's and ShellAppManager's static fields (memory reads,
// nothing invoked): logged at Service start, at HOLD and RELEASE, and by the focus test.
void* class_layer_manager=nullptr;
void* class_shell_app_manager=nullptr;
// A static field's value into out (an int or enum: 4 bytes; an object reference: a pointer).
bool static_read(void* klass,const char* name,void* out){
    if(!klass||!out||!can_read_statics())return false;void* iter=nullptr;
    for(int i=0;i<300;i++){
        void* f=fn<void*(*)(void*,void**)>(ClassFields)(klass,&iter);if(!f)return false;
        const char* n=fn<const char*(*)(void*)>(FieldName)(f);if(!n||std::strcmp(n,name))continue;
        void* vt=fn<void*(*)(void*,void*)>(ClassVtable)(domain,klass);if(!vt)return false;
        fn<void(*)(void*,void*,void*)>(FieldStaticGetValue)(vt,f,out);return true;}
    return false;
}
bool static_int(void* klass,const char* name,int* out){
    int v=0;if(!static_read(klass,name,&v))return false;*out=v;return true;}
// Taking the controller the way ShellUI does (13.60), as sceLncUtilSetControllerFocus alone answers
// 0 and yet the game, the app or the home menu behind the open panel still get the buttons:
// - other processes (a game, the Discord app): ShellUI's own ProcessFocusController
//   (LayerManager.s_processFocusController).SetControllerFocus(ShellUI), which also keeps its HID
//   focus; given back with LayerManager.ForceUpdateControllerFocus(), ShellUI's own choice again;
// - ShellUI's own scenes (home menu, Control Center): PUI Application.SuspendInputEvents() and
//   ResumeInputEvents(); the panel reads GamePad.GetData through the pad hook, not PUI's events.
// focus-mode.bin (8 bytes) picks them without a rebuild: bit 0 the controller focus, bit 1 the
// input events; no file: both.
Method* method_pfc_set_controller=nullptr;
Method* method_lm_force_controller=nullptr;
Method* method_app_suspend_input=nullptr;
Method* method_app_resume_input=nullptr;
Method* method_app_focus_scene=nullptr;
Method* method_scene_input_locked=nullptr;
bool managed_focus_held=false,input_suspended=false;
std::uint64_t focus_mode(){std::uint64_t m=3;(void)read_file(worker_dir,"focus-mode.bin",m);return m;}
void* application_object(){return app_handle?fn<void*(*)(std::uint32_t)>(GcTarget)(app_handle):nullptr;}
bool invoke_logged(const char* what,Method* m,void* instance,void** args){
    if(!m)return false;
    void* exception=nullptr;bool ok=false;invoke_ex(m,instance,args,ok,&exception);
    if(!ok)describe_exception(what,exception);
    return ok;
}
void take_focus_managed(){
    const std::uint64_t mode=focus_mode();
    void* pfc=nullptr;
    if((mode&1)&&request.shell_app>0&&static_read(class_layer_manager,"s_processFocusController",&pfc)&&pfc){
        int id=request.shell_app;void* args[1]={&id};
        managed_focus_held=invoke_logged("ProcessFocusController.SetControllerFocus",method_pfc_set_controller,pfc,args);}
    void* app=application_object();
    if((mode&2)&&app&&!input_suspended)
        input_suspended=invoke_logged("Application.SuspendInputEvents",method_app_suspend_input,app,nullptr);
    note("HOLD managed mode=%llu pfc=%p controller=%d input_suspended=%d",(unsigned long long)mode,pfc,
        int(managed_focus_held),int(input_suspended));
}
void give_focus_managed(){
    if(input_suspended){
        void* app=application_object();
        if(app&&invoke_logged("Application.ResumeInputEvents",method_app_resume_input,app,nullptr))input_suspended=false;}
    if(managed_focus_held){
        invoke_logged("LayerManager.ForceUpdateControllerFocus",method_lm_force_controller,nullptr,nullptr);
        managed_focus_held=false;}
    note("RELEASE managed input_suspended=%d",int(input_suspended));
}
// ui: on ShellUI's UI thread, where the focused scene's InputLocked can be asked too.
void log_focus_state(const char* when,bool ui=true){
    if(!class_layer_manager)return;
    int locked=-1;
    if(ui){
        void* app=application_object();void* exception=nullptr;bool ok=false;void* scene=nullptr;
        if(app&&method_app_focus_scene){scene=invoke_ex(method_app_focus_scene,app,nullptr,ok,&exception);if(!ok)scene=nullptr;}
        if(scene&&method_scene_input_locked){exception=nullptr;
            void* r=invoke_ex(method_scene_input_locked,scene,nullptr,ok,&exception);
            if(ok&&r)locked=*static_cast<bool*>(fn<void*(*)(void*)>(ObjectUnbox)(r))?1:0;}}
    int app=-1,controller=-1,layer=-1,last_layer=-1,shell_layer=-1,shell_layer_app=-1;
    static_int(class_layer_manager,"s_lastFocusedApplicationId",&app);
    static_int(class_layer_manager,"s_lastControllerFocusedApplicationId",&controller);
    static_int(class_layer_manager,"s_curFocusLayer",&layer);
    static_int(class_layer_manager,"s_lastFocusLayer",&last_layer);
    static_int(class_shell_app_manager,"s_focusLayer",&shell_layer);
    static_int(class_shell_app_manager,"s_focusLayerAppId",&shell_layer_app);
    note("FOCUSSTATE %s app=%x controller=%x layer=%d last_layer=%d shell_layer=%d shell_layer_app=%x pad=%llu locked=%d",
        when,app,controller,layer,last_layer,shell_layer,shell_layer_app,(unsigned long long)pad_polls.load(),locked);
    // PUI's own input-suspension state (Application's and its base classes' fields named *nput* or
    // *uspend*): a counter back at its value after ResumeInputEvents shows the home menu has its
    // buttons again. Plain reads of the Application object (bool/int fields only).
    void* app_object=ui?application_object():nullptr;
    if(!app_object)return;
    char line[600];int at=std::snprintf(line,sizeof line,"APPINPUT %s",when);
    void* klass=fn<void*(*)(void*)>(ObjectClass)(app_object);
    for(int depth=0;klass&&depth<6;depth++,klass=fn<void*(*)(void*)>(ClassParent)(klass)){
        void* iter=nullptr;
        for(int i=0;i<200&&at>0&&at<int(sizeof line)-80;i++){
            void* f=fn<void*(*)(void*,void**)>(ClassFields)(klass,&iter);if(!f)break;
            const char* n=fn<const char*(*)(void*)>(FieldName)(f);
            if(!n||(!std::strstr(n,"nput")&&!std::strstr(n,"uspend")))continue;
            void* t=fn<void*(*)(void*)>(FieldType)(f);const int k=t?fn<int(*)(void*)>(TypeKind)(t):-1;
            const unsigned off=fn<unsigned(*)(void*)>(FieldOffset)(f);
            if((k==2||k==8||k==9)&&off>=16&&off<0x400){
                int v=0;std::memcpy(&v,static_cast<char*>(app_object)+off,k==2?1:4);
                at+=std::snprintf(line+at,sizeof line-at," %s=%d",n,v);}
            else if((k==0x12||k==0x1c)&&off>=16&&off<0x400){ // a reference (a delegate): null or not
                void* v=nullptr;std::memcpy(&v,static_cast<char*>(app_object)+off,sizeof v);
                at+=std::snprintf(line+at,sizeof line-at," %s=%p",n,v);}
            else at+=std::snprintf(line+at,sizeof line-at," %s(kind %d)",n,k);}}
    note("%s",line);
}
void describe_focus_types(){
    void* app_img=image("/system_ex/common_ex/lib/Sce.Vsh.ShellUI.AppSystem.dll");
    void* lnc_img=image("/system_ex/common_ex/lib/Sce.Vsh.LncUtilWrapper.dll");
    void* pui=image("/system_ex/common_ex/lib/Sce.PlayStation.PUI.dll");
    class_layer_manager=app_img?fn<void*(*)(void*,const char*,const char*)>(ClassFromName)(app_img,"Sce.Vsh.ShellUI.AppSystem","LayerManager"):nullptr;
    class_shell_app_manager=app_img?fn<void*(*)(void*,const char*,const char*)>(ClassFromName)(app_img,"Sce.Vsh.ShellUI.AppSystem","ShellAppManager"):nullptr;
    Method* force_app=method(app_img,"Sce.Vsh.ShellUI.AppSystem","LayerManager","ForceAppFocus",3);
    Method* get_layer=method(app_img,"Sce.Vsh.ShellUI.AppSystem","LayerManager","GetFocusLayer",0);
    Method* get_full=method(app_img,"Sce.Vsh.ShellUI.AppSystem","LayerManager","GetFullScreenFocusLayer",0);
    Method* focus_data=method(app_img,"Sce.Vsh.ShellUI.AppSystem","ProcessFocusController","GetAppFocusData",0);
    note("FOCUSTYPES force=%p layer=%p full=%p data=%p lnc=%p",force_app,get_layer,get_full,focus_data,lnc_img);
    describe_type_values(signature_type(force_app,1),"LncUtilWrapper.Flag");
    describe_type_values(signature_type(force_app,2),"LayerManager.AppFocusLogData");
    describe_type_values(signature_type(get_layer,-1),"LayerManager.FocusLayer");
    describe_type_values(signature_type(get_full,-1),"LayerManager.LayerScene");
    describe_type_values(signature_type(focus_data,-1),"ProcessFocusController.AppFocusData");
    // PUI: how a scene becomes the focused one (LayerManager.OnFocusActiveSceneChanged follows it).
    static const char* const scene_words[]={"Focus","focus","Active","Modal","Impose","Input","Pad",nullptr};
    void* scene_base=pui?fn<void*(*)(void*,const char*,const char*)>(ClassFromName)(pui,"Sce.PlayStation.PUI","SceneBase"):nullptr;
    note("CLASS Sce.PlayStation.PUI.SceneBase class=%p",scene_base);
    describe_methods(class_application,"Application",scene_words);
    describe_methods(scene_base,"SceneBase",scene_words);
    describe_methods(class_scene,"Scene",scene_words);
    describe_properties(class_application,"Application");
    describe_properties(scene_base,"SceneBase");
    // The managed focus API (take_focus_managed), each kept only with the signature it was read with.
    auto checked=[](Method* m,bool instance,unsigned count,int ret)->Method*{return m&&signature(m,instance,count,ret)?m:nullptr;};
    method_pfc_set_controller=checked(method(app_img,"Sce.Vsh.ShellUI.AppSystem","ProcessFocusController","SetControllerFocus",1),true,1,kind_void);
    method_lm_force_controller=checked(method(app_img,"Sce.Vsh.ShellUI.AppSystem","LayerManager","ForceUpdateControllerFocus",0),false,0,kind_void);
    auto from=[](void* klass,const char* name,int count)->Method*{
        return klass?fn<Method*(*)(void*,const char*,int)>(MethodFromName)(klass,name,count):nullptr;};
    method_app_suspend_input=checked(from(class_application,"SuspendInputEvents",0),true,0,kind_void);
    method_app_resume_input=checked(from(class_application,"ResumeInputEvents",0),true,0,kind_void);
    method_app_focus_scene=checked(from(class_application,"get_FocusActiveScene",0),true,0,kind_class);
    method_scene_input_locked=from(scene_base,"get_InputLocked",0);
    note("FOCUSAPI pfc_set=%p force=%p suspend=%p resume=%p focus_scene=%p locked=%p",method_pfc_set_controller,
        method_lm_force_controller,method_app_suspend_input,method_app_resume_input,method_app_focus_scene,method_scene_input_locked);
    log_focus_state("start",false);
}
void describe_focus(){
    static const char* const focus_words[]={"Focus","focus","Impose","Block","Controller","HID",nullptr};
    struct Probe{const char* path;const char* ns;const char* name;const char* const* words;};
    static const Probe probes[]={
        {"/system_ex/common_ex/lib/Sce.Vsh.ShellUI.AppSystem.dll","Sce.Vsh.ShellUI.AppSystem","ProcessFocusController",nullptr},
        {"/system_ex/common_ex/lib/Sce.Vsh.ShellUI.AppSystem.dll","Sce.Vsh.ShellUI.AppSystem","FocusController",nullptr},
        {"/system_ex/common_ex/lib/Sce.Vsh.ShellUI.AppSystem.dll","Sce.Vsh.ShellUI.AppSystem","LayerManager",focus_words},
        {"/system_ex/common_ex/lib/Sce.Vsh.ShellUI.AppSystem.dll","Sce.Vsh.ShellUI.AppSystem","ShellAppManager",focus_words},
        {"/system_ex/common_ex/lib/Sce.Vsh.LncUtilWrapper.dll","Sce.Vsh.LncUtil","LncUtilWrapper",focus_words},
        {"/system_ex/common_ex/lib/Sce.Vsh.LncUtilWrapper.dll","Sce.Vsh.LncUtilWrapper","LncUtilWrapper",focus_words},
        {"/system_ex/common_ex/lib/Sce.Vsh.LncUtilWrapper.dll","Sce.Vsh.LncUtil","LncUtil",focus_words}};
    for(const Probe& p:probes){
        void* img=image(p.path);
        void* klass=img?fn<void*(*)(void*,const char*,const char*)>(ClassFromName)(img,p.ns,p.name):nullptr;
        note("CLASS %s.%s image=%p class=%p",p.ns,p.name,img,klass);
        if(!klass)continue;
        describe_methods(klass,p.name,p.words);
        describe_fields(klass,p.name,p.words);
        if(!p.words)describe_properties(klass,p.name);}
    describe_focus_types();
}
void describe_types(){
    describe_property(class_panel,"Panel","BackgroundColor");
    describe_property(class_label,"Label","TextColor");
    describe_property(class_label,"Label","Font");
    describe_property(class_widget,"Widget","Opacity");
    describe_properties(class_widget,"Widget");
    describe_properties(class_panel,"Panel");
    describe_properties(class_label,"Label");
    describe_focus();
}
void* engine_add_panel(void*,const oui::Rect* r,const oui::Color* c){
    void* root=scene_root_handle?fn<void*(*)(std::uint32_t)>(GcTarget)(scene_root_handle):nullptr;
    if(!root||!r)return nullptr;
    void* panel=fn<void*(*)(void*,void*)>(ObjectNew)(domain,class_panel);
    if(!panel)return nullptr;
    fn<void(*)(void*)>(ObjectInit)(panel);
    int passive=0,shown=1;
    if(!prop_set_int(class_panel,panel,"Focusable",passive)||
       !prop_set_float(class_panel,panel,"X",r->x)||
       !prop_set_float(class_panel,panel,"Y",r->y)||
       !prop_set_float(class_panel,panel,"Width",r->w)||
       !prop_set_float(class_panel,panel,"Height",r->h)||
       !prop_set_int(class_panel,panel,"Visible",shown)){note("UI panel props failed");return nullptr;}
    // Alpha inside the colour (Opacity would fade the children too).
    no_skin(class_panel,panel);
    UiColor back=ui_color(*c);
    (void)prop_set(class_panel,panel,"BackgroundColor",&back);
    if(!append_child(root,panel)){note("UI panel attach failed");return nullptr;}
    std::uint32_t id=slot_store(panel,false);
    return id?reinterpret_cast<void*>(std::uintptr_t(id)):nullptr;}
// Kabuki's 12.x label recipe (Font and TextColor were left out of the first 13.00 runs):
// a UIFont value built with its (size, style, weight) constructor and set unboxed, the
// text colour as float[4], and the system theme's colours off. A missing property only
// logs (prop_set), the label stays.
std::atomic<unsigned> font_failures{0};
void style_label(void* label,float height,int weight=0){
    if(void* boxed=method_font_ctor?fn<void*(*)(void*,void*)>(ObjectNew)(domain,class_font):nullptr){
        std::uint32_t pin=fn<std::uint32_t(*)(void*,int)>(GcNew)(boxed,1);
        void* font=pin?fn<void*(*)(void*)>(ObjectUnbox)(fn<void*(*)(std::uint32_t)>(GcTarget)(pin)):nullptr;
        int size=int(height*0.62f+0.5f),style=0;
        void* args[3]={&size,&style,&weight};void* exception=nullptr;bool ok=false;
        if(font)invoke_ex(method_font_ctor,font,args,ok,&exception);
        if(font&&ok)(void)prop_set(class_label,label,"Font",font);
        else if(font_failures.fetch_add(1)<3)describe_exception("UIFont.ctor",exception);
        if(pin)fn<void(*)(std::uint32_t)>(GcFree)(pin);}
    no_skin(class_label,label);
    UiColor white=ui_color(oui::Color{});
    (void)prop_set(class_label,label,"TextColor",&white);
    int no=0,one=1;
    (void)prop_set_int(class_label,label,"EnableThemedColor",no);
    // On, Text is read as a localisation id: our words drew nothing (Kabuki turns it off).
    (void)prop_set_int(class_label,label,"EnableStringifiedJsonWithId",no);
    (void)prop_set_int(class_label,label,"MaxLineCount",one);
}
void* engine_add_label(void*,void* parent,const oui::Rect* r,const char* text){
    void* owner=parent?slot_object(static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(parent)))
                      :(scene_root_handle?fn<void*(*)(std::uint32_t)>(GcTarget)(scene_root_handle):nullptr);
    if(!owner||!r||!text)return nullptr;
    void* label=fn<void*(*)(void*,void*)>(ObjectNew)(domain,class_label);
    if(!label)return nullptr;
    fn<void(*)(void*)>(ObjectInit)(label);
    int passive=0,shown=1;
    style_label(label,r->h);
    if(!prop_set_int(class_label,label,"Focusable",passive)||
       !prop_set_float(class_label,label,"X",r->x)||
       !prop_set_float(class_label,label,"Y",r->y)||
       !prop_set_float(class_label,label,"Width",r->w)||
       !prop_set_float(class_label,label,"Height",r->h)||
       !prop_set_int(class_label,label,"Visible",shown)||
       !prop_set(class_label,label,"Text",fn<void*(*)(void*,const char*)>(StringNew)(domain,text))){
        note("UI label props failed");return nullptr;}
    if(!append_child(owner,label)){note("UI label attach failed");return nullptr;}
    std::uint32_t id=slot_store(label,true);
    return id?reinterpret_cast<void*>(std::uintptr_t(id)):nullptr;}
bool engine_set_text(void*,void* widget,const char* text){
    void* label=slot_object(static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(widget)));
    if(!label||!text)return false;
    return prop_set(class_label,label,"Text",fn<void*(*)(void*,const char*)>(StringNew)(domain,text));}
bool engine_set_visible(void*,void* widget,bool show){
    int state=show?1:0;
    if(!widget){
        void* root=scene_root_handle?fn<void*(*)(std::uint32_t)>(GcTarget)(scene_root_handle):nullptr;
        return root&&prop_set_int(class_widget,root,"Visible",state);}
    void* object=slot_object(static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(widget)));
    if(!object)return false;
    void* type=fn<void*(*)(void*)>(ObjectClass)(object);
    return type&&prop_set_int(type,object,"Visible",state);}
bool engine_set_color(void*,void* panel,const oui::Color* c){
    void* object=slot_object(static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(panel)));
    if(!object||!c)return false;
    UiColor back=ui_color(*c);
    return prop_set(class_panel,object,"BackgroundColor",&back);}
float engine_screen_w(void*){return ui_screen_w;}
float engine_screen_h(void*){return ui_screen_h;}
void hold_game(){
    if(holding.load()||!request.functions[SetControllerFocus])return;
    int app=request.functions[RunningBigApp]?fn<int(*)()>(RunningBigApp)():-1;
    int impose=request.functions[SetImposeStatus]?fn<int(*)(int)>(SetImposeStatus)(1):-1;
    int focus=request.shell_app>0?fn<int(*)(int)>(SetControllerFocus)(request.shell_app):-1;
    note("HOLD game=%x shell=%x impose=%x focus=%x",app,unsigned(request.shell_app),impose,focus);
    take_focus_managed();
    log_focus_state("hold");
    game_app.store(app);last_input_ms.store(now_ms());holding.store(true);
}
// ui: false only from the worker's own thread at teardown (the UI thread usually released first).
void release_game(const char* why,bool ui=true){
    if(!holding.exchange(false))return;
    int app=game_app.load();
    int focus=app>0?fn<int(*)(int)>(SetControllerFocus)(app):-1;
    int impose=request.functions[SetImposeStatus]?fn<int(*)(int)>(SetImposeStatus)(0):-1;
    note("RELEASE (%s) game=%x focus=%x impose=%x",why,app,focus,impose);
    give_focus_managed();
    log_focus_state("release",ui);
}
// Closing the panel with a button still held (the press that closed it) would hand that button to
// the game or menu the moment the controller goes back: the release waits until no button is
// held (pad hook's last_buttons), at most 1.5 s. update_hook does it, on the UI thread.
std::atomic<bool> release_pending{false};
std::atomic<std::uint64_t> release_pending_since{0};
bool engine_set_capture(void*,bool on){
    if(on)repeat_reset.store(true,std::memory_order_release);
    if(on&&!capture.load(std::memory_order_relaxed))pending_down.store(0,std::memory_order_relaxed);
    capture.store(on,std::memory_order_release);
    if(on){release_pending.store(false);hold_game();}
    else if(holding.load()&&last_buttons.load(std::memory_order_relaxed)){
        release_pending_since.store(now_ms());release_pending.store(true);}
    else release_game("closed");
    return true;}
bool engine_send(void*,const char* text){
    if(!text)return false;
    Command c;c.seq=now_ms()*64+(++command_seq%64); // grows across runs too
    std::snprintf(c.text,sizeof c.text,"%s",text);
    note("COMMAND %s",c.text);
    return write_file(worker_dir,"cmd.bin",c);}
// A label's text width in px (PUI lays it out from the font), or -1 when it cannot say.
float engine_text_width(void*,void* widget){
    void* label=slot_object(static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(widget)));
    if(!label||!method_text_width)return -1;
    bool ok=false;void* exception=nullptr;void* boxed=invoke_ex(method_text_width,label,nullptr,ok,&exception);
    if(!ok){describe_exception("GetTextWidth",exception);return -1;}
    void* v=boxed?fn<void*(*)(void*)>(ObjectUnbox)(boxed):nullptr;
    float w=-1;if(v)std::memcpy(&w,v,4);
    static int logged=0;if(logged<8){logged++;note("TEXT width=%.1f",w);}
    return w;}
bool engine_send_text(void*,const char* text,const char* channel){
    static Outbox box; // UI thread only; 8 KB stays off the stack
    const std::size_t n=text?std::strlen(text):0,c=channel?std::strlen(channel):0;
    if(!n||n>=sizeof box.text||c>=sizeof box.channel)return false;
    box.seq=now_ms()*64+(++command_seq%64);box.len=std::uint32_t(n);
    std::memset(box.channel,0,sizeof box.channel);if(c)std::memcpy(box.channel,channel,c);
    std::memset(box.text,0,sizeof box.text);std::memcpy(box.text,text,n);
    note("SEND %u bytes",box.len);
    return write_file(worker_dir,"send.bin",box);}
// Kabuki's picture recipe: an ImageBox whose Image is an ImageAsset made from "file://path".
WidgetSlot* slot_of(void* widget){
    auto index=static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(widget));
    return index&&index<=widget_limit&&widget_slots[index-1].handle?&widget_slots[index-1]:nullptr;}
bool engine_set_image(void*,void* widget,const char* path){
    WidgetSlot* slot=slot_of(widget);void* box=slot?slot_object(std::uint32_t(slot-widget_slots)+1):nullptr;
    if(!box||!path||!class_asset||!method_asset_ctor)return false;
    if(!std::strcmp(slot->path,path))return true;
    void* asset=nullptr;std::uint32_t pin=0;
    if(path[0]&&access(path,R_OK)==0){
        char uri[200];std::snprintf(uri,sizeof uri,"file://%s",path);
        void* text=fn<void*(*)(void*,const char*)>(StringNew)(domain,uri);
        asset=text?fn<void*(*)(void*,void*)>(ObjectNew)(domain,class_asset):nullptr;
        pin=asset?fn<std::uint32_t(*)(void*,int)>(GcNew)(asset,1):0;
        void* args[1]={text};void* exception=nullptr;bool ok=false;
        if(pin)invoke_ex(method_asset_ctor,fn<void*(*)(std::uint32_t)>(GcTarget)(pin),args,ok,&exception);
        if(!pin||!ok){describe_exception("ImageAsset",exception);if(pin)fn<void(*)(std::uint32_t)>(GcFree)(pin);return false;}
        asset=fn<void*(*)(std::uint32_t)>(GcTarget)(pin);}
    if(!prop_set(class_image,box,"Image",asset)){if(pin)fn<void(*)(std::uint32_t)>(GcFree)(pin);return false;}
    if(slot->asset)fn<void(*)(std::uint32_t)>(GcFree)(slot->asset);
    slot->asset=pin;std::snprintf(slot->path,sizeof slot->path,"%s",path);
    return true;}
void* engine_add_image(void*,const oui::Rect* r,const char* path){
    void* root=scene_root_handle?fn<void*(*)(std::uint32_t)>(GcTarget)(scene_root_handle):nullptr;
    if(!root||!r||!class_image||!class_asset)return nullptr;
    void* box=fn<void*(*)(void*,void*)>(ObjectNew)(domain,class_image);
    if(!box)return nullptr;
    fn<void(*)(void*)>(ObjectInit)(box);
    int no=0,shown=1,stretch=1;
    if(!prop_set_int(class_image,box,"Focusable",no)||
       !prop_set_float(class_image,box,"X",r->x)||!prop_set_float(class_image,box,"Y",r->y)||
       !prop_set_float(class_image,box,"Width",r->w)||!prop_set_float(class_image,box,"Height",r->h)||
       !prop_set_int(class_image,box,"Visible",shown)){note("UI image props failed");return nullptr;}
    (void)prop_set_int(class_image,box,"DisposeImageOutOfScreen",no);
    (void)prop_set_int(class_image,box,"ImageScaleType",stretch);
    no_skin(class_image,box);
    if(!append_child(root,box)){note("UI image attach failed");return nullptr;}
    std::uint32_t id=slot_store(box,false);
    void* widget=id?reinterpret_cast<void*>(std::uintptr_t(id)):nullptr;
    if(widget&&path&&path[0]&&!engine_set_image(nullptr,widget,path))note("UI image %s not shown",path);
    return widget;}
bool engine_set_tint(void*,void* widget,const oui::Color* c){
    void* object=slot_object(static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(widget)));
    if(!object||!c||!class_image)return false;
    // Not linear(): PUI draws pictures as stored, so the tint multiplies those values directly
    // (a linear grey 0.235 came out near black on 13.00, coral turned red).
    UiColor tint{c->r,c->g,c->b,c->a,false,{}};
    return prop_set(class_image,object,"FilterColor",&tint);}
bool engine_set_text_style(void*,void* widget,float size,int weight,const oui::Color* c,int align){
    void* label=slot_object(static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(widget)));
    if(!label||!c)return false;
    style_label(label,size/0.62f,weight);
    UiColor ink=ui_color(*c);
    (void)prop_set(class_label,label,"TextColor",&ink);
    int trim=3;
    (void)prop_set_int(class_label,label,"HorizontalAlignment",align);
    (void)prop_set_int(class_label,label,"TextTrimming",trim);
    return true;}
bool engine_set_text_valign(void*,void* widget,int v){
    void* label=slot_object(static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(widget)));
    return label&&prop_set_int(class_label,label,"VerticalAlignment",v);} // UI2.VerticalAlignment: Top 0, Bottom 1, Center 2
bool engine_set_rect(void*,void* widget,const oui::Rect* r){
    void* object=slot_object(static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(widget)));
    void* type=object?fn<void*(*)(void*)>(ObjectClass)(object):nullptr;
    // The object's own class: Label overrides Y (its baseline), as Kabuki notes.
    return type&&r&&prop_set_float(type,object,"X",r->x)&&prop_set_float(type,object,"Y",r->y)&&
        prop_set_float(type,object,"Width",r->w)&&prop_set_float(type,object,"Height",r->h);}
bool engine_set_hold(void*,int ms){
    options_hold_ms.store(std::uint64_t(ms<300?300:ms>1500?1500:ms),std::memory_order_relaxed);return true;}
constexpr oui::Builder::Vt engine_vt{
    engine_add_panel,engine_add_label,engine_set_text,engine_set_visible,engine_set_color,
    engine_screen_w,engine_screen_h,engine_set_capture,engine_send,
    engine_add_image,engine_set_image,engine_set_tint,engine_set_text_style,engine_set_rect,engine_set_hold,engine_send_text,engine_text_width,engine_set_text_valign};
oui::Builder ui_builder(){return oui::Builder{&engine_vt,nullptr};}
void refresh_text(){
    char text[text_limit];
    if(load_feed<text_limit>("text.bin",text,sizeof text)&&std::strcmp(text,last_text)){
        std::snprintf(last_text,sizeof last_text,"%s",text);
        oui::Builder b=ui_builder();
        oui::app::on_text(text,b);
        text_updates.fetch_add(1,std::memory_order_relaxed);}
    // The chat feed, on the same beat, handed over only when it changed.
    static char chat[chat_limit];
    if(load_feed<chat_limit>("chat.bin",chat,sizeof chat)&&std::strcmp(chat,last_chat)){
        std::memcpy(last_chat,chat,std::strlen(chat)+1);
        oui::Builder b=ui_builder();
        oui::app::on_chat(chat,b);}
}
bool try_create(){
    if(create_attempts.fetch_add(1,std::memory_order_relaxed)>=create_attempt_limit)return false;
    // Kabuki-proven layer: our OWN scene added to Application.RootScene with
    // ScreenRenderOverlay - the Game container scene never renders our widgets.
    void* app=app_handle?fn<void*(*)(std::uint32_t)>(GcTarget)(app_handle):nullptr;
    if(!app){note("WIDGET no application instance yet");return false;}
    void* root_scene=nullptr;
    if(!prop_get_object(class_application,app,"RootScene",&root_scene)){note("WIDGET RootScene missing");return false;}
    std::uint32_t root_pin=fn<std::uint32_t(*)(void*,int)>(GcNew)(root_scene,1);
    void* scene=fn<void*(*)(void*,void*)>(ObjectNew)(domain,class_scene);
    if(!scene||!root_pin){note("WIDGET scene allocation failed");return false;}
    fn<void(*)(void*)>(ObjectInit)(scene);
    std::uint32_t scene_pin=fn<std::uint32_t(*)(void*,int)>(GcNew)(scene,1);
    if(!scene_pin){note("WIDGET scene pin failed");return false;}
    int yes=1,no=0;
    if(!prop_set_int(class_scene,scene,"Focusable",no)||
       !prop_set_int(class_scene,scene,"ScreenFixedTransform",yes)||
       !prop_set_int(class_scene,scene,"ScreenRenderOverlay",yes)){
        note("WIDGET scene flags failed");fn<void(*)(std::uint32_t)>(GcFree)(scene_pin);
        fn<void(*)(std::uint32_t)>(GcFree)(root_pin);return false;}
    void* root=nullptr;
    if(!prop_get_object(class_scene,scene,"RootWidget",&root)){note("WIDGET scene RootWidget missing");        fn<void(*)(std::uint32_t)>(GcFree)(scene_pin);fn<void(*)(std::uint32_t)>(GcFree)(root_pin);return false;}
    std::uint32_t root_widget_pin=fn<std::uint32_t(*)(void*,int)>(GcNew)(root,1);
    if(!root_widget_pin){note("WIDGET root widget pin failed");        fn<void(*)(std::uint32_t)>(GcFree)(scene_pin);fn<void(*)(std::uint32_t)>(GcFree)(root_pin);return false;}
    float screen=0;if(!prop_get_float(class_widget,root,"Width",screen)||screen<=1)screen=1920;
    ui_screen_w=screen;ui_screen_h=1080;
    // Handles publish before the app builds: engine_add_* resolves the scene
    // root through scene_root_handle.
    root_scene_handle=root_pin;scene_handle=scene_pin;scene_root_handle=root_widget_pin;

    // The application builds its UI through the oui API; the engine only
    // provides the scene and the Builder.
    oui::Builder builder=ui_builder();
    if(!oui::app::build(builder)){
        note("WIDGET app build refused");
        slots_release(); // anything the half-built UI created is never published
        fn<void(*)(std::uint32_t)>(GcFree)(root_widget_pin);fn<void(*)(std::uint32_t)>(GcFree)(scene_pin);
        fn<void(*)(std::uint32_t)>(GcFree)(root_pin);
        widgets_created.store(-1,std::memory_order_release);
        return false;}
    // Publish the scene. AddScene lives on the runtime class of the root scene
    // object (inherited), exactly like the reference.
    void* root_class=fn<void*(*)(void*)>(ObjectClass)(root_scene);
    Method* add_scene=method_inherited(root_class,"AddScene",1);
    if(!add_scene){note("WIDGET AddScene method missing");
        slots_release();
        fn<void(*)(std::uint32_t)>(GcFree)(root_widget_pin);fn<void(*)(std::uint32_t)>(GcFree)(scene_pin);
        fn<void(*)(std::uint32_t)>(GcFree)(root_pin);
        widgets_created.store(-1,std::memory_order_release);
        return false;}
    void* scene_args[1];scene_args[0]=scene;void* exception=nullptr;bool ok_invoke=false;
    invoke_ex(add_scene,root_scene,scene_args,ok_invoke,&exception);
    if(!ok_invoke){describe_exception("AddScene",exception);note("WIDGET AddScene failed");
        slots_release();
        fn<void(*)(std::uint32_t)>(GcFree)(root_widget_pin);fn<void(*)(std::uint32_t)>(GcFree)(scene_pin);
        fn<void(*)(std::uint32_t)>(GcFree)(root_pin);
        widgets_created.store(-1,std::memory_order_release);
        return false;}
    removal_requested=false;
    bool appended=false;(void)prop_get_bool(class_scene,scene,"IsAppended",&appended);
    widgets_created.store(1,std::memory_order_release);
    note("WIDGET scene added screen=%.0f appended=%d",screen,appended);
    return true;}
// 0 pending (scene removal queued / still appended), 1 done, -1 error.
// The reference tears the whole scene down via RemoveFromSuperScene and polls
// IsAppended across UI callbacks; per-widget RemoveFromParent cannot finish it.
int remove_widgets(){
    void* scene=scene_handle?fn<void*(*)(std::uint32_t)>(GcTarget)(scene_handle):nullptr;
    if(!scene){note("WIDGET removed (no scene)");return scene_handle?-1:1;}
    bool appended=false;
    if(!prop_get_bool(class_scene,scene,"IsAppended",&appended)){note("WIDGET IsAppended unreadable");return 0;}
    if(appended){
        if(!removal_requested){
            Method* remove=method_inherited(class_scene,"RemoveFromSuperScene",0);
            if(!remove){note("WIDGET RemoveFromSuperScene missing");return -1;}
            void* exception=nullptr;bool ok_invoke=false;
            invoke_ex(remove,scene,nullptr,ok_invoke,&exception);
            if(!ok_invoke){describe_exception("RemoveFromSuperScene",exception);return -1;}
            removal_requested=true;note("WIDGET scene removal requested");}
        return 0;} // still appended: next UI callback re-checks
    slots_release();
    fn<void(*)(std::uint32_t)>(GcFree)(scene_root_handle);scene_root_handle=0;
    fn<void(*)(std::uint32_t)>(GcFree)(scene_handle);scene_handle=0;
    fn<void(*)(std::uint32_t)>(GcFree)(root_scene_handle);root_scene_handle=0;
    if(app_handle){fn<void(*)(std::uint32_t)>(GcFree)(app_handle);app_handle=0;}
    note("WIDGET scene removed and handles freed");
    return 1;
}
// Focus test without a controller: focus-test.bin (8 bytes, a new value for each run, written over
// FTP). With the panel closed it holds the game as opening the panel does, and logs ShellUI's focus
// state before, after 1 s held, and 1 s after the release. Checked every 2 s on the UI thread.
std::uint64_t focus_test_seen=0,focus_test_at=0;bool focus_test_primed=false;int focus_test_phase=0;
void focus_test_tick(std::uint64_t tick){
    if(focus_test_phase==0){
        if(tick%120)return;
        std::uint64_t v=0;const bool have=read_file(worker_dir,"focus-test.bin",v);
        if(!focus_test_primed){focus_test_primed=true;focus_test_seen=have?v:0;return;} // an old file never runs
        if(!have||v==focus_test_seen||capture.load()||holding.load())return;
        focus_test_seen=v;note("FOCUSTEST %llu begin",(unsigned long long)v);log_focus_state("test-before");
        hold_game();focus_test_phase=1;focus_test_at=now_ms();return;}
    const std::uint64_t now=now_ms();
    if(focus_test_phase==1&&now-focus_test_at>=1000){log_focus_state("test-held");focus_test_phase=2;focus_test_at=now;}
    else if(focus_test_phase==2&&now-focus_test_at>=1000){
        if(!capture.load())release_game("focus test"); // the panel opened meanwhile: it keeps the hold
        focus_test_phase=3;focus_test_at=now;}
    else if(focus_test_phase==3&&now-focus_test_at>=1000){log_focus_state("test-after");note("FOCUSTEST end");focus_test_phase=0;}
}
void update_hook(Object* instance){
    Update prior=original.load(std::memory_order_acquire);if(prior)prior(instance);
    if(!enabled.load(std::memory_order_acquire))return;
    auto tick=updates.fetch_add(1,std::memory_order_relaxed)+1;
    if(!root_found.load(std::memory_order_acquire)&&scene_attempts.load()<3&&(tick==1||tick==61||tick==121))observe_scene();
    if(!draws(request.mode))return;
    // The Update callback's instance IS the Application; pin it once so scene
    // creation can ask it for RootScene (captured before the stop check only
    // while we may still build).
    if(!teardown.load(std::memory_order_acquire)&&!app_handle&&instance)
        app_handle=fn<std::uint32_t(*)(void*,int)>(GcNew)(instance,1);
    // Stop is checked first so no new widgets appear after a stop request, even
    // when creation never succeeded.
    if(teardown.load(std::memory_order_acquire)){
        // The controller and PUI's input events go back here, on the UI thread, before the
        // worker's own thread gets to it (its release_game is then a no-op).
        if(holding.load()){capture.store(false);release_pending.store(false);release_game("teardown");}
        int state=widget_removed.load(std::memory_order_relaxed);
        // 0: poll every callback (queued removal may take frames). -1 with live
        // scene handles: one bounded retry. 1: done.
        if(state==0){
            int progress=remove_widgets();
            if(progress!=0)widget_removed.store(progress,std::memory_order_release);}
        else if(state==-1&&!cleanup_retry_used&&scene_handle){
            cleanup_retry_used=true;
            widget_removed.store(remove_widgets(),std::memory_order_release);}
        return;}
    if(release_pending.load(std::memory_order_acquire)&&
       (!last_buttons.load(std::memory_order_relaxed)||now_ms()-release_pending_since.load(std::memory_order_relaxed)>1500)){
        release_pending.store(false);if(!capture.load())release_game("closed");}
    if(widgets_created.load(std::memory_order_acquire)<=0){
        if(tick>=create_delay_ticks&&create_attempts.load(std::memory_order_relaxed)<create_attempt_limit){
            if(try_create()&&widgets_created.load()>0)refresh_text();}
        return;}
    if((tick%text_period_ticks)==0)refresh_text();
    focus_test_tick(tick);
    oui::Builder builder=ui_builder();
    oui::app::on_tick(tick,builder);
    if(gesture_requested.exchange(false,std::memory_order_acq_rel)){
        oui::app::on_gesture(oui::Gesture::Chord,builder);
        note("GESTURE chords=%u",chords.load());}
#ifndef OVERLAY_APP_LAB
    if(holding.load()&&now_ms()-last_input_ms.load()>hold_idle_ms){
        // Nothing reached us for a while: maybe ShellUI sees no pad without focus. Close.
        release_game("idle");capture.store(false);oui::app::on_gesture(oui::Gesture::Chord,builder);}
#endif
    if(capture.load(std::memory_order_acquire)){
        float x=0,y=0;std::uint32_t bx=stick_x.load(std::memory_order_relaxed),by=stick_y.load(std::memory_order_relaxed);
        std::memcpy(&x,&bx,4);std::memcpy(&y,&by,4);
        oui::app::on_pad(pending_down.exchange(0,std::memory_order_acq_rel),x,y,builder);}
}
void note_share(std::uint64_t at){
    std::uint64_t prior=last_share_at.load(std::memory_order_relaxed);
    unsigned n=share_events.fetch_add(1,std::memory_order_relaxed)+1;
    if(prior&&at>=prior&&at-prior<=350)double_presses.fetch_add(1,std::memory_order_relaxed);
    last_share_at.store(at,std::memory_order_relaxed);
    if(n<=5||n%50==0)note("SHARE n=%u delta=%lldms buttons=%x",n,(long long)(prior?at-prior:0),
        last_buttons.load(std::memory_order_relaxed));
}
PadData pad_hook(int device){
    PadCall prior=pad_original.load(std::memory_order_acquire);
    PadData data{};
    if(prior)data=prior(device);
    if(!input_enabled.load(std::memory_order_acquire))return data;
    pad_polls.fetch_add(1,std::memory_order_relaxed);
    std::uint32_t buttons=data.buttons;
    last_buttons.store(buttons,std::memory_order_relaxed);
    // The L3+R3 chord is intentionally disabled: it fired by accident inside games (L3 and R3
    // are the sticks). Holding Options is the only way to open/close the panel now. bit_l3/bit_r3
    // stay defined because the captured pad below still excludes them. chord_held is now unused.
    (void)chord_held;
    if(buttons&bit_options){
        const std::uint64_t now=now_ms(),since=options_since.load(std::memory_order_relaxed);
        if(!since)options_since.store(now,std::memory_order_relaxed);
        else if(now-since>=options_hold_ms.load(std::memory_order_relaxed)&&!options_fired.exchange(true,std::memory_order_relaxed)){
            chords.fetch_add(1,std::memory_order_relaxed);
            gesture_requested.store(true,std::memory_order_release);}}
    else{options_since.store(0,std::memory_order_relaxed);options_fired.store(false,std::memory_order_relaxed);}
    if(capture.load(std::memory_order_acquire)){
        std::uint32_t down=data.down&~(bit_l3|bit_r3);
        // Held D-pad, Square, L1 and R1 repeat, as in the system's own menus and keyboard:
        // after 350 ms, every 60 ms. Per controller (the hook is called per device).
        {constexpr std::uint32_t repeat=0x1|0x2|0x4|0x8|0x10|0x400|0x800;
         static std::uint64_t held[8][12],last[8][12];
         const int d=device<0?0:device&7;const std::uint64_t now=now_ms();
         if(repeat_reset.exchange(false,std::memory_order_acq_rel)){std::memset(held,0,sizeof held);std::memset(last,0,sizeof last);}
         for(int i=0;i<12;i++){const std::uint32_t bit=1u<<i;if(!(repeat&bit))continue;
             if(!(buttons&bit)){held[d][i]=0;continue;}
             if(!held[d][i]){held[d][i]=last[d][i]=now;continue;}
             if(now-held[d][i]>=350&&now-last[d][i]>=60){last[d][i]=now;down|=bit|oui::app::kPadRepeat;}}}
        if(down){
            last_input_ms.store(now_ms(),std::memory_order_relaxed);
            pending_down.fetch_or(down,std::memory_order_acq_rel);
            // Calibration evidence: which bit each button is (only Cross, L3, R3 are known).
            if(pad_logged.fetch_add(1,std::memory_order_relaxed)<200)note("PAD down=%x",down);}
        std::uint32_t x,y;std::memcpy(&x,&data.lx,4);std::memcpy(&y,&data.ly,4);
        stick_x.store(x,std::memory_order_relaxed);stick_y.store(y,std::memory_order_relaxed);}
    if(holding.load(std::memory_order_acquire)){
        // ShellUI has the controller for our panel: its own menus get a quiet pad (Kabuki
        // swallows these events too). We read the presses above.
        PadData quiet{};quiet.skip=data.skip;return quiet;}
    return data;
}
void share_hook(void* event){
    if(ShareCall prior=share_original.load(std::memory_order_acquire))prior(event);
    if(!input_enabled.load(std::memory_order_acquire))return;
    note_share(now_ms());
}
bool resolve_update_methods(){
    void* pui=image("/system_ex/common_ex/lib/Sce.PlayStation.PUI.dll");
    void* app=image("/system_ex/common_ex/lib/Sce.Vsh.ShellUI.AppSystem.dll");
    Method* update=method(pui,"Sce.PlayStation.PUI","Application","Update",0);
    find_scene=method(app,"Sce.Vsh.ShellUI.AppSystem","LayerManager","FindContainerSceneByPath",1);
    root_getter=method(pui,"Sce.PlayStation.PUI.UI2","Scene","get_RootWidget",0);
    if(!update||!find_scene||!root_getter||!signature(update,true,0,kind_void)||
       !signature(find_scene,false,1,kind_class)||!signature(root_getter,true,0,kind_class)){
        note("REFUSED required methods/signature missing update=%p find=%p root=%p",update,find_scene,root_getter);return false;}
    if(draws(request.mode)){
        class_application=fn<void*(*)(void*,const char*,const char*)>(ClassFromName)(pui,"Sce.PlayStation.PUI","Application");
        class_scene=fn<void*(*)(void*,const char*,const char*)>(ClassFromName)(pui,"Sce.PlayStation.PUI.UI2","Scene");
        Method* root_scene_getter=class_application?fn<Method*(*)(void*,const char*,int)>(MethodFromName)(class_application,"get_RootScene",0):nullptr;
        class_widget=fn<void*(*)(void*,const char*,const char*)>(ClassFromName)(pui,"Sce.PlayStation.PUI.UI2","Widget");
        class_panel=fn<void*(*)(void*,const char*,const char*)>(ClassFromName)(pui,"Sce.PlayStation.PUI.UI2","Panel");
        class_label=fn<void*(*)(void*,const char*,const char*)>(ClassFromName)(pui,"Sce.PlayStation.PUI.UI2","Label");
        method_text_width=class_label?fn<Method*(*)(void*,const char*,int)>(MethodFromName)(class_label,"GetTextWidth",0):nullptr;
        class_font=fn<void*(*)(void*,const char*,const char*)>(ClassFromName)(pui,"Sce.PlayStation.PUI.UI2","UIFont");
        // Classes are validated before every MethodFromName: a null class is not a
        // safe lookup input in the real runtime, only in our fake.
        if(!class_widget||!class_panel||!class_label||!class_font||!class_application||!class_scene){
            note("REFUSED widget classes missing widget=%p panel=%p label=%p font=%p app=%p scene=%p",
                class_widget,class_panel,class_label,class_font,class_application,class_scene);return false;}
        if(!root_scene_getter||!signature(root_scene_getter,true,0,kind_class)){
            note("REFUSED Application.RootScene signature missing getter=%p",root_scene_getter);return false;}
        method_append=fn<Method*(*)(void*,const char*,int)>(MethodFromName)(class_widget,"AppendChild",1);
        method_find=fn<Method*(*)(void*,const char*,int)>(MethodFromName)(class_widget,"FindWidgetByName",1);
        Method* font_ctor=fn<Method*(*)(void*,const char*,int)>(MethodFromName)(class_font,".ctor",3);
        method_font_ctor=font_ctor;
        class_image=fn<void*(*)(void*,const char*,const char*)>(ClassFromName)(pui,"Sce.PlayStation.PUI.UI2","ImageBox");
        class_asset=fn<void*(*)(void*,const char*,const char*)>(ClassFromName)(pui,"Sce.PlayStation.PUI","ImageAsset");
        method_asset_ctor=class_asset?method_taking(class_asset,".ctor","System.String"):nullptr;
        describe_types();
        note("PICTURES image=%p asset=%p ctor=%p",class_image,class_asset,method_asset_ctor);
        Method* remove_scene=fn<Method*(*)(void*,const char*,int)>(MethodFromName)(class_scene,"RemoveFromSuperScene",0);
        if(!method_append||!font_ctor||!remove_scene||
           !signature(method_append,true,1,kind_void)||!signature(font_ctor,true,3,kind_void)||
           !signature(remove_scene,true,0,kind_void)){
            note("REFUSED widget methods/signature missing append=%p find=%p detach=%p font_ctor=%p",
                method_append,method_find,font_ctor);return false;}}
    void* entry=fn<void*(*)(void*)>(CompileMethod)(update);
    note("RESOLVED Update=%p FindContainerSceneByPath=%p RootWidget=%p",entry,find_scene,root_getter);
    if(entry){ // log-only evidence for the hook stage. Never read code bytes:
        // Mono JIT pages here are not data-readable (a memcpy at the entry
        // killed SceShellUI on console, 2026-11-02).
        auto query=fn<ProtectionQuery>(QueryProtection);
        void* lo=nullptr,*hi=nullptr;int prot=0;
        int qrc=query?query(entry,&lo,&hi,&prot):-999;
        note("HOOKDIAG entry=%p qrc=%d prot=%d lo=%p hi=%p",entry,qrc,prot,lo,hi);}
    resolved_update_entry=entry;
    return entry&&now_ms()<request.deadline_ms;
}
void hook_step(const char* text){note("HOOKSTEP %s",text);}
// The 16 bytes a hook found at its target, logged on refusal too: prepare_hook copies them
// (read permission first on exec-only pages) before it can refuse at the decode step, so a
// firmware's real prologue lands in worker.log instead of being guessed at. All zero when the
// refusal came before the copy (alignment or protection). For a jump thunk, also where it leads
// and that page's protection: a query only, no code is read there.
void note_hook(const char* what,const Hook& h){
    const std::uint8_t* b=h.before;
    note("PROLOGUE %s bytes=%02x%02x%02x%02x%02x%02x%02x%02x%02x%02x%02x%02x%02x%02x%02x%02x%s",what,
        b[0],b[1],b[2],b[3],b[4],b[5],b[6],b[7],b[8],b[9],b[10],b[11],b[12],b[13],b[14],b[15],
        h.thunk?" (jump thunk)":"");
    if(!h.thunk)return;
    auto query=fn<ProtectionQuery>(QueryProtection);
    void* lo=nullptr,*hi=nullptr;int prot=0;
    int qrc=query?query(h.trampoline,&lo,&hi,&prot):-999;
    note("HOOKDIAG %s thunk to=%p qrc=%d prot=%d lo=%p hi=%p",what,h.trampoline,qrc,prot,lo,hi);
}
bool prepare_update_hook(void* entry){
    auto query=fn<ProtectionQuery>(QueryProtection);
    note("HOOKSTEP prepare begin");
    if(!prepare_hook(update_hook_store,entry,reinterpret_cast<void*>(&update_hook),query,fn<MprotectCall>(TargetMprotect),fn<MmapCall>(TargetMmap),fn<MunmapCall>(TargetMunmap),hook_step)){
        note_hook("Update",update_hook_store);
        note("REFUSED Update alignment, permissions or relocatable prologue");return false;}
    note_hook("Update",update_hook_store);
    note("HOOKSTEP prepared %s len=%zu tramp=%p",update_hook_store.thunk?"thunk":"prologue",
        update_hook_store.thunk?std::size_t(14):native_patch_length(update_hook_store.before),update_hook_store.trampoline);
    original.store(reinterpret_cast<Update>(update_hook_store.trampoline),std::memory_order_release);
    note("HOOKSTEP install begin");
    if(!install_hook(update_hook_store,query)){note("REFUSED hook installation/protection restore");return false;}
    note("HOOKSTEP installed");
    return true;
}
bool install_pad_hook(){
    void* core=image("/system_ex/common_ex/lib/Sce.PlayStation.Core.dll");
    Method* get_data=method(core,"Sce.PlayStation.Core.Input","GamePad","GetData",1);
    if(!get_data||!signature(get_data,false,1,kind_valuetype)){
        note("REFUSED GamePad.GetData missing for toggle");return false;}
    void* pad_entry=fn<void*(*)(void*)>(CompileMethod)(get_data);
    if(!pad_entry||now_ms()>=request.deadline_ms)return false;
    auto query=fn<ProtectionQuery>(QueryProtection);
    if(!prepare_hook(pad_hook_store,pad_entry,reinterpret_cast<void*>(&pad_hook),query,
                     fn<MprotectCall>(TargetMprotect),fn<MmapCall>(TargetMmap),fn<MunmapCall>(TargetMunmap))){
        note_hook("GamePad.GetData",pad_hook_store);
        note("REFUSED pad hook preparation");return false;}
    note_hook("GamePad.GetData",pad_hook_store);
    pad_original.store(reinterpret_cast<PadCall>(pad_hook_store.trampoline),std::memory_order_release);
    if(!install_hook(pad_hook_store,query)){note("REFUSED pad hook installation");return false;}
    return true;
}
bool resolve_input_methods(){
    void* core=image("/system_ex/common_ex/lib/Sce.PlayStation.Core.dll");
    void* capture=image("/system_ex/common_ex/lib/Sce.Vsh.ShellUI.CaptureMenu.dll");
    Method* get_data=method(core,"Sce.PlayStation.Core.Input","GamePad","GetData",1);
    Method* on_share=method(capture,"Sce.Vsh.ShellUI.CaptureMenu","EventManager","OnShareButton",1);
    if(!get_data||!on_share||!signature(get_data,false,1,kind_valuetype)||!signature(on_share,false,1,kind_void)){
        note("REFUSED input methods/signature missing get=%p share=%p",get_data,on_share);return false;}
    void* pad_entry=fn<void*(*)(void*)>(CompileMethod)(get_data);
    void* share_entry=fn<void*(*)(void*)>(CompileMethod)(on_share);
    note("RESOLVED GamePad.GetData=%p EventManager.OnShareButton=%p",pad_entry,share_entry);
    if(!pad_entry||!share_entry||now_ms()>=request.deadline_ms)return false;
    auto query=fn<ProtectionQuery>(QueryProtection);
    if(!prepare_hook(pad_hook_store,pad_entry,reinterpret_cast<void*>(&pad_hook),query,fn<MprotectCall>(TargetMprotect),fn<MmapCall>(TargetMmap),fn<MunmapCall>(TargetMunmap),hook_step)||
       !prepare_hook(share_hook_store,share_entry,reinterpret_cast<void*>(&share_hook),query,fn<MprotectCall>(TargetMprotect),fn<MmapCall>(TargetMmap),fn<MunmapCall>(TargetMunmap),hook_step)){
        note("REFUSED input hook preparation");return false;}
    pad_original.store(reinterpret_cast<PadCall>(pad_hook_store.trampoline),std::memory_order_release);
    share_original.store(reinterpret_cast<ShareCall>(share_hook_store.trampoline),std::memory_order_release);
    if(!install_hook(pad_hook_store,query)||!install_hook(share_hook_store,query)){
        note("REFUSED input hook installation");return false;}
    input_enabled.store(true,std::memory_order_release);
    return true;
}
void publish(State state){
    Status s;s.token=request.token;s.at_ms=now_ms();s.state=state;s.updates=updates.load();
    s.scene_attempts=scene_attempts.load();s.game_found=game_found.load();s.root_found=root_found.load();
    s.hook_installed=(update_hook_store.was_installed?1:0)+(pad_hook_store.was_installed?1:0)+(share_hook_store.was_installed?1:0);
    s.hook_removed=(update_hook_store.was_installed&&!update_hook_store.installed?1:0)+
        (pad_hook_store.was_installed&&!pad_hook_store.installed?1:0)+
        (share_hook_store.was_installed&&!share_hook_store.installed?1:0);
    s.widgets_created=widgets_created.load();s.widget_removed=widget_removed.load();
    s.create_attempts=create_attempts.load();s.text_updates=text_updates.load();
    s.pad_polls=pad_polls.load();s.share_events=share_events.load();s.chords=chords.load();
    s.double_presses=double_presses.load();s.last_buttons=last_buttons.load();
    // status.bin is the in-game overlay's: the core reads it to know whether the overlay runs. The voice
    // worker lives beside it in the same ShellUI for hours; in status.bin it made a dead overlay look alive
    // (2026-12-02: no reload, Settings said "running"), so it reports in its own file.
    (void)write_file(worker_dir,request.mode==Mode::AudioRelay?"audio-status.bin":"status.bin",s);
}
// Mode::AudioTest only: no Mono, no hooking, nothing shared with the rest
// of this file. Just sceAudioOut from inside SceShellUI's own process, to
// see whether it plays on, or is muted the moment a game takes the
// console's audio/video ownership the way the app's own AudioOut is
// (measured 2026-11-22: the app's sound stops the instant AvControl hands
// AudioOut/VideoOut to another pid, and comes back when it regains focus).
State run_audio_test(){
    publish(State::Observing);
    const auto init=fn<AudioOutInitCall>(AudioOutInit);
    const auto open=fn<AudioOutOpenCall>(AudioOutOpen);
    const auto output=fn<AudioOutOutputCall>(AudioOutOutput);
    const auto close=fn<AudioOutCloseCall>(AudioOutClose);
    const int init_rc=init();
    note("AUDIOTEST init rc=0x%08x",unsigned(init_rc));
    if(init_rc!=0&&init_rc!=static_cast<int>(0x8026000e)){publish(State::Failed);return State::Failed;}
    const int handle=open(0xff,0,0,256,48000,1);
    note("AUDIOTEST open rc=0x%08x",unsigned(handle));
    if(handle<0){publish(State::Failed);return State::Failed;}
    alignas(64) std::int16_t grain[256*2];
    double phase=0.0;constexpr double freq=880.0,rate=48000.0;
    int writes=0,errors=0;
    const std::uint64_t until=now_ms()+60000;
    while(now_ms()<until){
        for(int i=0;i<256;i++){
            const std::int16_t s=std::int16_t(std::sin(phase)*12000.0);
            grain[i*2]=s;grain[i*2+1]=s;phase+=2.0*3.14159265358979*freq/rate;
        }
        const int rc=output(handle,grain);++writes;
        if(rc<0){++errors;if(errors<=5||errors%100==0)note("AUDIOTEST write #%d rc=0x%08x",writes,unsigned(rc));}
        if(writes%200==0){note("AUDIOTEST writes=%d errors=%d",writes,errors);publish(State::Observing);}
        std::uint64_t stop=0;if(read_file(worker_dir,"stop.bin",stop)&&stop==request.token)break;
    }
    output(handle,nullptr);close(handle);
    note("AUDIOTEST done writes=%d errors=%d",writes,errors);
    const State result=errors==0&&writes>0?State::Passed:State::Failed;
    publish(result);return result;
}
// Mode::AudioRelay only: like run_audio_test(), but the source is real voice
// PCM piped from the app over a loopback socket (platform/ps5/audio_relay.hpp),
// not a generated tone. Runs for as long as that connection stays up (the
// app closing it, or stop.bin, end it cleanly), bounded by a safety ceiling.
// The core's key (src/core_key.h): 64 hex characters the core writes next to the app
// (/app0 on the app side). Whether SceShellUI sees that real path is one of the things this
// lab measures; the key is never logged, only whether and from where it was read.
bool read_core_key(char out[64],bool verbose){
    static constexpr const char* paths[]={
        // ShellUI's /data is not the one the app and the core see (measured 2026-11-23: ENOENT on
        // /data/homebrew/PPSA99073/control.key), but its /user/data is the real partition (the
        // overlay's own log and chat files live there). The edition's own folder only: the CI
        // refuses any binary that names the stock one.
        "/user/data/homebrew/PPSA99073/control.key",
        "/data/homebrew/PPSA99073/control.key",
        "/app0/control.key",
    };
    for(const char* p:paths){
        FILE* f=std::fopen(p,"rb");
        if(!f){if(verbose)note("AUDIODIRECT key %s open errno=%d",p,errno);continue;}
        char buf[65]{};const std::size_t got=std::fread(buf,1,64,f);
        const int extra=std::fgetc(f);std::fclose(f);
        if(verbose)note("AUDIODIRECT key %s read %zu bytes trailing=%s",p,got,extra==EOF?"none":"some");
        if(got==64){std::memcpy(out,buf,64);return true;}
    }
    return false;
}
// Connects to the core's tap listener (src/voice_audio.c VAU_TAP_PORT) and sends the key.
int connect_tap(const char key[64]){
    constexpr std::uint16_t tap_port=9044;
    const int fd=socket(AF_INET,SOCK_STREAM,0);if(fd<0)return -1;
#ifdef SO_NOSIGPIPE
    {const int one=1;setsockopt(fd,SOL_SOCKET,SO_NOSIGPIPE,&one,sizeof one);} // never let a dead peer SIGPIPE SceShellUI
#endif
    // Without TCP_NODELAY, Nagle holds each 512-byte mic grain until the core's delayed ACK (~100 ms) lets it go whenever the
    // core has nothing to send back (nobody talking): the mic reached the core in 100 ms bursts, which its 80 ms lag guard
    // cut to 40% and replayed at double speed ("silence, then the sentence sped up"; measured 2026-11-23, 143872 samples
    // dropped in one 5 s window while the worker was reading the mic at exactly real time).
    {const int one=1;setsockopt(fd,IPPROTO_TCP,TCP_NODELAY,&one,sizeof one);}
    sockaddr_in a{};a.sin_family=AF_INET;a.sin_port=htons(tap_port);a.sin_addr.s_addr=htonl(INADDR_LOOPBACK);
    if(connect(fd,reinterpret_cast<sockaddr*>(&a),sizeof a)!=0){close(fd);return -1;}
    // The key, then "TAP2" in the same write: a v2 client is never replaced by an older worker's reconnects.
    char hello[68];std::memcpy(hello,key,64);std::memcpy(hello+64,"TAP2",4);
    if(send(fd,hello,sizeof hello,0)!=ssize_t(sizeof hello)){close(fd);return -1;}
    const int flags=fcntl(fd,F_GETFL,0);fcntl(fd,F_SETFL,flags|O_NONBLOCK);
    return fd;
}
// Mode::AudioRelay, preferred path: the voice PCM comes straight from the core's tap
// listener, so nothing depends on the app, which the console suspends when a real game
// launches (measured 2026-11-23: the app-fed relay died at that instant). The output is
// this worker's own sceAudioOut inside SceShellUI, which keeps playing under a game's AV
// focus. Reconnects by itself (core restart, key change) once a second.
State run_audio_direct(char key[64]){
    publish(State::Observing);
    const auto init=fn<AudioOutInitCall>(AudioOutInit);
    const auto open=fn<AudioOutOpenCall>(AudioOutOpen);
    const auto output=fn<AudioOutOutputCall>(AudioOutOutput);
    const auto close_out=fn<AudioOutCloseCall>(AudioOutClose);
    const int init_rc=init();
    note("AUDIODIRECT init rc=0x%08x",unsigned(init_rc));
    if(init_rc!=0&&init_rc!=static_cast<int>(0x8026000e)){publish(State::Failed);return State::Failed;}
    // The microphone, captured inside ShellUI (type 0, 48 kHz, S16 mono, grain 256, the app's own arguments):
    // the console kills the app when a game launches, and the app was the only thing that captured it. It is
    // opened only while the core says the app is not delivering one (the marker file `tap-mic`, which the
    // core creates and removes), so it never competes with the app's own capture in the call screen or the
    // PS menu; an empty file `no-mic` next to worker.log turns the whole thing off.
    int mic=-1;std::uint64_t mic_reads=0,mic_errors=0,mic_sent=0,next_mic_check=0,mic_open_fails=0;
    int mic_peak=0;double mic_sq=0;std::uint64_t mic_n=0;
    auto file_exists=[&](const char* name){
        char fp[256];if(!path(fp,sizeof fp,worker_dir,name))return false;
        FILE* ff=std::fopen(fp,"rb");if(!ff)return false;std::fclose(ff);return true;};
    auto open_mic=[&]()->int{
        if(!(request.functions[AudioInOpen]&&request.functions[AudioInInput]&&request.functions[AudioInClose])){
            if(mic_open_fails++==0)note("AUDIOIN functions MISSING (libSceAudioIn not loaded in ShellUI?)");
            return -1;}
        int user=-1;
        if(request.functions[UserGetForegroundUser]){
            int u=-1;const int rc=fn<UserForegroundCall>(UserGetForegroundUser)(&u);
            if(rc==0)user=u;}
        const int users[2]={user,0xff};
        for(int u:users){
            if(u<0)continue;
            const int h=fn<AudioInOpenCall>(AudioInOpen)(u,0,0,256,48000,1);
            if(h>=0){note("AUDIOIN open user=0x%x handle=0x%x",unsigned(u),unsigned(h));return h;}
            if(mic_open_fails<3||mic_open_fails%120==0)note("AUDIOIN open user=0x%x rc=0x%08x",unsigned(u),unsigned(h));
        }
        ++mic_open_fails;return -1;
    };
    // Which output port plays the call (console, 13.60, 2026-11-24):
    // - the foreground user's PERSONAL port (type 3), the default: with "Output to headphones: chat
    //   audio" the voices go to the headset while the game stays on the TV, in a game and in the app;
    // - the system user's MAIN port (0), the fallback: it plays under any app, but the console takes it
    //   for game audio (with "chat audio" the voices went to the TV);
    // - the user's VOICE port (2): headset too, but silent as soon as an app is in front.
    // An empty file next to worker.log picks one: `audio-port-main` or `audio-port-voice`.
    int handle=-1;
    {
        int user=-1;
        if(request.functions[UserGetForegroundUser]){
            int u=-1;if(fn<UserForegroundCall>(UserGetForegroundUser)(&u)==0)user=u;}
        const int wanted=file_exists("audio-port-main")?0:file_exists("audio-port-voice")?2:3;
        struct Port{int user,type;const char* name;};
        const Port ports[2]={{user,wanted,wanted==3?"personal":wanted==2?"voice":"main"},{0xff,0,"main"}};
        for(const Port& p:ports){
            if(p.user<0||(p.type==0&&p.user!=0xff))continue; // MAIN is opened for the system user
            handle=open(p.user,p.type,0,256,48000,1);
            note("AUDIODIRECT open %s user=0x%x rc=0x%08x",p.name,unsigned(p.user),unsigned(handle));
            if(handle>=0)break;}
    }
    if(handle<0){publish(State::Failed);return State::Failed;}
    alignas(64) std::int16_t mic_grain[256];
    int fd=-1;std::uint64_t next_try=0,last_data=0,connects=0;
    static std::uint8_t pending[32768];std::size_t pending_len=0; // ~170 ms of stereo, off the thread stack
    alignas(64) std::int16_t grain[256*2];
    int writes=0,errors=0;std::uint64_t recv_bytes=0;
    const std::uint64_t began=now_ms();
    const std::uint64_t until=began+86300000; // 24 h, under request.deadline_ms (parent.cpp); the core relaunches a dead worker
    auto play_grain=[&]{
        const int rc=output(handle,grain);++writes;
        if(rc<0){++errors;if(errors<=5||errors%100==0)note("AUDIODIRECT write #%d rc=0x%08x",writes,unsigned(rc));}
        if(writes%200==0){
            note("AUDIODIRECT writes=%d errors=%d recv_bytes=%llu connects=%llu",writes,errors,
                 static_cast<unsigned long long>(recv_bytes),static_cast<unsigned long long>(connects));
            publish(State::Observing);}
    };
    // One grain of playback and one grain of mic per pass, never a burst of either: AudioOut and AudioIn each
    // block for one 5.33 ms grain, and the old "play everything that arrived" loop spent ~20 ms in playback per
    // core frame, so the mic was read at ~30% of real time and reached the core crackling and cut
    // (measured 2026-11-23: 28 KB/s of the 96 KB/s a 48 kHz S16 mono mic makes).
    std::uint64_t last_stop_check=0;
    std::uint64_t pass_max=0,slow_passes=0,send_eagain=0,dropped_bytes=0,compressed=0; // timing evidence, logged with the mic level
    bool compressing=false;
    double resample_phase=0.0; // carried across compressing grains so the boundary never steps (no crackle)
    std::uint64_t last_beat=0,fail_streak=0;
    // Playback queue marks (bytes of stereo S16): the console's audio clock runs 0.5-1.3 % slower than the
    // core's 20 ms mix clock (measured 2026-11-23: the queue sat at its 32 KB cap and dropped 2-3 grains a
    // second, each drop a click), so above kHigh the next grains are time-compressed by 1.6 % until the queue
    // is under kLow again; kHardCap only guards against a stall.
    constexpr std::size_t kHardCap=16384,kHigh=8192,kLow=6144;
    while(now_ms()<until){
        const std::uint64_t now=now_ms();
        const std::uint64_t pass_began=now;
        if(now-last_stop_check>1000){ // an empty marker file `stop-audio` ends this worker (it holds the lock until then)
            last_stop_check=now;
            char sp[256];FILE* sf=path(sp,sizeof sp,worker_dir,"stop-audio")?std::fopen(sp,"rb"):nullptr;
            if(sf){std::fclose(sf);note("AUDIODIRECT stop-audio marker found: ending");break;}
        }
        if(now-last_beat>2000){ // a heartbeat the core looks at (src/overlay.c): a stale one gets the worker launched again
            last_beat=now;
            char hp[256];FILE* hf=path(hp,sizeof hp,worker_dir,"audio-alive")?std::fopen(hp,"wb"):nullptr;
            if(hf){std::fputc('1',hf);std::fclose(hf);}
        }
        if(now>=next_mic_check){ // follow the core's `tap-mic` marker: the mic is ours only while the app has none
            next_mic_check=now+(mic>=0?500:1000);
            const bool wanted=file_exists("tap-mic")&&!file_exists("no-mic");
            if(wanted&&mic<0)mic=open_mic();
            else if(!wanted&&mic>=0){fn<AudioInCloseCall>(AudioInClose)(mic);mic=-1;note("AUDIOIN closed (the app delivers its own mic again)");}
        }
        if(fd<0&&now>=next_try){
            // The core may not be running (app closed): retry every second at first, then every 5 s, and
            // keep the log quiet (the first few failures, then one in 60).
            next_try=now+(fail_streak<10?1000:5000);
            char current[64];
            const bool verbose=fail_streak<3||fail_streak%60==0;
            if(read_core_key(current,verbose))std::memcpy(key,current,64); // the key is per boot: re-read it
            fd=connect_tap(key);
            ++connects;
            if(fd>=0){fail_streak=0;note("AUDIODIRECT tap connect ok (attempt %llu)",static_cast<unsigned long long>(connects));}
            else{++fail_streak;if(verbose)note("AUDIODIRECT tap connect failed (streak %llu)",static_cast<unsigned long long>(fail_streak));}
            pending_len=0;
        }
        if(fd>=0){
            std::uint8_t buf[4096];
            const ssize_t got=recv(fd,buf,sizeof buf,MSG_DONTWAIT);
            if(got==0||(got<0&&errno!=EAGAIN&&errno!=EWOULDBLOCK)){
                note("AUDIODIRECT tap closed rc=%zd errno=%d",got,errno);close(fd);fd=-1;next_try=now+500;
            } else if(got>0){
                recv_bytes+=std::uint64_t(got);last_data=now;
                if(pending_len+std::size_t(got)>kHardCap){ // far behind: the oldest whole grains go, frames stay aligned
                    std::size_t drop=pending_len+std::size_t(got)-kHardCap;
                    drop=(drop+sizeof grain-1)/sizeof grain*sizeof grain;
                    if(drop>pending_len)drop=pending_len;
                    dropped_bytes+=drop;
                    std::memmove(pending,pending+drop,pending_len-drop);pending_len-=drop;
                }
                std::memcpy(pending+pending_len,buf,std::size_t(got));pending_len+=std::size_t(got);
            }
        }
        bool busy=false;
        if(pending_len>=sizeof grain){
            if(pending_len>kHigh)compressing=true;else if(pending_len<kLow)compressing=false;
            if(compressing&&pending_len>=262*4){
                // Drain 1.6 % faster by resampling 260 input frames into this grain's 256, but carry the
                // fractional read phase across grains (resample_phase). The old code reset the phase to 0
                // every grain, so each grain boundary was a tiny step -- a steady ~187 Hz crackle while the
                // queue stayed full (many speakers / someone loud = continuous audio). Linear interpolation.
                alignas(64) std::int16_t src[262*2];
                std::memcpy(src,pending,262*4); // 262 frames: enough look-ahead for the carried phase
                double pos=resample_phase;
                for(int j=0;j<256;j++){
                    const int i0=int(pos);const double fr=pos-double(i0);
                    for(int c=0;c<2;c++){
                        const double a=src[i0*2+c],b=src[(i0+1)*2+c];
                        grain[j*2+c]=std::int16_t(a+(b-a)*fr);
                    }
                    pos+=260.0/256.0;
                }
                const std::size_t consumed=std::size_t(pos); // whole input frames used this grain (~260)
                resample_phase=pos-double(consumed);          // keep the fraction for the next grain
                std::memmove(pending,pending+consumed*4,pending_len-consumed*4);pending_len-=consumed*4;++compressed;
            } else {
                resample_phase=0.0; // not compressing: a whole grain is copied as-is, the phase does not carry
                std::memcpy(grain,pending,sizeof grain);
                std::memmove(pending,pending+sizeof grain,pending_len-sizeof grain);pending_len-=sizeof grain;
            }
            play_grain();busy=true;
        } else if(pending_len>0&&now-last_data>40){
            // Idle: the last partial grain of a burst of speech is padded with silence and played
            // rather than left to be glued onto the start of the next one.
            std::memset(grain,0,sizeof grain);std::memcpy(grain,pending,pending_len);pending_len=0;play_grain();busy=true;
        }
        if(mic>=0){ // blocks for one 5.33 ms grain (usually already waiting after the playback call)
            const int rc=fn<AudioInInputCall>(AudioInInput)(mic,mic_grain);++mic_reads;
            if(rc<0){
                ++mic_errors;
                if(mic_errors<=5||mic_errors%200==0){
                    note("AUDIOIN read #%llu rc=0x%08x",static_cast<unsigned long long>(mic_reads),unsigned(rc));
                }
                usleep(5000);
            } else {
                busy=true;
                for(int i=0;i<256;i++){const int a=mic_grain[i]<0?-int(mic_grain[i]):int(mic_grain[i]);
                    if(a>mic_peak)mic_peak=a;mic_sq+=double(mic_grain[i])*double(mic_grain[i]);}
                mic_n+=256;
                // Forward the grain to the core over the same socket (the core only uses it while the app
                // is not delivering its own mic). Best effort: never blocks, a lost grain is a 5 ms gap.
                if(fd>=0){
                    const ssize_t sent=send(fd,mic_grain,sizeof mic_grain,MSG_DONTWAIT);
                    if(sent>0&&sent<ssize_t(sizeof mic_grain))note("AUDIOIN partial send %zd",sent);
                    else if(sent>0)mic_sent+=std::uint64_t(sent);
                    else if(sent<0&&(errno==EAGAIN||errno==EWOULDBLOCK))++send_eagain;
                }
            }
            if(mic_reads%200==0){
                const double rms=mic_n?std::sqrt(mic_sq/double(mic_n)):0.0;
                note("AUDIOIN reads=%llu errors=%llu peak=%d rms=%d sent=%llu passmax=%llums slow=%llu eagain=%llu dropped=%llu comp=%llu pending=%zu",
                     static_cast<unsigned long long>(mic_reads),static_cast<unsigned long long>(mic_errors),mic_peak,int(rms),
                     static_cast<unsigned long long>(mic_sent),static_cast<unsigned long long>(pass_max),
                     static_cast<unsigned long long>(slow_passes),static_cast<unsigned long long>(send_eagain),
                     static_cast<unsigned long long>(dropped_bytes),static_cast<unsigned long long>(compressed),pending_len);
                mic_peak=0;mic_sq=0;mic_n=0;pass_max=0;}
        }
        {const std::uint64_t took=now_ms()-pass_began;if(took>pass_max)pass_max=took;if(took>15)++slow_passes;}
        if(!busy)usleep(fd>=0?4000:(mic>=0?4000:100000)); // nothing to play or capture right now; do not spin
    }
    if(fd>=0)close(fd);
    if(mic>=0)fn<AudioInCloseCall>(AudioInClose)(mic);
    output(handle,nullptr);close_out(handle);
    note("AUDIODIRECT done writes=%d errors=%d recv_bytes=%llu elapsed_ms=%llu",writes,errors,
         static_cast<unsigned long long>(recv_bytes),static_cast<unsigned long long>(now_ms()-began));
    const State result=writes>0?State::Passed:State::Failed;
    publish(result);return result;
}
State run_audio_relay(){
    {char key[64]{};
     // Always the direct path now: the core may not be running yet (the worker is launched by the core
     // itself, or by hand), and run_audio_direct() re-reads the key at every connection attempt.
     (void)read_core_key(key,true);
     return run_audio_direct(key);}
    publish(State::Observing);
    // Fixed and known to both ends at compile time (app/src/platform/ps5/
    // audio_relay.hpp hardcodes the same value): no file handoff, which is
    // what kept failing (measured 2026-11-22, several different ways,
    // across both /data/... and /user/data/...: this worker's sandbox and
    // the app's do not agree on a single path one can write and the other
    // read). Loopback-only, single-user console: an unauthenticated local
    // connection is an acceptable trade for not depending on that agreement.
    constexpr std::uint16_t port=9043;
    const int fd=socket(AF_INET,SOCK_STREAM,0);
    note("AUDIORELAY socket fd=%d errno=%d",fd,errno);
    if(fd<0){publish(State::Failed);return State::Failed;}
    sockaddr_in a{};a.sin_family=AF_INET;a.sin_port=htons(port);a.sin_addr.s_addr=htonl(INADDR_LOOPBACK);
    const int connect_rc=connect(fd,reinterpret_cast<sockaddr*>(&a),sizeof a);
    note("AUDIORELAY connect port=%u rc=%d errno=%d",unsigned(port),connect_rc,errno);
    if(connect_rc!=0){close(fd);publish(State::Failed);return State::Failed;}
    const int flags=fcntl(fd,F_GETFL,0);fcntl(fd,F_SETFL,flags|O_NONBLOCK);

    const auto init=fn<AudioOutInitCall>(AudioOutInit);
    const auto open=fn<AudioOutOpenCall>(AudioOutOpen);
    const auto output=fn<AudioOutOutputCall>(AudioOutOutput);
    const auto close_out=fn<AudioOutCloseCall>(AudioOutClose);
    const int init_rc=init();
    note("AUDIORELAY init rc=0x%08x",unsigned(init_rc));
    if(init_rc!=0&&init_rc!=static_cast<int>(0x8026000e)){close(fd);publish(State::Failed);return State::Failed;}
    const int handle=open(0xff,0,0,256,48000,1);
    note("AUDIORELAY open rc=0x%08x",unsigned(handle));
    if(handle<0){close(fd);publish(State::Failed);return State::Failed;}

    std::uint8_t pending[4096];std::size_t pending_len=0;
    alignas(64) std::int16_t grain[256*2];
    int writes=0,errors=0;std::uint64_t recv_bytes=0;
    const std::uint64_t began=now_ms();
    const std::uint64_t until=began+570000; // under the loader's deadline
    bool link_closed=false;
    const char* reason="until elapsed";
    // Not stop.bin: measured 2026-11-22 that the external loader process
    // (outside ShellUI, forked by parent.cpp's main()) reliably dies within
    // ~150 ms of starting, for every mode, AudioTest included -- it just
    // never mattered before, because run_audio_test()'s loop never checks
    // stop.bin at all and keeps going regardless, independently, inside
    // ShellUI. This loop used to check it too, and that is what was cutting
    // every relay off almost immediately, long before the app's own side
    // even finished dialing in. Left unsolved: why the loader dies that
    // fast; nothing here or in parent.cpp sends it a signal that early.
    while(!link_closed&&now_ms()<until){
        std::uint8_t buf[4096];
        const ssize_t got=recv(fd,buf,sizeof buf,MSG_DONTWAIT);
        if(got==0||(got<0&&errno!=EAGAIN&&errno!=EWOULDBLOCK)){
            note("AUDIORELAY connection closed rc=%zd errno=%d",got,errno);link_closed=true;reason="recv closed/error";break;}
        if(got>0){
            recv_bytes+=std::uint64_t(got);
            std::size_t at=0;
            while(at<std::size_t(got)){
                const std::size_t take=std::min(std::size_t(got)-at,sizeof pending-pending_len);
                std::memcpy(pending+pending_len,buf+at,take);pending_len+=take;at+=take;
                while(pending_len>=sizeof grain){
                    std::memcpy(grain,pending,sizeof grain);
                    std::memmove(pending,pending+sizeof grain,pending_len-sizeof grain);pending_len-=sizeof grain;
                    const int rc=output(handle,grain);++writes;
                    if(rc<0){++errors;if(errors<=5||errors%100==0)note("AUDIORELAY write #%d rc=0x%08x",writes,unsigned(rc));}
                    if(writes%200==0){
                        note("AUDIORELAY writes=%d errors=%d recv_bytes=%llu",writes,errors,
                             static_cast<unsigned long long>(recv_bytes));
                        publish(State::Observing);}
                }
            }
        } else {
            usleep(2000); // nothing waiting right now; do not spin
        }
    }
    output(handle,nullptr);close_out(handle);close(fd);
    note("AUDIORELAY done writes=%d errors=%d recv_bytes=%llu elapsed_ms=%llu reason=%s",writes,errors,
         static_cast<unsigned long long>(recv_bytes),static_cast<unsigned long long>(now_ms()-began),reason);
    const State result=writes>0?State::Passed:State::Failed;
    publish(result);return result;
}
// Mode::PartyProbe only: read-only (no hooking, no AudioOut). The PS5's
// own Party/mute tile in Game Base/Control Center survives a game taking
// focus, for any third-party title's own voice chat, not just PSN's --
// if that is a local, generic registration (not something tied to PSN
// network infra this console cannot reach), finding which assembly
// implements it is the first step toward using it for voice playback too.
// "Game Base" is the console's own name for that hub (Parties, Messages,
// Activities, Friends), per the user 2026-11-23.
bool probe_party_assemblies(){
    static constexpr const char* candidates[]={
        "/system_ex/common_ex/lib/Sce.Vsh.ShellUI.GameBase.dll",
        "/system_ex/common_ex/lib/Sce.Vsh.GameBase.dll",
        "/system_ex/common_ex/lib/Sce.Vsh.ShellUI.Party.dll",
        "/system_ex/common_ex/lib/Sce.Vsh.Party.dll",
        "/system_ex/common_ex/lib/Sce.Vsh.Np.Party.dll",
        "/system_ex/common_ex/lib/Sce.Np.Party.dll",
        "/system_ex/common_ex/lib/Sce.Vsh.ShellUI.ControlCenter.dll",
        "/system_ex/common_ex/lib/Sce.Vsh.ControlCenter.dll",
        "/system_ex/common_ex/lib/Sce.Vsh.ShellUI.QuickMenu.dll",
        "/system_ex/common_ex/lib/Sce.Vsh.ShellUI.Communication.dll",
        "/system_ex/common_ex/lib/Sce.Vsh.ShellUI.Notification.dll",
        "/system_ex/common_ex/lib/Sce.Vsh.ShellUI.Toast.dll",
        "/system_ex/common_ex/lib/Sce.Vsh.ShellUI.SystemUI.dll",
        "/system_ex/common_ex/lib/Sce.Vsh.ShellUI.Friend.dll",
        "/system_ex/common_ex/lib/Sce.Vsh.ShellUI.Friends.dll",
    };
    bool any=false;
    for(const char* path:candidates){
        void* img=image(path);
        note("PARTYPROBE %s -> %s",path,img?"FOUND":"missing");
        any|=img!=nullptr;
    }
    return any;
}
State run(){
    if(request.mode==Mode::AudioTest)return run_audio_test();
    if(request.mode==Mode::AudioRelay)return run_audio_relay();
    domain=fn<void*(*)()>(RootDomain)();if(!domain){note("REFUSED root domain missing");return State::Refused;}
    void* thread=fn<void*(*)(void*)>(ThreadAttach)(domain);if(!thread){note("REFUSED Mono thread attach");return State::Refused;}
    State result=State::Refused;
    do {
        if(request.mode==Mode::PartyProbe){result=probe_party_assemblies()?State::Resolved:State::Failed;break;}
        if(request.mode==Mode::Input){
            if(!resolve_input_methods())break;
            note("OBSERVING pad and share for at most60seconds; pure pass-through, no button changes");
        } else {
            void* entry=nullptr;
            if(!resolve_update_methods()||!(entry=resolved_update_entry))break;
            if(request.mode==Mode::Resolve){result=State::Resolved;break;}
            if(!prepare_update_hook(entry))break;
            enabled.store(true,std::memory_order_release);
            if(draws(request.mode)&&install_pad_hook())
                input_enabled.store(true,std::memory_order_release);
            note("OBSERVING Update%s for %s; %s",
                draws(request.mode)?" plus the app's widgets":"",
                request.mode==Mode::Service?"as long as the loader's keepalive is fresh":
                request.mode==Mode::Widget?"at most 60 seconds":"at most 8 seconds",
                draws(request.mode)?"widgets removed on stop or deadline":"no widgets, pad hooks or focus calls");
        }
        auto deadline=now_ms()+(request.mode==Mode::Widget||request.mode==Mode::Input?60000:8000);
        if(deadline>request.deadline_ms)deadline=request.deadline_ms;
        const std::uint64_t began=now_ms();
        for(;;){
            std::uint64_t stop=0;if(read_file(worker_dir,"stop.bin",stop)&&stop==request.token)break;
            if(request.mode==Mode::Service){
                // No fixed end: the loader's heartbeat keeps it. A stale or foreign one
                // (the loader is gone) ends it, after a grace for the first beat.
                Keepalive k;const std::uint64_t now=now_ms();
                const bool fresh=read_file(worker_dir,"keepalive.bin",k)&&k.signature==magic&&
                    k.token==request.token&&k.at_ms<=now+1000&&(k.at_ms>now||now-k.at_ms<keepalive_stale_ms);
                if(!fresh&&now-began>2*keepalive_stale_ms){note("SERVICE keepalive stale; tearing down");break;}
            } else if(now_ms()>=deadline)break;
            publish(State::Observing);usleep(200000);
        }
        if(draws(request.mode)){
            teardown.store(true,std::memory_order_release);
            for(unsigned wait=0;wait<100&&widget_removed.load(std::memory_order_acquire)==0;wait++){
                publish(State::Observing);usleep(20000);}
            // CAS so a removal completing on the UI thread in this window is
            // never overwritten by the timeout verdict.
            int stalled=0;
            if(widget_removed.compare_exchange_strong(stalled,-1))
                note("WIDGET teardown timed out; UI thread stalled, cleanup left to ShellUI restart");
            note("WIDGET teardown result=%d",widget_removed.load());
            result=updates.load()>0&&widgets_created.load()==1&&widget_removed.load()==1
                ?State::Passed:State::Failed;
        } else if(request.mode==Mode::Input){
            result=pad_polls.load()>0?State::Passed:State::Failed;
        } else {
            result=updates.load()>0&&root_found.load()?State::Passed:State::Failed;
        }
    }while(false);
    enabled.store(false,std::memory_order_release);
    input_enabled.store(false,std::memory_order_release);
    capture.store(false);release_game("teardown",false); // never leave the game without its controller
    auto query=fn<ProtectionQuery>(QueryProtection);
    // Every installed hook gets its removal attempted; a failed one must not
    // short-circuit the rest.
    bool removed=true;
    if(share_hook_store.installed)removed&=remove_hook(share_hook_store,query);
    if(pad_hook_store.installed)removed&=remove_hook(pad_hook_store,query);
    if(update_hook_store.installed)removed&=remove_hook(update_hook_store,query);
    if(!removed)result=State::RemoveFailed;
    // A pending callback may still use Mono and our trampolines. The module and
    // trampolines stay mapped; widget handles were freed after tree removal.
    fn<void(*)(void*)>(ThreadDetach)(thread);
    note("RESULT state=%d updates=%llu pad_polls=%llu share=%u chords=%u doubles=%u game=%d root=%d widgets=%d removed=%d",
        int(result),(unsigned long long)updates.load(),(unsigned long long)pad_polls.load(),share_events.load(),chords.load(),
        double_presses.load(),game_found.load(),root_found.load(),widgets_created.load(),removed);
    publish(result);
    return result;
}
}
extern "C" __attribute__((visibility("default"))) void* elf_main(void*){
    // The request first: it says which lock this worker takes. The audio modes never touch Mono
    // or a hook and run for hours, so they have their own lock: with one shared lock the community
    // build's always-running audio worker kept the visual overlay's worker from starting at all.
    if(!read_file(worker_dir,"request.bin",request)||!valid(request,getpid(),OVERLAY_BUILD,request.epoch,now_ms()))
        return nullptr;
    const char* lock_name=request.mode==Mode::AudioTest||request.mode==Mode::AudioRelay?"audio.lock":"worker.lock";
    char p[256];if(!path(p,sizeof p,worker_dir,lock_name))return nullptr;
    int lock=open(p,O_CREAT|O_RDWR,0600);if(lock<0)return nullptr;
    if(flock(lock,LOCK_EX|LOCK_NB)){note("REFUSED %s held by another worker in this ShellUI (mode=%u)",lock_name,unsigned(request.mode));
        close(lock);return nullptr;}
    note("START build=%016llx mode=%u",(unsigned long long)request.build,unsigned(request.mode));
    State result=run();
    publish(result);close(lock);return nullptr;
}
