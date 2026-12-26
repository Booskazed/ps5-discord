// SPDX-License-Identifier: AGPL-3.0-or-later
#include "overlay_buttons.hpp"
#include "../core/hook_diagnostics.hpp"
#include "../../../src/languages.h"
#include "../../../src/settings_help_lookup.h"
#include "../../../src/themes.h"
#include "../../../src/settings_model.h"
#include "../../../src/text_picture.h"
// The Discord call overlay, laid out from the approved mockups (docs/overlay-plan.md,
// .impeccable/mocks/overlay/a-dock.png and c-glance.png; their 1672 px measures x 1.148).
//  - the live badge: while live and the panel is closed, at the middle of the bottom or top edge.
//    A notch grows out of the edge and says so, then sinks back to a red light that swells from it.
//  - the talking-only card (C): up to three talkers, avatars, rings, names and bars;
//    no empty card. 31/34 px edge insets; at the badge's place the card sits 14 px
//    inward from the notch, all the time while live. Bottom cards grow upward, the ones at the
//    middle of a side both ways. At the middle of the top or bottom: only their pictures, in one row.
//  - the call panel (A): holding Options or custom buttons opens it on the right edge: the call and
//    its timer, four scrolling people (three with controls) and four tiles (Mute, Deafen,
//    Go Live, Leave). D-pad or stick: Up from tiles selects a person, skipping You.
//    Cross opens Volume (left/right ±10, Cross resets) and Mute for me (Cross toggles).
//    Up/down moves through rows and controls, Circle backs out then closes the panel.
//  - the mini settings (mockups i-settings-tabs + h-settings-inline): Options in the panel
//    opens them (Options again, or Circle, goes back). Tabs Voice, Go Live, Overlay, Alerts,
//    Headset (L1/R1); up/down picks a row; Cross flips a toggle or opens a row's choices
//    inline (up/down, Cross picks, Circle closes); left/right moves a slider or the hold
//    time. Changes go to the core as set / bt commands.
//  - the keyboard (our own, over the panel's left): Triangle on the call page opens it for the
//    call's text chat. D-pad or stick moves, Cross types, Square erases, Triangle is a space,
//    L1/R1 move the caret, L2 is Shift (twice: caps lock), R2 sends (send.bin, the core posts
//    it), Circle closes it and keeps the draft. Three pages (lower/upper, symbols).
// - the tabs (mockups d-chat, e-mentions): Call, Chat, Mentions and Rooms; L1/R1 switch
//   them (not in the settings). Chat defaults to call/app chat; Square chooses a sticky target.
//   Triangle types, D-pad selects/scrolls, R2 jumps latest. Mentions
//   lists recent ones (up/down, Cross reads, Triangle opens its chat). Rooms (Booskazed, #60,
//   tmp/mockups/rooms-sections.png): up/down selects across Live and Other, Square jumps
//   between sections. Cross joins a voice room or running group call silently, asking
//   before switching calls. Stay is first. Circle backs out. All come from chat.bin:
//   H<TAB>kind<TAB>channel<TAB>title<TAB>sub<TAB>icon<TAB>unseen<TAB>focus<TAB>rev  (one per feed)
//   M<TAB>id<TAB>avatar<TAB>name<TAB>time<TAB>mine<TAB>text                       (the chat, oldest first)
//   N<TAB>id<TAB>channel<TAB>place<TAB>avatar<TAB>name<TAB>age<TAB>text          (mentions, newest first)
//   B<TAB>id<TAB>text  (R20-16: requested full mention, at most 8191 UTF-8 bytes)
//   P<TAB>offset<TAB>total<TAB>revision and T<TAB>channel<TAB>title<TAB>sub<TAB>readonly (four targets)
//   A<TAB>account_epoch retires transient state on sign-out/account change.
//   C<TAB>count<TAB>call_channel<TAB>since_ms[<TAB>server[<TAB>name]]  (up to 16, including self)
//   U<TAB>id<TAB>avatar<TAB>name<TAB>mic<TAB>volume<TAB>muted<TAB>self
//   mic m/d/-; only the core's line below signals speech, matched by id.
//   L<TAB>offset<TAB>total<TAB>call state<TAB>live count<TAB>rooms commands handled, then up to eight rows
//   R<TAB>guild or empty<TAB>channel<TAB>count (0 only for Other)<TAB>server<TAB>room<TAB>names
//   J<TAB>seq<TAB>channel<TAB>error (empty if accepted). Commands: rooms <offset> [focused channel], join <guild or 0> <channel>.
//   Command: person <id> <volume 0-200> <muted 0/1> (both absolute).
//   H optionally appends send_error then desired destination (digits, or - for none).
//   Commands: read <id> (0 closes), targets <offset>, target <channel> (pins), chat back (Automatic).
//   kind c a channel, d a DM, - no chat; records end in a newline, at most 16 KB.
// Art: app/assets/overlay (overlay/tools/overlay_art.py, sizes shared with this file).
// Avatars: round PNGs the core keeps in the overlay's av/ folder.
//
// The core's line (src/overlay.c), at most 2047 bytes, fields split by '|':
//   3|<state>|<me>|<glance>|<live>|<viewers>|<call>|<timer>|<quality>|<settings>|<headsets>|<people>|<audio>
//   state  c in a call, j joining, - none, x the core quit (nothing opens)
//   me     o mic on, m muted (user or system UMM), d deafened
//   glance 1 show the talking card               live  Go Live's time, "" when off
//   settings  kSettings values, dot-separated; slots 16 and 17 are card style and opacity (not in this menu),
//             18 is Bitrate (panel only), 19 is Chat audio to headphones, 20 is Theme (app only),
//             21 is Overlay menu: 0 keeps this menu shut, the card, the badge and the call audio stay
//             extra slots ignored; missing slots keep defaults
//   headsets  on~connected addr~addr^name;...
//   people id~avatar~name~flag,...  (talking first; flag t talking, m muted, d deafened, -)
//   audio  out_vid.out_pid.in_vid.in_pid;in:selected:choice.vid.pid~escaped-name,...;out:selected:...
//          optional trailing field; percent-escaped UTF-8 names, at most six options each
//          choice 0 is Automatic (<active device>), at most 39 UTF-8 bytes including closing parenthesis
//          legacy vid.pid prefixes remain readable
// The worker is built without the C++ library: plain buffers only.

#include <array>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string_view>
#include <sys/stat.h>

namespace oui { namespace app {

// The language of this session (src/languages.h). The core sends it with the settings: nothing
// is looked up in ShellUI. Text without a translation stays in English.
#include "i18n_tables.inc"
int language=LANGUAGE_ENGLISH;
const char* tr(const char* english){
    if(language<LANGUAGE_FIRST_TRANSLATED||!english)return english;
    for(const TrEntry& e:kTranslations)if(!std::strcmp(e.english,english)){
        const char* text=e.text[language-LANGUAGE_FIRST_TRANSLATED];return text?text:english;}
    return english;
}

namespace {

#ifndef OVERLAY_ART_DIR // the host test has its own
#define OVERLAY_ART_DIR "/user/data/dcord/overlay/art/"
#endif
constexpr const char* kArt=OVERLAY_ART_DIR;
constexpr const char* kAvatars="/user/data/dcord/overlay/av/";
constexpr const char* kTexts="/user/data/dcord/overlay/tx/"; // text_picture.h

// Colours are roles of the theme (src/themes.h), never values: a widget keeps its role, and
// wear_theme gives it that role's colour in the new theme.
enum Ink : int {
    kPlain=-1, // white in every theme: a person's picture as it is, a name over the game
    kStrong=THEME_OV_STRONG,kText=THEME_OV_TEXT,kSoft=THEME_TEXT_SOFT,kDim=THEME_OV_DIM,
    kAccent=THEME_ACCENT,kAccentInk=THEME_ACCENT_INK,kOnAccent=THEME_OV_ON_ACCENT,kGlanceRing=THEME_OV_GLANCE_RING,
    kOnline=THEME_ONLINE,kLeaveInk=THEME_OV_LEAVE_INK,kTabOff=THEME_OV_KEY,
};

// GamePadButtons bits, read on 13.00 (worker.log "PAD down=", 2026-11-02/03).
constexpr std::uint32_t kLeft=0x1,kUp=0x2,kRight=0x4,kDown=0x8,kCircle=0x40,kCross=0x80,kOptionsButton=0x100,
                        kL1=0x400,kR1=0x800,kTriangle=0x20,kSquare=0x10,
                        kL2=0x1000,kR2=0x2000,kL3=0x4000,kR3=0x8000,kTouchpad=0x40000; // PSM enum; only Cross/L3/R3 calibration-proven
constexpr float kStickMove=0.6f,kStickRest=0.3f;

// A: the panel.
constexpr float kDockX=1324,kDockY=34,kDockW=568,kDockH=1002;
constexpr float kRowX=1347,kRowW=519,kRowH=132,kRowY=184,kRowStep=143,kAvatar=106;
constexpr float kTileW=122,kTileH=140,kTileStep=132;
constexpr int kRows=4,kTiles=4;
// C: the talking card.
constexpr int kTalkRows=3;
struct CardLayout { const char* art; float width,padding,step,ring_x,ring_size,name_x,name_w; };
constexpr CardLayout kCards[]={
    {"glance",315,28,60,24,56,91,160},
    {"glance_c",240,16,52,12,46,66,162},
    {"glance_a",72,16,56,10,52,0,0},
};
// Card position (kCardPlaces): the corners, the middle of the left and right, of the top and bottom.
constexpr int kPlaceSides=4,kPlaceAcross=6;
constexpr float kAcrossStep=58; // from one picture to the next in the row
// The live badge (kBadgePlaces: 0 top, 1 bottom, as the card's places from kPlaceAcross on), px
// and frames. The light is high enough to stay in sight where a TV cuts the outermost pixels.
constexpr float kNotchH=50,kNotchSide=44,kNotchWord=54,kNotchPad=20; // a side is the curve from the edge
constexpr float kLightW=340,kLightH=30,kBarH=10; // the light's picture with its glow; the light itself
constexpr int kLiveGrow=22,kLiveHold=300;

// The mini settings (src/settings_model.h), by slot: the order the core sends them in.
constexpr int kSettingCount=SETTINGS_SLOTS;
constexpr auto kSettings=[]{
    std::array<setting_def,kSettingCount> by_slot{};
    for(const setting_def& d:kSettingDefs)if(d.slot>=0)by_slot[std::size_t(d.slot)]=d;
    return by_slot;}();
using Setting=setting_def;
constexpr auto kSettingDefaults=[]{
    std::array<int,kSettingCount> values{};
    for(int i=0;i<kSettingCount;i++)values[std::size_t(i)]=kSettings[std::size_t(i)].def;
    return values;}();
constexpr int kInput=SETTING_INPUT,kOutput=SETTING_OUTPUT; // dynamic call devices, sharing the choice widgets
constexpr int kHeadset=-1;   // the headset row: the paired headsets and Disconnect
constexpr int kBluetooth=SETTING_BLUETOOTH; // Bluetooth on or off (the adapter)
constexpr int kBadgePlace=11,kCardCorner=12;
constexpr int kHeadsetVolume=13,kOpenMode=14,kOpenCombo=15,kSetButtons=SETTING_COMBO;
constexpr int kCardStyle=16,kCardOpacity=17,kChatAudio=19,kTheme=20,kMenu=21;
// The numbers above and in the list must mean the same setting, and each number only one.
static_assert([]{
    for(int slot=0;slot<kSettingCount;slot++){
        int uses=0;for(const setting_def& d:kSettingDefs)uses+=d.slot==slot;
        if(uses!=1)return false;}
    return true;}(),"a settings number is missing or used twice");
constexpr bool slot_is(int slot,const char* key){return std::string_view(kSettings[std::size_t(slot)].key)==key;}
static_assert(slot_is(kBadgePlace,"overlay_pill_corner")&&slot_is(kCardCorner,"overlay_card_corner")&&
              slot_is(kHeadsetVolume,"headset_volume")&&slot_is(kOpenMode,"overlay_open")&&slot_is(kOpenCombo,"overlay_combo")&&
              slot_is(kCardStyle,"overlay_card_style")&&slot_is(kCardOpacity,"overlay_card_opacity")&&
              slot_is(kChatAudio,"voice_chat_audio")&&slot_is(kTheme,"theme")&&slot_is(kMenu,"overlay_menu"));
constexpr int kCallMode=10;  // Other headsets always use hands-free in calls.
// Tab widths include at least 12 px beyond help_width(name,18); rows are kSettings indexes.
constexpr int kSettingRows=6,kOptions=8,kAudioOptions=6,kSliders=3;
struct Tab { const char* name; float w; int rows[kSettingRows]; int count; };
constexpr auto kTabs=[]{
    // One tab a group, its rows in the list's order. The names are short so all fit the strip.
    constexpr float widths[]={70,88,96,82,102};
    static_assert(sizeof widths/sizeof *widths==SETTING_GROUPS);
    std::array<Tab,SETTING_GROUPS> tabs{};
    for(int g=0;g<SETTING_GROUPS;g++)tabs[std::size_t(g)]={kSettingGroups[g],widths[g],{},0};
    for(const setting_def& d:kSettingDefs)if(d.where&SETTING_OVERLAY){
        Tab& t=tabs[std::size_t(d.group)];
        t.rows[t.count++]=d.slot;}
    return tabs;}();
constexpr int kTabCount=SETTING_GROUPS;
static_assert([]{for(const setting_def& d:kSettings)if(!d.key||d.max<=d.min)return false;return true;}(),"a slot is missing or used twice, or a setting has no range");
static_assert([]{for(const Tab& t:kTabs)if(!t.count)return false;return true;}(),"a tab without rows");
// Too few names for the range is an error here too: it reads past their end.
static_assert([]{for(const setting_def& d:kSettingDefs)if(d.type==SETTING_CHOICE&&!(d.names&&d.names[d.max-d.min]))return false;return true;}(),"a choice without names");
static_assert([]{for(const setting_def& d:kSettingDefs)if((d.where&SETTING_OVERLAY)&&d.type==SETTING_CHOICE&&d.max-d.min>=kOptions)return false;return true;}(),"more choices than kOptions");
static_assert([]{for(int g=0;g<SETTING_GROUPS;g++){int n=0;for(const setting_def& d:kSettingDefs)n+=d.group==g&&(d.where&SETTING_OVERLAY)&&d.type==SETTING_SLIDER;if(n>kSliders)return false;}return true;}(),"more sliders in a tab than kSliders");
constexpr float kTabGap=4,kTabY=150,kItemY=214,kItemH=62,kItemStep=70;
constexpr float option_h(int count){return count>6?288.f/count:48;} // a long list takes no more room than six
enum class Kind{choice,toggle,slider,stepper,action};
const setting_def& row_def(int s){
    for(const setting_def& d:kSettingDefs)if(d.slot==s)return d;
    static constexpr setting_def none{};return none;}
Kind kind_of(int s){
    if(s==kSetButtons)return Kind::action;
    if(s==kBluetooth)return Kind::toggle;
    if(s==kHeadset||s==kInput||s==kOutput)return Kind::choice;
    switch(kSettings[s].type){
        case SETTING_TOGGLE:return Kind::toggle;
        case SETTING_CHOICE:return Kind::choice;
        case SETTING_STEPPER:return Kind::stepper;
        default:return Kind::slider;}
}

struct Person { char id[24]; char avatar[64]; char name[64]; char flag; };
struct Pending { int value=0; std::uint64_t until=0; };
// The chat feed (chat.bin).
constexpr int kMsgMax=20,kMenMax=10,kPeopleMax=16,kRoomMax=8;
struct Member {
    Person who;
    int volume,muted,self;
    Pending edit;int edit_mute; // both values travel and expire together
    int gain() const{return edit.until?edit.value:volume;}
    int mute() const{return edit.until?edit_mute:muted;}
};
struct Msg { char id[24],avatar[64],name[40],time[12],text[140]; bool mine; };
struct Men { char id[24],chan[24],place[80],avatar[64],name[40],age[8],text[140]; };
struct Target { char chan[24],title[72],sub[72];bool readonly; }; // R20-17
struct Room { char guild[21],chan[21],server[64],name[64],names[96];int count; };
struct RoomPage {
    Room rooms[kRoomMax];int nrooms=0,room_offset=0,room_total=-1,room_live=0;
    char room_focus[21]=""; // the channel this page follows, 0 for none; empty from older cores
    char call_state='-';
};
struct Chat : RoomPage {
    char join_room[21]="",room_error[64]="";
    std::uint64_t join_seq=0;
    char kind='-',chan[24]="",title[72]="",sub[72]="",icon[64]="",focus[24]="";
    char target[24]="";int revision=0,account_epoch=0;
    char send_error[96]="";
    char reader_id[24]="",reader_text[8192]=""; // R20-16: one requested full mention
    Target targets[4];int ntargets=0,target_offset=0,target_total=0,target_rev=0;bool targets_loaded=false; // R20-17
    int unseen=0;
    Msg msgs[kMsgMax]; int n=0;
    Men men[kMenMax]; int nmen=0;
    char call[24]="",since[24]="",call_server[64]="",call_name[64]="";
    Member people[kPeopleMax];int count=0;
};
// The route names the core sends in English; audio_label translates them.
[[maybe_unused]] constexpr const char* kRouteNames[]={TN("Automatic"),TN("TV / Controller"),TN("USB controller")};
struct AudioOption { int choice=0,vid=0,pid=0; char name[40]="Automatic"; };
struct AudioList { int count=1,selected=0; AudioOption options[kAudioOptions]; };
struct State {
    char state='-', me='o';
    bool glance=false;
    char live[16]="", call[64]="", timer[16]="", quality[32]="";
    int viewers=0;
    std::array<int,kSettingCount> set=kSettingDefaults;
    bool bt_on=false,airpods=false; // airpods: Call mode applies (others are hands-free in calls)
    char connected[18]="";
    char dev_addr[4][18]={}, dev_name[4][40]={};
    int devices=0;
    AudioList audio[2]={{2,0,{{0,0,0,"Automatic"},{1,0,0,"TV / Controller"}}},
                        {2,0,{{0,0,0,"Automatic"},{1,0,0,"TV / Controller"}}}};
    int audio_vid[2]{},audio_pid[2]{}; bool audio_wire=false;
    Person people[8];
    int count=0;
};

State st;
Chat chat;
// A change the core has not confirmed yet wins over its lines for a moment (fast slider
// presses otherwise step back to a value from a line already on its way).
Pending pending[kSettingCount+1]; // the last: Bluetooth on/off
struct AudioPick { bool active=false; int direction=0; AudioOption device; std::uint64_t next=0,until=0; } audio_pick,audio_next; // next: picked for the other direction meanwhile
std::uint64_t frame_now=0,rooms_after=0,sent_at=0,last_join_seq=0;
std::uint64_t alive_at=0; char seen[2048]=""; // the last line without its beat
// the frame of the core's last line: it changes every second (the beat)
constexpr std::uint64_t kStaleFrames=60*10; // 10 s without one: the core crashed or was killed
constexpr std::uint64_t kPendingFrames=90; // 1.5 s at 60 fps
bool open=false;
int focus=0;      // the focused tile
int person_sel=-1,person_top=0,control=-1; // tile when sel < 0; -1 closed, 0 Volume, 1 Mute
bool settings_help=false;
bool settings=false; // the panel shows the mini settings
int tab=0,row=0;  // the settings' open tab and focused row
bool recording=false,record_release=false;
ButtonRecorder recorder;
int combo_save=0,recorded_combo=0; // 1 waiting for mask echo, 2 waiting for mode echo
std::uint64_t combo_next=0,combo_deadline=0;
const char* combo_status="";
void* combo_note[8]={};
bool expanded=false; // the focused row's choices are open
int option=0;     // the focused choice
int stick=0,stick_hold=0;
int page=0;       // the tab: 0 Call, 1 Chat, 2 Mentions, 3 Rooms
constexpr int kPages=4,kMsgRows=4;
struct Rooms {
    int sel=0,top=0,want=0,choice=-1; // choice: closed, Stay, Switch
    int target=-1,slot=0; // destination on a requested page; keep sel/top until it arrives
    bool stale=false,enter=false,follow_join=false;
    Room ended{};
    std::uint64_t refresh=0,deadline=0;
    char joining[21]="",error[64]="";
    std::uint64_t join_until=0;
    bool accepted=false,saw_joining=false,brief=false;
} rooms;
bool room_layout=false;
int msg_sel=-1; // R20-18: selected message index, reconciled by ID
int scroll=0;     // Chat: how many messages newer than the last row shown
int men_sel=0,men_top=0; char men_id[24]=""; // Mentions: the selected one (kept by id) and the first row shown
bool picker=false,picker_wait=false,picker_failed=false;
std::uint64_t picker_retry_at=0,picker_deadline=0;
bool pend_auto=false;int pend_auto_rev=0;
bool latest_pending=false;int latest_revision=0; // explicit target choices follow latest through stale feeds
int target_sel=0,target_want=0,picker_rev=0; // R20-17
// R20-16: reader state is separate from list selection.
bool men_reader=false,reader_failed=false;
std::uint64_t reader_deadline=0,reader_retry_at=0;
int reader_scroll=0,reader_lines=0;
int reader_starts[1024]{};
char last_focus[24]="";
char pend_chan[24]="",pend_title[80]="",pend_sub[80]=""; // Open chat asked for: the Chat tab waits for it

// The panel.
char timer_shown[16]="\x01"; // the timer's text now
// The timer's box is as wide as the widest text of its format ("8:88", "88:88", "8:88:88"),
// measured on a transparent probe once per format: right-aligned in it, the digits' right
// edge and the clock never move as the seconds change (proportional digits made them jump).
void* timer_probe=nullptr; int probe_wait=0; float timer_w=0;
void* dock=nullptr; void* dock_mid=nullptr; void* dock_end=nullptr; void* title=nullptr; void* title_pic=nullptr; bool title_is_pic=false; void* clock=nullptr; void* timer=nullptr;
void* row_bg[kRows]={}; void* row_avatar[kRows]={}; void* row_ring[kRows]={}; void* row_name[kRows]={};
void* row_icon[kRows]={};
void* tile[kTiles]={}; void* tile_icon[kTiles]={}; void* tile_label[kTiles]={}; void* tile_sub=nullptr;
void* tile_focus=nullptr; void* rule=nullptr;
void* hint_icon[4]={}; void* hint_text[4]={};
// The tabs, and Chat/Mentions/Rooms: the four rows are shared.
void* tabs_bg=nullptr; void* tab_on=nullptr; void* page_word[kPages]={}; void* tab_badge=nullptr; void* tab_count=nullptr;
void* head_icon=nullptr; void* head_title=nullptr; void* head_sub=nullptr;
struct MsgRow { void *bg,*avatar,*name,*time,*text,*chip,*loc,*name_pic,*text_pic,*loc_pic; bool name_is_pic,text_is_pic; } mrow[kMsgRows]={};
void* men_focus=nullptr; void* in_field=nullptr; void* in_text=nullptr; void* in_kb=nullptr;
void* chat_position=nullptr; // R20-18
void* empty_text=nullptr;
void* live_heading=nullptr;void* other_heading=nullptr;
void* reader_line[5]={};void* reader_pic[5]={};bool reader_is_pic[5]={};void* reader_hint=nullptr; // R20-16
int rows_layout=0; bool row_mine[kMsgRows]={}; int strip_page=-1,strip_language=0,title_mode=1; bool strip_badge=false;
// A tab switch: the page's content is set at once but shown a frame later (PUI trims and lays
// text out lazily: a fast switch drew the new text in the old layout, past the panel), and the
// tab highlight slides over (ease-out, 8 frames).
int reveal=0;           // frames until the new page's content shows
float pill_x=-1,pill_from=0,pill_w=99,width_from=99; int slide_t=99; // the highlight's x now, where the slide began, its frame
constexpr int kSlide=8;
// The talking card.
void* card=nullptr;
int card_style=-1,card_rows=0; // the plate's picture; a row across is negative
bool card_waits=false;         // it could not be loaded: again with the next beat
// The live badge, back to front.
void *live_plate=nullptr,*live_light=nullptr,*live_disc=nullptr,*live_waves=nullptr,*live_word=nullptr;
bool live_was=false,live_new=false;std::uint64_t live_from=0; // the frame the notch began to grow
int live_place=-1; // the edge its pictures are drawn for
bool live_lit=false; // the light's picture loaded: without it the notch stays open
float live_said=-1,live_word_w=110; // how solid the words are, and their measured width
void* talk_avatar[kTalkRows]={}; void* talk_ring[kTalkRows]={}; void* talk_name[kTalkRows]={}; void* talk_shadow_pic[kTalkRows]={}; void* talk_pic[kTalkRows]={};
void* talk_shadow[kTalkRows]={}; void* talk_bars[kTalkRows]={};
// The mini settings.
void* tab_pill[kTabCount]={}; void* tab_word[kTabCount]={}; void* chip_l1=nullptr; void* chip_r1=nullptr;
void* set_bg[kSettingRows]={}; void* set_name[kSettingRows]={}; void* set_value[kSettingRows]={};
void* set_chevron[kSettingRows]={}; void* set_toggle[kSettingRows]={};
void* slider_track[kSliders]={}; void* slider_fill[kSliders]={}; void* slider_knob[kSliders]={};
void* set_focus=nullptr; void* drop_bg=nullptr; void* drop_on=nullptr; void* drop_check=nullptr;
void* drop_word[kOptions]={};
void* nitro_note[2]={}; // under Quality's choices: above 720p · 30 fps is Nitro's

const char* const kCommands[kTiles]={"mute","deafen","golive","leave"};

// Copies the next field (up to stop) of *p into out and moves *p past it.
void field(const char** p,char* out,std::size_t cap,char stop='|'){
    const char* end=std::strchr(*p,stop);
    std::size_t n=end?std::size_t(end-*p):std::strlen(*p);
    if(cap){
        const std::size_t copy=n<cap-1?n:cap-1;
        std::memcpy(out,*p,copy);
        out[copy]=0;
    }
    *p+=end?n+1:n;
}

int theme=0; // the theme worn: state.set[kTheme], as of the last wear_theme
Color color_of(Ink ink){
    const std::uint32_t c=ink<0?0xffffffu:theme_by_id(theme)->role[ink];
    return {float(c>>16&255)/255,float(c>>8&255)/255,float(c&255)/255,1};
}

bool is_file(const char* p){
    struct stat st{};
    FILE* f=::stat(p,&st)==0&&S_ISREG(st.st_mode)&&st.st_size>0?std::fopen(p,"rb"):nullptr;
    if(f)std::fclose(f);
    return f!=nullptr;
}
void path(char* out,std::size_t cap,const char* dir,const char* name){
    if(std::strcmp(dir,kArt)==0){
        // What no theme changes (white icons) is only in the plain folder.
        if(theme){std::snprintf(out,cap,"%st%d/%s.png",kArt,theme,name);if(is_file(out))return;}
        std::snprintf(out,cap,"%s%s.png",kArt,name);
        if(!is_file(out))std::snprintf(out,cap,"/user/data/homebrew/PPSA99072/assets/overlay/%s.png",name);
        return;
    }
    std::snprintf(out,cap,"%s%s.png",dir,name);
}

// What each widget wears, for wear_theme.
struct Worn { void* w=nullptr; char art[20]=""; bool tinted=false,inked=false; Ink tint{},ink{}; float size=0; int weight=0,align=0; };
constexpr int kWidgets=256; // the engine's limit (worker.cpp widget_limit)
Worn worn[kWidgets];
Worn& worn_by(void* w){
    int i=0;
    while(i<kWidgets-1&&worn[i].w&&worn[i].w!=w)++i;
    worn[i].w=w;
    return worn[i];
}

bool art(Builder& b,void* w,const char* name){
    if(w)std::snprintf(worn_by(w).art,sizeof Worn::art,"%s",name);
    char p[160];path(p,sizeof p,kArt,name);return b.set_image(w,p);
}
void* image(Builder& b,const Rect& r,const char* name){
    char p[160];path(p,sizeof p,kArt,name);
    void* w=b.add_image(r,p);
    if(w)std::snprintf(worn_by(w).art,sizeof Worn::art,"%s",name);
    return w;
}
void tint(Builder& b,void* w,Ink ink){
    if(!w)return;
    Worn& wear=worn_by(w);wear.tinted=true;wear.tint=ink;
    b.set_tint(w,color_of(ink));
}
void tint(Builder& b,void* w,const Color& fixed){b.set_tint(w,fixed);} // the same in every theme
void text_style(Builder& b,void* w,float size,int weight,Ink ink,int align=0){
    if(!w)return;
    Worn& wear=worn_by(w);wear.inked=true;wear.ink=ink;wear.size=size;wear.weight=weight;wear.align=align;
    b.set_text_style(w,size,weight,color_of(ink),align);
}
void wear_theme(Builder& b,int id){
    if(id==theme)return;
    theme=id;
    for(const Worn& wear:worn){
        if(!wear.w)break;
        if(wear.art[0]){char p[160];path(p,sizeof p,kArt,wear.art);
            if(!b.set_image(wear.w,p)&&wear.w==card)card_style=-1;} // the card asks again, and hides its plate until then
        if(wear.tinted)b.set_tint(wear.w,color_of(wear.tint));
        if(wear.inked)b.set_text_style(wear.w,wear.size,wear.weight,color_of(wear.ink),wear.align);
    }
}
// A person's picture; the empty face until the core has fetched it.
void set_face(Builder& b,void* w,const char* key){
    if(!key[0]){art(b,w,"avatar_none");return;}
    if(w)worn_by(w).art[0]=0; // not the theme's
    char p[160];path(p,sizeof p,kAvatars,key);b.set_image(w,p);
}

void* label(Builder& b,const Rect& r,float size,int weight,const Color& c,int align=0,const char* text=""){
    void* l=b.add_label(nullptr,r,text);
    if(l)b.set_text_style(l,size,weight,c,align);
    return l;
}
void* label(Builder& b,const Rect& r,float size,int weight,Ink ink,int align=0,const char* text=""){
    void* l=b.add_label(nullptr,r,text);
    text_style(b,l,size,weight,ink,align);
    return l;
}

Ink tile_ink(int i){return i==3?kLeaveInk:i==2?kOnAccent:kStrong;} // Go Live is filled with the accent

void show(Builder& b,void* w,bool on){if(w)b.set_visible(w,on);}

int hex_digit(char c){return c>='0'&&c<='9'?c-'0':c>='A'&&c<='F'?c-'A'+10:c>='a'&&c<='f'?c-'a'+10:-1;}
bool audio_name(const char* from,char* out,std::size_t cap){
    if(!cap)return false;
    std::size_t n=0;
    while(*from){
        unsigned char c=*from++;
        if(c=='%'){
            if(!from[0]||!from[1]||hex_digit(from[0])<0||hex_digit(from[1])<0)return false;
            c=unsigned(hex_digit(from[0])*16+hex_digit(from[1]));from+=2;}
        if(n+1>=cap)return false;
        out[n++]=c>=0x20?char(c):' ';
    }
    out[n]=0;
    // A line can end after a complete escape but in the middle of a UTF-8 character.
    for(std::size_t i=0;i<n;++i){
        unsigned c=static_cast<unsigned char>(out[i]);
        if(c<0x80)continue;
        const int extra=c>=0xc2&&c<=0xdf?1:c>=0xe0&&c<=0xef?2:c>=0xf0&&c<=0xf4?3:0;
        if(!extra||i+extra>=n)return false;
        unsigned point=c&((1u<<(6-extra))-1);
        for(int j=0;j<extra;++j){
            c=static_cast<unsigned char>(out[++i]);
            if((c&0xc0)!=0x80)return false;
            point=(point<<6)|(c&0x3f);
        }
        if(point<(extra==1?0x80u:extra==2?0x800u:0x10000u)||point>0x10ffff||
           (point>=0xd800&&point<=0xdfff))return false;
    }
    return n!=0;
}

// Strict decimal tokens: no scanf overflow, signs, suffixes or missing separators.
template<class T>
bool audio_number(const char*& p,const char* end,T max,char stop,T& value){
    value=0;
    const char* start=p;
    while(p<end&&*p>='0'&&*p<='9'){
        const T digit=*p++-'0';
        if(value>max/10||(value==max/10&&digit>max%10))return false;
        value=value*10+digit;
    }
    if(p==start)return false;
    if(stop)return p<end&&*p++==stop;
    return p==end;
}

void parse_audio(const char* text,State& s){
    const char* p=text;
    const char* end=std::strchr(p,';');if(!end)end=p+std::strlen(p);
    int vid,pid;
    if(!audio_number(p,end,65535,'.',vid))return;
    const char* split=static_cast<const char*>(std::memchr(p,'.',std::size_t(end-p)));
    if(!audio_number(p,split?split:end,65535,0,pid))return;
    s.audio_vid[1]=vid;s.audio_pid[1]=pid;
    if(split){
        p=split+1;
        if(!audio_number(p,end,65535,'.',vid)||!audio_number(p,end,65535,0,pid))return;
    }
    s.audio_vid[0]=vid;s.audio_pid[0]=pid;
    s.audio_wire=true;
    p=*end?end+1:end;
    while(*p){
        const char* part=p;
        end=std::strchr(p,';');if(!end)end=p+std::strlen(p);
        p=*end?end+1:end;
        const int dir=end-part>=3&&!std::strncmp(part,"in:",3)?0:end-part>=4&&!std::strncmp(part,"out:",4)?1:-1;
        if(dir<0)continue;
        const char* q=part+(dir?4:3);
        const char* colon=static_cast<const char*>(std::memchr(q,':',std::size_t(end-q)));
        if(!colon)continue;
        int selected;
        if(!audio_number(q,colon,2147483647,0,selected))selected=-1;
        q=colon+1;
        AudioList next;next.count=0;
        int index=0;
        while(q<end&&index<kAudioOptions){
            const char* entry=q;
            const char* last=static_cast<const char*>(std::memchr(q,',',std::size_t(end-q)));
            if(!last)last=end;
            q=last<end?last+1:last;
            const int original=index++;
            AudioOption d;
            if(!audio_number(entry,last,4,'.',d.choice)||
               !audio_number(entry,last,65535,'.',d.vid)||!audio_number(entry,last,65535,'~',d.pid)||
               last-entry>=128)continue;
            char name[128];std::memcpy(name,entry,std::size_t(last-entry));name[last-entry]=0;
            if(!audio_name(name,d.name,sizeof d.name))continue;
            if(d.choice==0 && !std::strcmp(d.name,"Default"))d=AudioOption{}; // Legacy core.
            if(original==selected)next.selected=next.count;
            next.options[next.count++]=d;
        }
        if(next.count&&next.options[0].choice==0){
            s.audio[dir]=next;
        }
    }
}

}  // namespace

// Reads a core line into s; false when it is not one.
bool parse(const char* line,State& s){
    if(!line||std::strncmp(line,"3|",2))return false;
    s=State{};
    const char* p=line+2;
    char f[64];
    field(&p,f,sizeof f);s.state=f[0]?f[0]:'-';
    field(&p,f,sizeof f);s.me=f[0]?f[0]:'o';
    field(&p,f,sizeof f);s.glance=f[0]=='1';
    field(&p,s.live,sizeof s.live);
    field(&p,f,sizeof f);std::sscanf(f,"%d",&s.viewers);
    field(&p,s.call,sizeof s.call);
    field(&p,s.timer,sizeof s.timer);
    field(&p,s.quality,sizeof s.quality);
    char values[128];field(&p,values,sizeof values);
    const char* v=values;
    for(int i=0;i<kSettingCount&&*v;i++){
        char one[16];field(&v,one,sizeof one,'.');
        int parsed=s.set[i];
        if(std::sscanf(one,"%d",&parsed)==1){
            const Setting& set=kSettings[i];
            if(i==kTheme&&parsed>set.max)parsed=0; // a newer build's theme: the default, as in the app
            s.set[i]=parsed<set.min?set.min:parsed>set.max?set.max:parsed;
        }
    }
    int spoken=0;char rest='.'; // the L marks it, whatever the number of settings; an older core sends none: English
    const char* tongue=std::strchr(values,'L');
    language=tongue&&std::sscanf(tongue+1,"%d%c",&spoken,&rest)>=1&&rest=='.'&&spoken>LANGUAGE_AUTOMATIC&&spoken<LANGUAGE_COUNT?spoken:LANGUAGE_ENGLISH;
    char bt[400];field(&p,bt,sizeof bt);
    const char* q=bt;
    field(&q,f,sizeof f,'~');s.bt_on=f[0]=='1'||f[0]=='2';s.airpods=f[0]=='2';
    field(&q,s.connected,sizeof s.connected,'~');
    while(*q&&s.devices<4){
        char one[64];field(&q,one,sizeof one,';');
        const char* d=one;
        field(&d,s.dev_addr[s.devices],sizeof s.dev_addr[0],'^');
        field(&d,s.dev_name[s.devices],sizeof s.dev_name[0],'^');
        ++s.devices;}
    char people[1600];field(&p,people,sizeof people);
    const char* members=people;
    while(*members&&s.count<8){
        char one[200];field(&members,one,sizeof one,',');
        const char* q=one;Person& who=s.people[s.count++];
        field(&q,who.id,sizeof who.id,'~');
        field(&q,who.avatar,sizeof who.avatar,'~');
        field(&q,who.name,sizeof who.name,'~');
        who.flag=*q?*q:'-';
    }
    char audio[1440];field(&p,audio,sizeof audio);
    parse_audio(audio,s);
    return true;
}

bool decimal_id(const char* id){
    if(!*id)return false;
    for(;*id;++id)if(*id<'0'||*id>'9')return false;
    return true;
}

// Extension fields must fit completely; never turn a truncated ID into another target.
bool wire_field(const char*& p,char* out,std::size_t cap,bool last=false){
    const char* end=std::strchr(p,'\t');
    if(last&&end)return false;
    const std::size_t n=end?std::size_t(end-p):std::strlen(p);
    if(n>=cap||(!last&&!end))return false;
    std::memcpy(out,p,n);out[n]=0;p+=n+(end?1:0);return true;
}

// Reads a chat feed into next; false (untouched) when it is not one. Too-long fields are cut,
// records past the limits and unknown ones are skipped.
bool parse_chat(const char* feed,Chat& next){
    if(!feed||std::strncmp(feed,"H\t",2))return false;
    int expected=0;
    next.nrooms=next.room_offset=next.room_live=0;next.room_total=-1;next.call_state='-';
    next.room_focus[0]=0;
    next.join_seq=0;next.join_room[0]=next.room_error[0]=0;
    next.count=0;next.call[0]=next.since[0]=next.call_server[0]=next.call_name[0]=0;
    next.ntargets=next.target_offset=next.target_total=next.target_rev=0;next.targets_loaded=false; // R20-17
    next.reader_id[0]=next.reader_text[0]=next.target[0]=0;next.revision=next.account_epoch=0;
    next.n=next.nmen=0;next.kind='-';next.chan[0]=next.title[0]=next.sub[0]=next.icon[0]=next.focus[0]=0;next.unseen=0;next.send_error[0]=0;
    bool header=false;
    const char* p=feed;
    while(*p){
        const char* nl=std::strchr(p,'\n');
        std::size_t len=nl?std::size_t(nl-p):std::strlen(p);
        static char one[8448]; // R20-16: bounded full-text record, off callback stack
        const std::size_t copy=len<sizeof one-1?len:sizeof one-1;
        std::memcpy(one,p,copy);
        one[copy]=0;
        p+=nl?len+1:len;
        if(len<2||one[1]!='\t')continue;
        if(std::strchr("BPTACULRJ",one[0])&&len>=sizeof one)continue;
        const char* q=one+2;
        char f[32];
        if(one[0]=='H'&&!header){
            header=true;
            field(&q,f,sizeof f,'\t');next.kind=f[0]=='c'||f[0]=='d'?f[0]:'-';
            field(&q,next.chan,sizeof next.chan,'\t');
            field(&q,next.title,sizeof next.title,'\t');
            field(&q,next.sub,sizeof next.sub,'\t');
            field(&q,next.icon,sizeof next.icon,'\t');
            field(&q,f,sizeof f,'\t');if(std::sscanf(f,"%d",&next.unseen)!=1||next.unseen<0)next.unseen=0;
            field(&q,next.focus,sizeof next.focus,'\t');
            field(&q,f,sizeof f,'\t'); // revision (older headers may omit it)
            const char* revision=f;int rev=0;
            if(audio_number(revision,f+std::strlen(f),2147483647,0,rev))next.revision=rev;
            field(&q,next.send_error,sizeof next.send_error,'\t');
            char target[24];
            if(wire_field(q,target,sizeof target,true)&&(decimal_id(target)||!std::strcmp(target,"-")))
                std::snprintf(next.target,sizeof next.target,"%s",target);
        }else if(one[0]=='A'){
            int epoch=0;
            if(audio_number(q,q+std::strlen(q),2147483647,0,epoch)&&epoch>0)next.account_epoch=epoch;
        }else if(one[0]=='C'&&!expected){
            int count=0;
            char call[24],since[24],server[64],name[64];
            if(audio_number(q,one+copy,kPeopleMax,'\t',count)&&
               wire_field(q,call,sizeof call)&&decimal_id(call)&&
               wire_field(q,since,sizeof since,!std::strchr(q,'\t'))&&decimal_id(since)&&
               wire_field(q,server,sizeof server,!std::strchr(q,'\t'))&&
               wire_field(q,name,sizeof name,true)){
                expected=count;std::strcpy(next.call,call);std::strcpy(next.since,since);
                std::strcpy(next.call_server,server);std::strcpy(next.call_name,name);
            }
        }else if(one[0]=='U'&&next.count<expected){
            Member m{};char flag[2];
            if(wire_field(q,m.who.id,sizeof m.who.id)&&decimal_id(m.who.id)&&
               wire_field(q,m.who.avatar,sizeof m.who.avatar)&&wire_field(q,m.who.name,sizeof m.who.name)&&
               wire_field(q,flag,sizeof flag)&&flag[0]&&std::strchr("md-",flag[0])&&
               audio_number(q,one+copy,200,'\t',m.volume)&&audio_number(q,one+copy,1,'\t',m.muted)&&
               audio_number(q,one+copy,1,0,m.self)){
                m.who.flag=flag[0];next.people[next.count++]=m;
            }
        }else if(one[0]=='L'&&next.room_total<0){
            int offset,total;
            if(audio_number(q,one+copy,999999,'\t',offset)&&audio_number(q,one+copy,999999,'\t',total)&&
               q[0]&&std::strchr("cj-",q[0])){
                const char state=*q++;
                int live=total; // older cores only listed live rooms
                if(*q){
                    if(*q++!='\t')continue;
                    const bool focused=std::strchr(q,'\t')!=nullptr;
                    if(!audio_number(q,one+copy,total,focused?'\t':0,live))continue;
                    if(focused&&(!wire_field(q,next.room_focus,sizeof next.room_focus,true)||!decimal_id(next.room_focus)))continue;
                }
                next.room_offset=offset;next.room_total=total;next.room_live=live;next.call_state=state;
            }
        }else if(one[0]=='R'&&next.room_total>=0&&next.nrooms<kRoomMax){
            Room r{};const bool live=next.room_offset+next.nrooms<next.room_live;
            if(wire_field(q,r.guild,sizeof r.guild)&&(!r.guild[0]||(decimal_id(r.guild)&&r.guild[0]!='0'))&&
               wire_field(q,r.chan,sizeof r.chan)&&decimal_id(r.chan)&&r.chan[0]!='0'&&
               audio_number(q,one+copy,999999,'\t',r.count)&&
               (live?r.count>0:r.guild[0]&&!r.count)&&
               wire_field(q,r.server,sizeof r.server)&&wire_field(q,r.name,sizeof r.name)&&r.name[0]&&
               wire_field(q,r.names,sizeof r.names,true))next.rooms[next.nrooms++]=r;
        }else if(one[0]=='J'){
            std::uint64_t seq;
            if(audio_number(q,one+copy,UINT64_MAX,'\t',seq)&&
               wire_field(q,next.join_room,sizeof next.join_room)&&decimal_id(next.join_room)&&
               wire_field(q,next.room_error,sizeof next.room_error,true))next.join_seq=seq;
        }else if(one[0]=='P'&&!next.targets_loaded){ // complete, aligned page plus fresh revision
            int offset=0,total=0,revision=0;const char* end=q+std::strlen(q);
            if(audio_number(q,end,100000,'\t',offset)&&audio_number(q,end,100000,'\t',total)&&
               audio_number(q,end,2147483647,0,revision)&&revision>0&&offset%4==0&&
               (total?offset<total:offset==0)){
                next.target_offset=offset;next.target_total=total;next.target_rev=revision;next.targets_loaded=true;
            }
        }else if(one[0]=='T'&&next.targets_loaded&&next.ntargets<4&&
                 next.ntargets<next.target_total-next.target_offset){
            Target t{};char flag[2];
            if(wire_field(q,t.chan,sizeof t.chan)&&decimal_id(t.chan)&&
               wire_field(q,t.title,sizeof t.title)&&t.title[0]&&wire_field(q,t.sub,sizeof t.sub)&&
               wire_field(q,flag,sizeof flag,true)&&(flag[0]=='0'||flag[0]=='1')){
                t.readonly=flag[0]=='1';next.targets[next.ntargets++]=t;
            }
        }else if(one[0]=='B'&&!next.reader_id[0]){
            char id[24];
            if(wire_field(q,id,sizeof id)&&decimal_id(id)&&std::strlen(q)<sizeof next.reader_text&&
               !std::strchr(q,'\t')){
                std::snprintf(next.reader_id,sizeof next.reader_id,"%s",id);
                std::memcpy(next.reader_text,q,std::strlen(q)+1);
            }
        }else if(one[0]=='M'&&next.n<kMsgMax){
            Msg& m=next.msgs[next.n++];
            field(&q,m.id,sizeof m.id,'\t');field(&q,m.avatar,sizeof m.avatar,'\t');
            field(&q,m.name,sizeof m.name,'\t');field(&q,m.time,sizeof m.time,'\t');
            field(&q,f,sizeof f,'\t');m.mine=f[0]=='1';
            field(&q,m.text,sizeof m.text,'\t');
        }else if(one[0]=='N'&&next.nmen<kMenMax){
            Men& m=next.men[next.nmen++];
            field(&q,m.id,sizeof m.id,'\t');field(&q,m.chan,sizeof m.chan,'\t');
            field(&q,m.place,sizeof m.place,'\t');field(&q,m.avatar,sizeof m.avatar,'\t');
            field(&q,m.name,sizeof m.name,'\t');field(&q,m.age,sizeof m.age,'\t');
            field(&q,m.text,sizeof m.text,'\t');
        }
    }
    const int left=next.room_total-next.room_offset;
    if(next.nrooms!=(left<0?0:left<kRoomMax?left:kRoomMax)){next.room_total=-1;next.nrooms=0;}
    if(next.count!=expected)next.count=0;
    return true;
}

namespace {
float fit_size(const char* text,float size,float width);
float help_width(const char* text,float size);
// The core's own word for a private chat, among server names that stay as they are.
const char* place_text(const char* place){return std::strcmp(place,"Direct message")?place:tr("Direct message");}

// The panel is three slices (rounded top, a middle that stretches, rounded bottom), so it
// ends under whatever it holds: content_end is that, the rule and the hints follow it.
float hint_w[4]={};
const char* hint_word[4]={"","","",""};
float hint_y=0;
void hint_box(Builder& b,int i,const Rect& r){hint_w[i]=r.w;b.set_rect(hint_text[i],r);}
void set_hint(Builder& b,int i,const char* word){
    hint_word[i]=tr(word);b.set_text(hint_text[i],hint_word[i]);}
// One size for the row: the longest word's, so no hint looks louder than the next.
void size_hints(Builder& b,const bool (&on)[4]){
    float size=21;
    for(int i=0;i<4;i++)if(on[i]){const float fit=fit_size(hint_word[i],21,hint_w[i]);if(fit<size)size=fit;}
    for(void* w:hint_text)text_style(b,w,size,3,kText,0);}
// All four at once: longer words share the row by their length. English keeps its boxes.
void share_hints(Builder& b){
    if(language==LANGUAGE_ENGLISH)return;
    float sum=0,x=1347;
    for(const char* word:hint_word)sum+=help_width(word,21);
    for(int i:{0,3,2,1}){
        const bool chip=i==2;const float lead=chip?88:43,w=266*help_width(hint_word[i],21)/sum;
        b.set_rect(hint_icon[i],{x,hint_y+(chip?5:1),chip?82.0f:37.0f,chip?28.0f:37.0f});
        hint_box(b,i,{x+lead,hint_y+5,w,40});
        x+=lead+w+20/3.0f;}}
bool room_jump();
void place(Builder& b,float tiles_top,float content_end){
    const float ry=content_end+32,hy=ry+28,bottom=hy+70;
    hint_y=hy;
    b.set_rect(dock,{kDockX,kDockY,kDockW,40});
    b.set_rect(dock_mid,{kDockX,kDockY+40,kDockW,bottom-kDockY-80});
    b.set_rect(dock_end,{kDockX,bottom-40,kDockW,40});
    if(tiles_top>0){
        for(int i=0;i<kTiles;i++){
            const float x=kRowX+kTileStep*i;
            b.set_rect(tile[i],{x,tiles_top,kTileW,kTileH});
            b.set_rect(tile_icon[i],{x+38,tiles_top+(i==2?22:28),46,46});
            b.set_rect(tile_label[i],{x,tiles_top+(i==2?76:86),kTileW,30});}
        b.set_rect(tile_sub,{kRowX+kTileStep*2,tiles_top+104,kTileW,24});
        b.set_rect(tile_focus,{kRowX+kTileStep*focus-6,tiles_top-6,134,152});}
    b.set_rect(rule,{kRowX,ry,kRowW,2});
    // A label's text sits high in its box: 5 px lower lines it up with the 37 px glyphs.
    const Rect call_g[4]={{1347,hy+1,37,37},{1472,hy+1,37,37},{1600,hy+5,78,28},{0,0,1,1}};
    const Rect call_w[4]={{1392,hy+5,76,40},{1517,hy+5,66,40},{1686,hy+5,86,40},{0,0,1,1}};
    // Chat and Mentions (d-chat, e-mentions): the action, the tabs, then Close at the right.
    // Four hints on Chat: Type, Chats, Tabs, Close; picker swaps Type/Chats for Pick/Auto.
    const Rect back_g[4]={{1347,hy+1,37,37},{1745,hy+1,37,37},{1599,hy+5,82,28},{1450,hy+1,37,37}};
    const Rect back_w[4]={{1390,hy+5,60,40},{1788,hy+5,62,40},{1687,hy+5,48,40},{1493,hy+5,96,40}};
    const Rect list_g[4]={{1347,hy+1,37,37},{1722,hy+1,37,37},{1528,hy+5,82,28},{0,0,1,1}};
    const Rect list_w[4]={{1392,hy+5,90,40},{1767,hy+5,100,40},{1618,hy+5,70,40},{0,0,1,1}};
    const bool lists=!settings&&page>0,back=lists&&(page==1||page==3);
    for(int i=0;i<4;i++){
        b.set_rect(hint_icon[i],back?back_g[i]:lists?list_g[i]:call_g[i]);
        hint_box(b,i,back?back_w[i]:lists?list_w[i]:call_w[i]);}
    if(!settings&&page==3&&!room_jump())hint_box(b,0,{1390,hy+5,118,40});
    if(!settings&&!page&&person_sel>=0){
        hint_box(b,0,{1392,hy+5,92,40});
        b.set_rect(hint_icon[1],{1486,hy+1,37,37});
        hint_box(b,1,{1531,hy+5,66,40});
    }
    if(settings){
        // Select needs 81 px by the console estimate. Keep a gap before Circle,
        // and allow both Back and Close in the second hint.
        hint_box(b,0,{1392,hy+5,88,40});
        b.set_rect(hint_icon[1],{1492,hy+1,37,37});
        hint_box(b,1,{1537,hy+5,78,40});
        b.set_rect(hint_icon[2],{1627,hy+1,37,37});
        hint_box(b,2,{1672,hy+5,86,40});
    }
}

void set_avatar(Builder& b,void* w,const Person& who){set_face(b,w,who.avatar);}

// The route inside "Automatic (...)": a built-in one translated, a device's own name as it is. NULL: no such label.
const char* automatic_route(const char* name){
    static char route[40];
    const std::size_t n=std::strlen(name);
    if(std::strncmp(name,"Automatic (",11)||n<=12||name[n-1]!=')')return nullptr;
    std::snprintf(route,sizeof route,"%.*s",int(n-12),name+11);
    for(const char* known:kRouteNames)if(!std::strcmp(route,known))return tr(known);
    return route;
}
// An audio route's name in the chosen language: "Automatic (DAC)" keeps the device.
const char* audio_label(const AudioOption& option,int slot){
    static char labels[kAudioOptions][96];
    const char* name=option.name;
    const char* route=option.choice==0?automatic_route(name):nullptr;
    if(!route||slot<0||slot>=kAudioOptions)return option.choice<=2?tr(name):name; // above 2: a device's own name
    std::snprintf(labels[slot],sizeof labels[slot],"%s (%s)",tr("Automatic"),route);
    return labels[slot];
}

// The settings' choices for a row: names into out, how many, and the current one.
int choices(int s,const char* out[kOptions],int& current){
    int n=0;current=kOptions; // none checked
    if(s==kInput||s==kOutput){
        const AudioList& list=st.audio[s==kOutput];current=list.selected;
        for(int i=0;i<list.count;i++)out[n++]=audio_label(list.options[i],i);
        return n;}
    if(s==kHeadset){
        for(int d=0;d<st.devices&&n<kOptions;d++){
            if(!std::strcmp(st.dev_addr[d],st.connected))current=n;
            out[n++]=st.dev_name[d];}
        if(st.connected[0]&&n<kOptions)out[n++]=tr("Disconnect");
        return n;}
    const Setting& set=kSettings[s];
    for(int v=set.min;v<=set.max&&n<kOptions;v++)out[n++]=tr(set.names[v-set.min]);
    current=st.set[s]-set.min;
    return n;
}

void value_text(int s,char* out,std::size_t cap){
    if(s==kSetButtons){
        if(combo_status[0])std::snprintf(out,cap,"%s",tr(combo_status));
        else combo_text(combo_save?std::uint32_t(recorded_combo):std::uint32_t(st.set[kOpenCombo]),out,cap,tr);
        return;}
    if(s==kOpenMode&&st.set[s]){combo_text(st.set[kOpenCombo],out,cap,tr);return;}
    if(s==kInput||s==kOutput){
        const AudioList& list=st.audio[s==kOutput];
        const AudioOption& option=list.options[list.selected];
        const char* name=option.name;
        // "Automatic (DAC)" closed shows the device itself; the open list keeps the full label.
        const char* route=option.choice==0?automatic_route(name):nullptr;
        name=route?route:option.choice<=2?tr(name):name;
        const int full=int(std::strlen(name));
        int n=0;
        for(int letters=0;n<full;++n)if((name[n]&0xc0)!=0x80&&++letters>18)break; // whole letters
        std::snprintf(out,cap,"%.*s%s",n,name,n<full?"...":"");return;}

    if(s==kBluetooth){std::snprintf(out,cap,"%s",tr(st.bt_on?"On":"Off"));return;}
    if(s==kHeadset){
        int d=-1;for(int i=0;i<st.devices;i++)if(!std::strcmp(st.dev_addr[i],st.connected))d=i;
        std::snprintf(out,cap,"%s",!st.bt_on?tr("Bluetooth off"):!st.devices?tr("None paired"):d<0?tr("Not connected"):st.dev_name[d]);
        return;}
    if(s==0&&st.live[0]){std::snprintf(out,cap,"%s",tr("Live now"));return;}
    const Setting& set=kSettings[s];const int v=st.set[s];
    if(set.names){std::snprintf(out,cap,"%s",tr(set.names[(v<set.min?set.min:v>set.max?set.max:v)-set.min]));return;}
    char value[64];setting_text(&set,v,value,sizeof value);
    const bool arrows=kind_of(s)==Kind::stepper;
    std::snprintf(out,cap,"%s%s%s",arrows?"\xe2\x80\xb9  ":"",value,arrows?"  \xe2\x80\xba":"");
}

bool can_open(int s){ // a row whose choices open
    if(s==kHeadset)return st.devices&&st.bt_on;
    if(s==kBluetooth)return false;
    return kind_of(s)==Kind::choice&&!(s==0&&st.live[0]);
}

// Tab order is independent of the stable wire slots.
int rows_in(const Tab& t){return t.count;}
int setting_at(const Tab& t,int at){
    return t.rows[at>=0&&at<t.count?at:0];
}

// The highlighted Quality choice needs Nitro (or a boosted server): a note, shown when going
// up from 720p · 30 fps.
bool nitro_choice(){return expanded&&setting_at(kTabs[tab],row)==0&&option>0&&st.set[0]==0;}
constexpr float kNoteH=76;

int combo_lines(char (&lines)[8][160]){
    int line=0;
    if(recording){
        std::snprintf(lines[line++],160,"%s",tr("Hold 2 or more buttons for 2 seconds."));
        std::snprintf(lines[line++],160,"%s",tr((recorder.combo&~0xfffffu)?"These buttons cannot be saved.":"Holding Circle alone cancels."));
    }else if(combo_status[0])std::snprintf(lines[line++],160,"%s",tr(combo_status));
    const auto mask=recording?recorder.combo:combo_save?std::uint32_t(recorded_combo):std::uint32_t(st.set[kOpenCombo]);
    char names[512],held[576];combo_text(mask,names,sizeof names,tr);
    const char* word=names;
    if(recording&&mask){std::snprintf(held,sizeof held,"%s%s",tr("Holding: "),names);word=held;}
    // Wrap at spaces between button names; never shrink the couch-readable type.
    while(*word&&line<8){
        std::size_t n=0,space=0;
        for(int chars=0;word[n];n++){
            if((static_cast<unsigned char>(word[n])&0xc0)!=0x80&&++chars>38)break;
            if(word[n]==' ')space=n;}
        if(word[n]&&word[n]!=' '&&space)n=space;
        const std::size_t copy=n<159?n:159;
        std::memcpy(lines[line],word,copy);lines[line++][copy]=0;word+=n;while(*word==' ')++word;
    }
    return line;
}
const char* setting_help_id(int s){
    if(s==kHeadset)return "bt_device";
    if(s==kBluetooth)return "bluetooth";
    return s<kSettingCount?row_def(s).key:nullptr;
}
const SettingHelp* selected_help(){return setting_help_entry(setting_help_id(setting_at(kTabs[tab],row)));}

// Conservative glyph widths keep wrapping independent of PUI's delayed measurement.
// Break only between words; long words get a smaller font, never a partial word.
float help_width(const char* text,float size){
    float width=0;
    for(const unsigned char* p=reinterpret_cast<const unsigned char*>(text);*p;++p){
        if((*p&0xc0)==0x80)continue;
        width+=size*(*p==' '?0.3f:std::strchr("ilI.,:;'!|",*p)?0.35f:
                    std::strchr("mwMW@",*p)?1.0f:*p>=0xc3&&*p<=0xc5?0.7f:*p==0xd0||*p==0xd1?0.8f: // accented Latin; Cyrillic
                    *p>=128?1.0f:0.7f);
    }
    return width;
}
// Translations run longer than the English the boxes were drawn for: a smaller size, never a cut
// word. English keeps the size it was designed with.
float fit_size(const char* text,float size,float width){
    const float wide=help_width(text,size);
    if(language==LANGUAGE_ENGLISH||wide<=width||width<=0)return size;
    const float fit=size*width/wide;
    return fit<13?13:fit;
}
int wrap_help(const char* text,char (*lines)[512],int limit,float size,float width){
    int n=0;
    if(!text||!limit)return 0;
    lines[0][0]=0;
    while(*text&&n<limit){
        if(*text=='\n'){++text;++n;if(n<limit)lines[n][0]=0;continue;}
        if(*text==' '){++text;continue;}
        const char* end=text;while(*end&&*end!=' '&&*end!='\n')++end;
        const std::size_t len=std::size_t(end-text);
        const std::size_t used0=std::strlen(lines[n]);
        char candidate[512];
        std::size_t clen=used0<sizeof candidate-1?used0:sizeof candidate-1;
        std::memcpy(candidate,lines[n],clen);
        if(clen&&clen<sizeof candidate-1)candidate[clen++]=' ';
        const std::size_t cadd=len<sizeof candidate-1-clen?len:sizeof candidate-1-clen;
        std::memcpy(candidate+clen,text,cadd);
        candidate[clen+cadd]=0;
        if(lines[n][0]&&help_width(candidate,size)>width){
            if(++n==limit)break;
            lines[n][0]=0;
        }
        std::size_t used=std::strlen(lines[n]);
        if(used<sizeof lines[n]-1){
            if(used)lines[n][used++]=' ';
            const std::size_t copy=len<sizeof lines[n]-1-used?len:sizeof lines[n]-1-used;
            std::memcpy(lines[n]+used,text,copy);
            lines[n][used+copy]=0;
        }
        text=end;
    }
    return n<limit?n+(lines[n][0]?1:0):n;
}
int help_content(char (&lines)[20][512],int& titles){
    const SettingHelp* help=selected_help();titles=0;
    if(!help)return 0;
    titles=wrap_help(tr(help->title),lines,4,28,kRowW-44);
    return titles+wrap_help(tr(help->text),lines+titles,20-titles,23,kRowW-44);
}

// PUI allows one line only. Keep every row on the same centred baseline.
void setting_label(Builder& b,void* widget,const char* text,float x,float y,float width,float size,int weight,int align){
    b.set_text(widget,text);text_style(b,widget,fit_size(text,size,width),weight,kText,align);
    b.set_text_valign(widget,2);
    b.set_rect(widget,{x,y+(kItemH-36)/2,width,36});
}

// Where settings rows and their current content end.
float settings_end(){
    const Tab& t=kTabs[tab];
    if(settings_help){char lines[20][512]={};int titles=0;const int count=help_content(lines,titles);
        return kItemY+count*34+titles*6+24;}
    float end=kItemY+kItemStep*(rows_in(t)-1)+kItemH;
    if(expanded){const char* names[kOptions];int current=0;const int count=choices(setting_at(t,row),names,current);end+=20+option_h(count)*count;}
    if(tab==2&&!expanded&&recording){
        char lines[8][160]={};const int n=combo_lines(lines);
        return kItemY+n*32;
    }
    return end+(nitro_choice()?kNoteH:0);
}

void place_slider(Builder& b,int slider,int i,float y,float frac){
    const float tx=kRowX+250;
    b.set_rect(slider_track[slider],{tx,y+27,170,8});
    b.set_rect(slider_fill[slider],{tx,y+27,170*frac<8?8:170*frac,8});
    b.set_rect(slider_knob[slider],{tx+170*frac-13,y+18,26,26});
    b.set_rect(set_value[i],{kRowX+430,y+(kItemH-36)/2,67,36});
}

void render_settings(Builder& b){
    const Tab& t=kTabs[tab];
    // The tabs: pills tinted coral for the open one, L1 and R1 at the ends.
    float x=kRowX;
    b.set_rect(chip_l1,{x,kTabY+7,38,26});x+=38+kTabGap;
    // Translated names share the English strip's width by their own lengths.
    float strip=0,words=0;
    for(const Tab& each:kTabs){strip+=each.w-12;words+=help_width(tr(each.name),18);}
    const float scale=language!=LANGUAGE_ENGLISH&&words>strip?strip/words:1;
    for(int i=0;i<kTabCount;i++){
        const char* const name=tr(kTabs[i].name);
        const float pill=language==LANGUAGE_ENGLISH?kTabs[i].w:help_width(name,18)*scale+12;
        b.set_rect(tab_pill[i],{x,kTabY,pill,40});
        b.set_rect(tab_word[i],{x,kTabY+8,pill,32}); // PUI sets text high in its box
        b.set_text(tab_word[i],name);text_style(b,tab_word[i],18*scale,3,i==tab?kOnAccent:kStrong,1);
        tint(b,tab_pill[i],i==tab?kAccent:kTabOff);
        x+=pill+kTabGap;}
    b.set_rect(chip_r1,{x,kTabY+7,38,26});
    for(int i=0;i<kTabCount;i++){show(b,tab_pill[i],settings);show(b,tab_word[i],settings);}
    show(b,chip_l1,settings);show(b,chip_r1,settings);

    // The rows, the open one's choices under it pushing the rest down.
    const char* names[kOptions];int current=0,count=0;
    if(expanded)count=choices(setting_at(t,row),names,current);
    const float each=option_h(count),drop_h=expanded?12+each*count+8:0;
    int slider=0;
    for(int i=0;i<kSettingRows;i++){
        const bool used=settings&&!settings_help&&!recording&&i<rows_in(t);
        const int s=used?setting_at(t,i):0;
        const float y=kItemY+kItemStep*i+(expanded&&i>row?drop_h:0);
        char text[512];
        if(used){
            b.set_rect(set_bg[i],{kRowX,y,kRowW,kItemH});
            const char* name=tr(row_def(s).title);
            // Short labels lend their spare space to values (especially audio routes).
            const Kind kind=kind_of(s);
            const float name_w=kind==Kind::slider?220:kind==Kind::toggle?kRowW-126:std::fmin(help_width(name,22)+8,300);
            const float value_x=22+name_w+16;
            setting_label(b,set_name[i],name,kRowX+22,y,name_w,22,3,0);
            value_text(s,text,sizeof text);
            setting_label(b,set_value[i],text,kRowX+value_x,y,kRowW-value_x-(can_open(s)?62:22),21,0,2);
            b.set_rect(set_chevron[i],{kRowX+kRowW-50,y+19,24,24});
            art(b,set_chevron[i],expanded&&i==row?"chevron_up":"chevron_down");
            b.set_rect(set_toggle[i],{kRowX+kRowW-82,y+14,60,34});}
        const bool toggle=used&&kind_of(s)==Kind::toggle;
        if(toggle)art(b,set_toggle[i],(s==kBluetooth?st.bt_on:st.set[s])?"toggle_on":"toggle_off");
        show(b,set_bg[i],used);show(b,set_name[i],used);show(b,set_value[i],used&&!toggle);
        show(b,set_chevron[i],used&&can_open(s));show(b,set_toggle[i],toggle);
        if(used&&s>=0&&kind_of(s)==Kind::slider&&slider<kSliders){
            const Setting& set=kSettings[s];
            place_slider(b,slider,i,y,float(st.set[s]-set.min)/float(set.max-set.min));
            ++slider;}
    }
    for(int i=0;i<kSliders;i++){show(b,slider_track[i],settings&&i<slider);show(b,slider_fill[i],settings&&i<slider);
        show(b,slider_knob[i],settings&&i<slider);}
    b.set_rect(set_focus,{kRowX,kItemY+kItemStep*row,kRowW,kItemH});
    show(b,set_focus,settings&&!settings_help&&!recording&&rows_in(t));

    // The inline choices.
    const float dy=kItemY+kItemStep*row+kItemH+6;
    if(expanded){
        char bg[24];std::snprintf(bg,sizeof bg,"dropdown_%d",count<2?2:count>6?6:count);
        art(b,drop_bg,bg);
        b.set_rect(drop_bg,{kRowX+20,dy,kRowW-20,12+each*count});
        b.set_rect(drop_on,{kRowX+28,dy+6+each*option,kRowW-36,each-4});
        b.set_rect(drop_check,{kRowX+kRowW-48,dy+6+each*current+(each-28)/2,24,24});
        tint(b,drop_check,current==option?kOnAccent:kStrong);
        for(int j=0;j<count;j++){
            b.set_rect(drop_word[j],{kRowX+48,dy+6+each*j+each/8,kRowW-120,34});
            text_style(b,drop_word[j],21,3,j==option?kOnAccent:kStrong,0);
            b.set_text(drop_word[j],names[j]);}}
    show(b,drop_bg,settings&&expanded);show(b,drop_on,settings&&expanded);
    show(b,drop_check,settings&&expanded&&current>=0&&current<count);
    for(int j=0;j<kOptions;j++)show(b,drop_word[j],settings&&expanded&&j<count);
    const bool note=settings&&nitro_choice();
    if(note){
        const float ny=dy+12+each*count+12;
        b.set_rect(nitro_note[0],{kRowX+22,ny,kRowW-44,30});
        b.set_rect(nitro_note[1],{kRowX+22,ny+32,kRowW-44,30});
        const char* const nitro=tr("Needs Nitro or a boosted server");
        b.set_text(nitro_note[0],nitro);text_style(b,nitro_note[0],fit_size(nitro,19,kRowW-44),3,kText,0);
        const char* const lag=tr("Without them it may lag or fail for viewers");
        b.set_text(nitro_note[1],lag);text_style(b,nitro_note[1],fit_size(lag,19,kRowW-44),0,kDim,0);}
    show(b,nitro_note[0],note);show(b,nitro_note[1],note);
    char lines[8][160]={};
    const int line=combo_lines(lines);
    for(int i=0;i<8;i++){
        const bool shown=settings&&!settings_help&&tab==2&&!expanded&&recording&&i<line;
        text_style(b,combo_note[i],23,0,kDim,0);
        show(b,combo_note[i],shown);
        if(shown){b.set_text(combo_note[i],lines[i]);
            b.set_rect(combo_note[i],{kRowX+22,kItemY+i*32,kRowW-44,32});}}

    if(settings&&settings_help){
        char lines[20][512]={};int titles=0;const int count=help_content(lines,titles);
        float y=kItemY;
        for(int i=0;i<count;i++){
            void* w=i<8?combo_note[i]:i<14?set_name[i-8]:set_value[i-14];
            const float size=i<titles?28:23,width=help_width(lines[i],size);
            b.set_text(w,lines[i]);
            text_style(b,w,width>kRowW-44?size*(kRowW-44)/width:size,i<titles?3:0,i<titles?kStrong:kText,0);
            b.set_rect(w,{kRowX+22,y,kRowW-44,40});show(b,w,true);
            y+=i<titles?40:34;
            if(i+1==titles)y+=16;
        }
    }

}

// The keyboard. Geometry and tables go with overlay/tools/overlay_art.py (KB_*, LOWER, SYMBOLS).
constexpr float kKbX=60,kKbY=630,kKbW=1232,kKbH=394,kKbPad=26,kKbCol=108,kKbRow=70,kKbKey=62;
constexpr float kKbFieldY=546,kKbFieldH=72;
constexpr int kKbCols=11,kKbMax=2000; // characters: Discord's limit
enum class Fn{shift,page,space,back,left,right,send};
struct FuncKey { float x,w; Fn fn; };
constexpr FuncKey kFuncs[]={{0,1.5f,Fn::shift},{1.5f,1.5f,Fn::page},{3,3,Fn::space},{6,1.5f,Fn::back},
                            {7.5f,1,Fn::left},{8.5f,1,Fn::right},{9.5f,1.5f,Fn::send}};
constexpr int kFuncCount=int(sizeof kFuncs/sizeof *kFuncs);
constexpr const char* kLower[4]={"1234567890@","qwertyuiop#","asdfghjkl'/","zxcvbnm,.?!"};
constexpr const char* kSymbols[3][kKbCols]={
    {"!","\"","#","$","%","&","'","(",")","*","+"},
    {"-","/",":",";","<","=",">","[","]","\\","^"},
    {"_","`","{","|","}","~",",",".","?","\xe2\x82\xac","\xc2\xa3"}};
void* kb_field=nullptr; void* kb_input=nullptr; void* kb_pages=nullptr; void* kb_hl=nullptr;
void* kb_destination=nullptr; // always visible while composing, including with typed text
void* kb_measure=nullptr; // an inkless copy of the text before the caret: its width places the caret
void* kb_bar=nullptr;     // the caret: a thin coral bar over the text (a "|" in it moved the letters)
int kb_blink=0;           // frames since the last key: the caret blinks once it rests
int kb_hold=0;            // frames the stick has stayed in one direction (it repeats)
char kb_shown[kKbMax*4+16]=""; int kb_style=-1; // what the field's label has now (skip unchanged)
bool kb=false;
char kb_channel[24]=""; // where the text goes: Chat's channel (set when it opens)
char kb_title[72]="";   // its name for the placeholder ("#raid-night", a DM's person)
char kb_text[kKbMax*4+1]="";
int kb_len=0,kb_chars=0,kb_caret=0; // bytes, characters, the caret's byte offset
int kb_shift=0;  // 0 off, 1 the next letter, 2 caps lock
int kb_page=0;   // 0 letters, 1 symbols
int kb_row=1,kb_col=0; // the highlighted key (row 4: an index into kFuncs)
float kb_x=0.5f; // the column it was last moved to along a row: up and down keep it
int kb_sx=0,kb_sy=0; // the stick's last direction
// Per-channel drafts: switching channels never reuses another channel's draft.
struct KbDraft {
    char channel[24]{};
    char text[kKbMax*4+1]{};
    int len=0,chars=0,caret=0;
    std::uint64_t stamp=0;
};
constexpr int kKbDraftSlots=4;
KbDraft kb_drafts[kKbDraftSlots];
std::uint64_t kb_draft_clock=0;
void kb_clear_draft_slot(const char* chan){
    if(!chan||!chan[0])return;
    for(KbDraft& d:kb_drafts)if(!std::strcmp(d.channel,chan)){d=KbDraft{};return;}
}
void kb_save_draft(const char* chan){
    if(!chan||!chan[0])return;
    if(!kb_len){kb_clear_draft_slot(chan);return;}
    KbDraft* target=nullptr;
    for(KbDraft& d:kb_drafts)if(!std::strcmp(d.channel,chan)){target=&d;break;}
    if(!target)for(KbDraft& d:kb_drafts)if(!d.channel[0]){target=&d;break;}
    if(!target){
        target=&kb_drafts[0];
        for(int i=1;i<kKbDraftSlots;i++)if(kb_drafts[i].stamp<target->stamp)target=&kb_drafts[i];
    }
    std::snprintf(target->channel,sizeof target->channel,"%s",chan);
    std::memcpy(target->text,kb_text,std::size_t(kb_len)+1);
    target->len=kb_len;target->chars=kb_chars;target->caret=kb_caret;
    target->stamp=++kb_draft_clock;
}
void kb_load_draft(const char* chan){
    kb_text[0]=0;kb_len=kb_chars=kb_caret=0;
    if(!chan||!chan[0])return;
    for(KbDraft& d:kb_drafts)if(!std::strcmp(d.channel,chan)){
        std::memcpy(kb_text,d.text,std::size_t(d.len)+1);
        kb_len=d.len;kb_chars=d.chars;kb_caret=d.caret;
        d.stamp=++kb_draft_clock;
        return;
    }
}

int key_count(int row){return row<4?kKbCols:kFuncCount;}
float key_left(int row,int i){return row<4?float(i):kFuncs[i].x;}
float key_width(int row,int i){return row<4?1.0f:kFuncs[i].w;}
float key_center(int row,int i){return key_left(row,i)+key_width(row,i)/2;}
// The key of a row nearest (by its middle) to x.
int key_near(int row,float x){
    int best=0;float gap=1e9f;
    for(int i=0;i<key_count(row);i++){
        const float d=key_center(row,i)>x?key_center(row,i)-x:x-key_center(row,i);
        if(d<gap-0.001f){gap=d;best=i;}}
    return best;
}
// What a character key types now (UTF-8, row 0 to 3).
const char* key_text(int row,int col,char* one){
    if(kb_page&&row>0)return kSymbols[row-1][col];
    one[0]=kLower[row][col];one[1]=0;
    if(kb_shift&&one[0]>='a'&&one[0]<='z')one[0]=char(one[0]-32);
    return one;
}

constexpr float kKbTextX=kKbX+28,kKbTextSize=30;
// The text as the field shows it: the part around the caret (an estimate of the text's width
// stands in for measuring; PUI cuts what is too long at its end, which would hide the caret).
float char_em(unsigned cp){
    if(cp>=0x2e80)return 1.0f;
    if(cp>=0x80)return 0.7f;
    if(cp=='m'||cp=='w'||cp=='M'||cp=='W'||cp=='@')return 0.95f;
    if(std::strchr("iljtf'.,:;!|I()[] `",int(cp)))return 0.34f;
    return cp>='A'&&cp<='Z'?0.72f:0.62f;
}
unsigned cp_at(const char* s,int at,int* len){
    const unsigned char c=static_cast<unsigned char>(s[at]);
    int n=c<0x80?1:c<0xe0?2:c<0xf0?3:4;
    unsigned cp=n==1?c:n==2?c&0x1f:n==3?c&0x0f:c&0x07;
    for(int i=1;i<n;i++){if((static_cast<unsigned char>(s[at+i])&0xc0)!=0x80){n=i;break;}cp=cp<<6|(static_cast<unsigned char>(s[at+i])&0x3f);}
    *len=n;return cp;
}
int cp_before(const char* s,int at){int p=at-1;while(p>0&&(static_cast<unsigned char>(s[p])&0xc0)==0x80)p--;return p;}
void field_text(char* out,std::size_t cap,int* caret_at){
    constexpr float kSize=30,kBudget=1020; // px of text the box holds (less the caret and the ellipses)
    float used=0;
    int a=kb_caret,z=kb_caret;
    auto right=[&](float room){ // grows the window rightwards by room px
        while(z<kb_len){int n;const float w=char_em(cp_at(kb_text,z,&n))*kSize;if(used+w>room)break;used+=w;z+=n;}};
    right(kBudget*0.25f);
    while(a>0){const int p=cp_before(kb_text,a);int n;const float w=char_em(cp_at(kb_text,p,&n))*kSize;
        if(used+w>kBudget)break;used+=w;a=p;}
    right(kBudget);
    int at=0;
    auto put=[&](const char* s,int n){if(at+n<int(cap)){std::memcpy(out+at,s,std::size_t(n));at+=n;}};
    if(a>0)put("\xe2\x80\xa6",3);
    put(kb_text+a,kb_caret-a);*caret_at=at;put(kb_text+kb_caret,z-kb_caret);
    if(z<kb_len)put("\xe2\x80\xa6",3);
    out[at]=0;
}

// Only the highlight (a move): the cheap path, every repeat of a held button.
void place_hl(Builder& b){
    const float w=key_width(kb_row,kb_col);
    art(b,kb_hl,w>2?"kb_hl_3":w>1?"kb_hl_15":"kb_hl_1");
    b.set_rect(kb_hl,{kKbX+kKbPad+kKbCol*key_left(kb_row,kb_col),kKbY+kKbPad+kKbRow*kb_row,kKbCol*w-8,kKbKey});
}
void render_kb(Builder& b){
    const bool on=kb&&open;
    show(b,kb_field,on);show(b,kb_input,on);show(b,kb_pages,on);show(b,kb_hl,on);show(b,kb_bar,on);
    show(b,kb_destination,on&&kb_len>0);show(b,kb_measure,on); // inkless measure; destination only while typing (empty: placeholder names it)
    if(!on)return;
    char destination[80];std::snprintf(destination,sizeof destination,"%s%s",tr("To "),kb_title[0]?kb_title:kb_channel);
    // Reserve room for an ellipsis; keep whole UTF-8 characters inside the compose bar.
    int end=0;float width=0;
    while(destination[end]){
        int bytes;const float advance=20*char_em(cp_at(destination,end,&bytes));
        if(width+advance>kKbW-100)break;
        width+=advance;end+=bytes;
    }
    if(destination[end])std::snprintf(destination+end,sizeof destination-std::size_t(end),"\xe2\x80\xa6");
    b.set_text(kb_destination,destination);
    static char text[kKbMax*4+16]; // off the stack
    int caret_at=0;
    if(kb_len)field_text(text,sizeof text,&caret_at);
    else if(kb_title[0])std::snprintf(text,sizeof text,"%s%s",tr("Message "),kb_title);
    else if(kb_channel[0])std::snprintf(text,sizeof text,"%s%s",tr("Message "),chat.title);
    else std::snprintf(text,sizeof text,"%s",tr("Message"));
    if(kb_style!=(kb_len?1:0)){kb_style=kb_len?1:0;text_style(b,kb_input,kKbTextSize,3,kb_len?kStrong:kDim,0);}
    if(std::strcmp(text,kb_shown)){std::snprintf(kb_shown,sizeof kb_shown,"%s",text);b.set_text(kb_input,text);}
    // The caret: after the text before it, as PUI measures it (an estimate when it cannot).
    char before[kKbMax*4+16];std::snprintf(before,sizeof before,"%.*s",caret_at,text);
    float x=0;
    if(caret_at){
        b.set_text(kb_measure,before);x=b.text_width(kb_measure);
        if(x<=0){x=0;for(int i=0;i<caret_at;){int n;x+=char_em(cp_at(before,i,&n))*kKbTextSize;i+=n;}}}
    else b.set_text(kb_measure,""); // nothing stale under the placeholder
    b.set_rect(kb_bar,{kKbTextX+x,kKbFieldY+30,3,34});
    art(b,kb_pages,kb_page?"kb_symbols":kb_shift==2?"kb_caps":kb_shift?"kb_upper":"kb_lower");
    place_hl(b);
}

// The tabs, Chat, Mentions and Rooms. The panel's top: the tab strip; under it Chat's header and four
// messages and the input row, or four Mentions or Rooms rows (the same widgets).
constexpr float kStripY=46,kStripH=64;
constexpr float kPageX[kPages+1]={1347,1452,1560,1740,1866};
constexpr float kTitleY=118,kTitleH=44; // the call page's title line, under the tab strip (the timer shares it)
constexpr float kHeadY=124,kChatY=208,kChatH=126,kChatStep=136,kInputY=kChatY+kChatStep*kMsgRows+2,kInputH=72;
constexpr float kMenY=124,kMenH=172,kMenStep=182;
const char* const kPageNames[kPages]={TN("Call"),TN("Chat"),TN("Mentions"),TN("Rooms")};

// "Night Shift \xc2\xb7 #raid-night" splits into the server and the channel; a DM has no
// separator.
void split_place(const char* place,char* server,std::size_t scap,char* chan,std::size_t ccap){
    const char* dot=std::strstr(place," \xc2\xb7 ");
    if(!dot){if(scap)server[0]=0;if(ccap)chan[0]=0;return;}
    if(scap){
        const std::size_t n=std::size_t(dot-place);
        const std::size_t copy=n<scap-1?n:scap-1;
        std::memcpy(server,place,copy);server[copy]=0;
    }
    if(ccap){
        const char* rest=dot+4;
        const std::size_t n=std::strlen(rest);
        const std::size_t copy=n<ccap-1?n:ccap-1;
        std::memcpy(chan,rest,copy);chan[copy]=0;
    }
}

bool loading(){return pend_auto||(pend_chan[0]&&std::strcmp(chat.chan,pend_chan)!=0)||
    (chat.target[0]&&std::strcmp(chat.target,"-")&&std::strcmp(chat.chan,chat.target)!=0);}
bool chat_ready(){return chat.kind!='-'&&!loading();}
int max_scroll(){return chat.n>kMsgRows?chat.n-kMsgRows:0;}
int men_shown(){return chat.nmen<kMsgRows?chat.nmen:kMsgRows;}

// Pending names belong only to an active request, never to a later account or Auto switch.
void clear_pending_chat(){
    pend_auto=false;pend_auto_rev=0;pend_chan[0]=pend_title[0]=pend_sub[0]=0;
}
void follow_latest(){
    scroll=0;msg_sel=-1;latest_pending=true;latest_revision=chat.revision;
}

// cmd.bin has one slot. Only Rooms refreshes wait for the core to read the last command.
bool send_command(Builder& b,const char* command){
    if(std::strncmp(command,"rooms ",6))rooms_after=frame_now+20;
    else if(frame_now<rooms_after||audio_pick.active){
        rooms.refresh=rooms_after;
        return false;
    }
    sent_at=frame_now;
    return b.send(command);
}

// Retire the core's optional full-text record on every reader exit. A successful
// chat command supersedes read 0 in the single-slot mailbox and retires it in core.
void close_reader(Builder& b,bool superseded=false){
    if(!men_reader)return;
    men_reader=reader_failed=false;reader_scroll=0;reader_deadline=reader_retry_at=0;rows_layout=0;
    if(!superseded)send_command(b,"read 0");
}
void close_picker(){
    picker=picker_wait=picker_failed=false;picker_retry_at=picker_deadline=0;target_sel=target_want=picker_rev=0;rows_layout=0;
}

// R20-16: use proportional advances rather than a fixed width per ASCII character.
// Nominal regular sans metrics in 1/1024 em, matching the PC preview font. Keep
// non-ASCII characters at one em; wrapping never needs delayed PUI measurement.
constexpr float kReaderSize=22,kReaderWidth=kRowW-48;
float reader_glyph_width(unsigned char c){
    static constexpr unsigned short advances[]={
        326,410,471,858,652,973,798,282,400,400,512,858,326,370,326,345,
        652,652,652,652,652,652,652,652,652,652,345,345,858,858,858,544,
        1024,700,702,715,788,647,589,794,770,302,302,672,570,884,766,806,
        618,806,712,650,626,750,700,1012,702,626,702,400,345,400,858,512,
        512,628,650,563,650,630,360,650,649,284,284,593,284,998,649,626,
        650,650,421,534,402,649,606,838,606,606,538,652,345,652,858
    };
    return c>=32&&c<=126?kReaderSize*advances[c-32]/1024.f:kReaderSize;
}

// Wrap complete UTF-8 characters to the same inner width as collapsed row text.
void wrap_reader(const char* text){
    reader_lines=0;int start=0;
    if(text[0]==TEXT_PICTURE_MARK){ // the core broke the lines: a mark and a picture's name for each
        const int all=int(std::strlen(text)),one=TEXT_PICTURE_KEY;
        while(reader_lines<all/one)reader_starts[reader_lines]=one*reader_lines,++reader_lines;
        start=one*reader_lines;
    }else
    while(text[start]&&reader_lines<1023){
        reader_starts[reader_lines++]=start;
        int at=start,space=-1;float width=0;
        while(text[at]){
            unsigned char c=static_cast<unsigned char>(text[at]);
            int bytes=c<0x80?1:c<0xe0?2:c<0xf0?3:4;
            int end=at+1;while(end<at+bytes&&text[end]&&(static_cast<unsigned char>(text[end])&0xc0)==0x80)++end;
            const float glyph=reader_glyph_width(c);
            if(width+glyph>kReaderWidth&&at>start)break;
            if(c==' ')space=at;
            width+=glyph;at=end;
        }
        start=text[at]&&space>start?space+1:at;
    }
    reader_starts[reader_lines]=start;
    const int limit=reader_lines>5?reader_lines-5:0;
    if(reader_scroll>limit)reader_scroll=limit;
    if(reader_scroll<0)reader_scroll=0;
}
// The last picture that could not be shown, and when on_tick may ask about it. The core knows whether it
// is only gone, and draws it again, or can't be shown here: then it sends the texts.
char unshown[TEXT_PICTURE_KEY]="";
std::uint64_t unshown_at=0;
// A person's text: a label, or the picture the core drew of a text the console's font lacks, tinted like it.
// before: words of ours that stay a label, the picture follows them. width: the room for both, when the
// style's box can be too wide for it: the picture is then smaller.
template<class Colour> // an Ink, or a Color no theme changes
bool put_text(Builder& b,void* label,void* picture,const char* text,Rect r,const Colour& c,const char* before="",float width=0,float size=0){
    const bool named=text[0]==TEXT_PICTURE_MARK;
    b.set_text(label,named?before:text);
    if(!named)return false;
    char p[160];path(p,sizeof p,kTexts,text+1);
    if(!picture||!b.set_image(picture,p)){ // it would still show an earlier text
        std::snprintf(unshown,sizeof unshown,"%.16s",text+1);
        return false;}
    float taken=0;
    for(const char* w=before;*w;++w){
        const auto c1=static_cast<unsigned char>(*w);
        if((c1&0xc0)!=0x80)taken+=(c1<128?reader_glyph_width(c1)/kReaderSize:0.62f)*size;
    }
    const float fit=width>0&&width-taken<r.w?(width-taken)/r.w:1;
    r={r.x+taken,r.y+r.h*(1-fit)/2,r.w*fit,r.h*fit};
    b.set_rect(picture,r);tint(b,picture,c);
    return true;
}
Rect text_rect(int style,float x,float y){return {x,y,float(kTextBoxes[style].w),float(kTextBoxes[style].h)};}
void render_reader(Builder& b,float y,const Men& m){
    const bool ready=!std::strcmp(chat.reader_id,m.id);
    const char* text=ready?chat.reader_text:m.text[0]==TEXT_PICTURE_MARK?"":m.text;
    wrap_reader(text);
    for(int i=0;i<5;i++){
        char body[512]="";const int line=reader_scroll+i;
        if(line<reader_lines){
            int end=reader_starts[line+1];while(end>reader_starts[line]&&text[end-1]==' ')--end;
            const int n=end-reader_starts[line];
            if(n<int(sizeof body)){std::memcpy(body,text+reader_starts[line],n);body[n]=0;}
        }
        const Rect at{kRowX+24,y+122+i*30,kReaderWidth,30};
        reader_is_pic[i]=put_text(b,reader_line[i],reader_pic[i],body,text_rect(TEXT_READER,at.x,at.y),kText);
        b.set_rect(reader_line[i],at);
    }
    char hint[96];
    if(ready)std::snprintf(hint,sizeof hint,"%d-%d / %d%s",reader_lines?reader_scroll+1:0,
        reader_scroll+5<reader_lines?reader_scroll+5:reader_lines,reader_lines,tr("  D-pad scroll  Triangle chat"));
    else std::snprintf(hint,sizeof hint,"%s%s",tr(reader_failed?"Text unavailable":"Loading text"),tr("  Triangle chat"));
    b.set_text(reader_hint,hint);b.set_rect(reader_hint,{kRowX+24,y+282,kRowW-48,30});
}

float pill_target(){return kPageX[page]+3;}
float pill_width(){return kPageX[page+1]-kPageX[page]-6;}
void render_tabs(Builder& b,bool on){
    show(b,tabs_bg,on);show(b,tab_on,on);
    for(void* w:page_word)show(b,w,on);
    const bool badge=on&&chat.unseen>0&&page!=2;
    show(b,tab_badge,badge);show(b,tab_count,badge);
    if(!on)return;
    b.set_rect(tabs_bg,{kRowX,kStripY,kRowW,kStripH});
    if(slide_t>=kSlide){pill_x=pill_target();pill_w=pill_width();b.set_rect(tab_on,{pill_x,kStripY+4,pill_w,56});} // else on_tick slides it
    for(int i=0;i<kPages;i++)
        b.set_rect(page_word[i],{kPageX[i],kStripY+14,kPageX[i+1]-kPageX[i]-(i==2&&badge?38:0),36});
    if(strip_page!=page||strip_language!=language||strip_badge!=badge){
        strip_page=page;strip_language=language;strip_badge=badge;
        float size=24; // the longest name's, for all four
        for(int i=0;i<kPages;i++){
            const float fit=fit_size(tr(kPageNames[i]),24,kPageX[i+1]-kPageX[i]-(i==2&&badge?38:12));if(fit<size)size=fit;}
        for(int i=0;i<kPages;i++){
            b.set_text(page_word[i],tr(kPageNames[i]));text_style(b,page_word[i],size,3,i==page?kStrong:kDim,1);}}
    if(badge){
        const Rect r{1700,kStripY+17,30,30};
        char n[16];
        if(chat.unseen>9)std::memcpy(n,"9+",3);
        else std::snprintf(n,sizeof n,"%d",chat.unseen);
        b.set_rect(tab_badge,r);b.set_rect(tab_count,r);b.set_text(tab_count,n);}
}

void layout_rows(Builder& b,int layout){
    if(rows_layout==layout)return;
    rows_layout=layout;
    for(int i=0;i<kMsgRows;i++){
        MsgRow& r=mrow[i];row_mine[i]=false;
        if(layout==1){
            const float y=kChatY+kChatStep*i;
            b.set_rect(r.bg,{kRowX,y,kRowW,kChatH});
            b.set_rect(r.avatar,{kRowX+16,y+23,80,80});
            b.set_rect(r.name,{kRowX+112,y+14,240,40});
            b.set_rect(r.time,{kRowX+kRowW-20-130,y+14,130,40});
            b.set_rect(r.text,{kRowX+112,y+66,kRowW-112-20,44});
            b.set_rect(r.chip,{kRowX+112,y+73,62,30});
        }else{
            const float y=kMenY+kMenStep*i;
            text_style(b,r.loc,19,0,kDim,0);
            b.set_rect(r.bg,{kRowX,y,kRowW,kMenH});
            b.set_rect(r.loc,{kRowX+24,y+14,kRowW-24-110-20,30});
            b.set_rect(r.time,{kRowX+kRowW-20-90,y+14,90,30});
            b.set_rect(r.avatar,{kRowX+24,y+58,56,56});
            b.set_rect(r.name,{kRowX+96,y+58,250,56});
            b.set_rect(r.text,{kRowX+24,y+122,kRowW-48,38});
        }}
}

// R20-17: picker reuses four row widgets and existing button hints.
float render_targets(Builder& b){
    show(b,head_icon,false);show(b,head_title,true);show(b,head_sub,true);
    show(b,in_field,false);show(b,in_text,false);show(b,in_kb,false);
    for(void* line:reader_line)show(b,line,false);for(void* pic:reader_pic)show(b,pic,false);show(b,reader_hint,false);
    b.set_text(head_title,tr("Choose chat"));b.set_rect(head_title,{kRowX,kHeadY,kRowW,38});
    char cue[96];
    if(picker_failed)std::snprintf(cue,sizeof cue,"%s",tr("Chats unavailable"));
    else if(picker_wait)std::snprintf(cue,sizeof cue,"%s",tr("Loading chats"));
    else std::snprintf(cue,sizeof cue,"%d-%d / %d%s",chat.ntargets?chat.target_offset+1:0,
        chat.target_offset+chat.ntargets,chat.target_total,tr("  Left/right page"));
    b.set_text(head_sub,cue);b.set_rect(head_sub,{kRowX,kHeadY+38,kRowW,30});
    if(target_sel<0)target_sel=0;
    if(target_sel>=chat.ntargets)target_sel=chat.ntargets?chat.ntargets-1:0;
    show(b,empty_text,picker_failed||(!picker_wait&&!chat.ntargets));
    if(picker_failed||!chat.ntargets){b.set_text(empty_text,tr(picker_failed?"Cross to retry":"No chats available"));b.set_rect(empty_text,{kRowX,kChatY+24,kRowW,40});}
    for(int i=0;i<kMsgRows;i++){
        MsgRow& r=mrow[i];const bool on=!picker_wait&&!picker_failed&&i<chat.ntargets;
        show(b,r.bg,on);show(b,r.name,on);show(b,r.text,on);
        show(b,r.avatar,false);show(b,r.time,false);show(b,r.chip,false);show(b,r.loc,false);show(b,r.name_pic,false);show(b,r.text_pic,false);show(b,r.loc_pic,false);
        if(!on)continue;
        const float y=kChatY+kChatStep*i;const Target& t=chat.targets[i];
        art(b,r.bg,"msg_row");b.set_rect(r.bg,{kRowX,y,kRowW,kChatH});
        b.set_rect(r.name,{kRowX+24,y+18,kRowW-48,40});b.set_text(r.name,t.title);
        b.set_rect(r.text,{kRowX+24,y+66,kRowW-48,40});b.set_text(r.text,place_text(t.sub));
        if(i==target_sel)b.set_rect(men_focus,{kRowX,y,kRowW,kChatH});
    }
    show(b,men_focus,!picker_wait&&!picker_failed&&chat.ntargets>0);
    if(reveal){show(b,head_title,false);show(b,head_sub,false);show(b,empty_text,false);show(b,men_focus,false);
        for(MsgRow& r:mrow){show(b,r.bg,false);show(b,r.name,false);show(b,r.text,false);show(b,r.name_pic,false);show(b,r.text_pic,false);}}
    rows_layout=0;
    return kChatY+kChatStep*3+kChatH;
}

bool rooms_ready(){return !rooms.stale&&chat.room_total>=0&&chat.room_offset==rooms.want;}
bool room_jump(){
    return rooms_ready()&&rooms.choice<0&&!rooms.ended.chan[0]&&chat.room_live>0&&chat.room_live<chat.room_total;
}
bool ours(const Room& r){return !std::strcmp(r.chan,chat.call);}
const char* room_action(){
    if(rooms.choice>=0)return TN("Select");
    if(rooms.join_until)return nullptr;
    if(!rooms_ready())return rooms.deadline?nullptr:TN("Retry");
    if(rooms.ended.chan[0])return TN("Refresh");
    if(rooms.sel>=chat.nrooms||ours(chat.rooms[rooms.sel]))return nullptr;
    return rooms.error[0]&&!std::strcmp(rooms.joining,chat.rooms[rooms.sel].chan)?TN("Retry"):TN("Join");
}

// The core lists the user as "You", before the others.
void own_name(const char* names,char* out,std::size_t cap){
    std::size_t n=0;out[0]=0;
    const bool other=*names==' ';names+=other; // the core's sign that this "You" is somebody's name
    while(*names){
        const char* end=std::strstr(names,", ");
        const int len=int(end?end-names:std::ptrdiff_t(std::strlen(names)));
        const bool me=!n&&!other&&len==3&&!std::strncmp(names,"You",3);
        const int wrote=std::snprintf(out+n,cap-n,"%.*s%s",me?64:len,me?tr("You"):names,end?", ":"");
        if(wrote<0||std::size_t(wrote)>=cap-n)return;
        n+=std::size_t(wrote);names+=len+(end?2:0);
    }
}

// Leave the overflow count visible even when PUI would trim the names.
void room_names(const Room& r,char* out,std::size_t cap){
    char names[sizeof r.names+32];own_name(r.names,names,sizeof names);
    char suffix[20]="";
    if(r.count>3)std::snprintf(suffix,sizeof suffix," +%d",r.count-3);
    float width=help_width(suffix,22);
    int n=0,fit=0;
    for(;names[n];n++){
        const auto c=static_cast<unsigned char>(names[n]);
        if((c&0xc0)==0x80)continue;
        if(width<=kReaderWidth-22)fit=n;
        width+=reader_glyph_width(c);
        if(width>kReaderWidth)break;
    }
    std::snprintf(out,cap,"%.*s%s%s",names[n]?fit:n,names,names[n]?"…":"",suffix);
}

// Split the available width, giving either short name's spare space to the other.
void switch_line(char (&line)[144],const char* prefix,const char* room,const char* server,float size){
    const char* sep=*server?": ":"";
    char a[68],b[68];
    std::snprintf(a,sizeof a,"%s",room);
    std::snprintf(b,sizeof b,"%s",server);
    int na=std::strlen(a),nb=std::strlen(b);
    for(;;){
        std::snprintf(line,sizeof line,"%s%s%s%s",prefix,a,sep,b);
        if(help_width(line,size)<=471)return;
        if(help_width(a,size)>help_width(b,size)){
            na=cp_before(a,na);std::strcpy(a+na,"…");
        }else{
            nb=cp_before(b,nb);std::strcpy(b+nb,"…");
        }
    }
}

// The shared page and settings widgets have been hidden. Lay out even during reveal.
float render_rooms(Builder& b){
    room_layout=true;rows_layout=0;
    const bool on=!reveal;
    if(rooms.choice>=0){
        const Room& r=chat.rooms[rooms.sel];
        // Name and server from the same record: st.call comes from another file and may be a call behind.
        const char* source=chat.call_name[0]?chat.call_name:tr("your call");
        // A picture stands alone; then the server you would go to has the line below.
        const auto words=[](const char* s){return s[0]==TEXT_PICTURE_MARK?"":s;};
        char from[144],to[144];
        switch_line(from,tr("From "),words(source),words(source)[0]?words(chat.call_server):"",24);
        switch_line(to,tr("To "),words(r.name),words(r.name)[0]&&r.guild[0]?words(r.server):"",25);
        b.set_text(head_title,tr("Switch calls?"));b.set_rect(head_title,{1371,138,471,54});show(b,head_title,on);
        const bool from_pic=put_text(b,reader_line[0],reader_pic[0],words(source)[0]?from:source,text_rect(TEXT_ROOM,1371,205),kText,from,471,24);
        const bool to_pic=put_text(b,reader_line[1],reader_pic[1],words(r.name)[0]?to:r.name,text_rect(TEXT_ROOM,1371,246),kStrong,to,471,25);
        const bool below=r.guild[0]&&(!words(r.name)[0]||!words(r.server)[0]);
        b.set_rect(reader_line[2],{1371,284,471,30});text_style(b,reader_line[2],19,0,kDim,0);
        const bool server_pic=put_text(b,reader_line[2],reader_pic[2],below?r.server:"",text_rect(TEXT_SERVER,1371,284),kDim);
        show(b,reader_pic[0],on&&from_pic);show(b,reader_pic[1],on&&to_pic);
        show(b,reader_line[2],on&&below);show(b,reader_pic[2],on&&server_pic);
        b.set_rect(reader_line[0],{1371,205,471,38});
        text_style(b,reader_line[0],24,0,kText,0);
        b.set_rect(reader_line[1],{1371,246,471,42});
        text_style(b,reader_line[1],25,3,kStrong,0);
        for(int i=0;i<2;i++){
            const float y=324+i*kItemStep;
            b.set_rect(set_bg[i],{kRowX,y,kRowW,kItemH});
            setting_label(b,set_name[i],tr(i?"Switch":"Stay"),1369,y,475,22,3,0);
            show(b,set_bg[i],on);show(b,set_name[i],on);show(b,reader_line[i],on);
        }
        b.set_rect(set_focus,{kRowX,324+kItemStep*rooms.choice,kRowW,kItemH});show(b,set_focus,on);
        return 514;
    }
    const bool ended=rooms.ended.chan[0]!=0;
    const int count=chat.nrooms+ended;
    if(!count||(!rooms_ready()&&!rooms.deadline)){
        b.set_text(empty_text,tr(rooms_ready()?"No rooms available":rooms.deadline?"Finding rooms…":"Couldn’t load rooms"));
        b.set_rect(empty_text,{kRowX,170,kRowW,48});show(b,empty_text,on);
        const char* const sub=tr(rooms_ready()?"No live calls or voice rooms to join.":"Voice rooms and group calls appear here.");
        b.set_text(head_sub,sub);
        b.set_rect(head_sub,{kRowX,224,kRowW,36});text_style(b,head_sub,fit_size(sub,20,kRowW),0,kDim,1);show(b,head_sub,on);
        return 306;
    }
    const int n=count<kMsgRows?count:kMsgRows;
    if(rooms.sel>=count)rooms.sel=count-1;
    if(rooms.top>count-n)rooms.top=count-n;
    if(rooms.sel<rooms.top)rooms.top=rooms.sel;
    if(rooms.sel>=rooms.top+n)rooms.top=rooms.sel-n+1;
    const int first=chat.room_offset+rooms.top, total=chat.room_total+ended;
    const int live=chat.room_live+(ended&&rooms.ended.count);
    float end=114;
    char label[96];
    bool other=false;
    for(int i=0;i<n;i++){
        if(i)end+=10;
        const int at=rooms.top+i;
        const bool selected=at==rooms.sel,gone=selected&&ended;
        const Room& r=gone?rooms.ended:chat.rooms[at-(ended&&at>rooms.sel)];
        const bool quiet=!r.count;
        if(!i&&(!live||!quiet)){
            std::snprintf(label,sizeof label,"%s · %d",tr("Live rooms"),live);
            b.set_text(live_heading,live?label:tr("No live rooms"));
            b.set_rect(live_heading,{1361,end+10,491,36});text_style(b,live_heading,24,3,live?kOnline:kDim,0);
            show(b,live_heading,on);end+=54;
        }
        if(quiet&&!other){
            std::snprintf(label,sizeof label,"%s · %d",tr("Other rooms"),total-live);
            b.set_text(other_heading,label);b.set_rect(other_heading,{1361,end+10,491,36});
            show(b,other_heading,on);end+=54;other=true;
        }
        const bool mine=ours(r)&&!gone&&!quiet;
        const bool joining=!std::strcmp(rooms.joining,r.chan);
        const char* status=gone?tr("Room ended"):joining&&rooms.join_until?tr("Joining…"):
                           joining&&rooms.error[0]?tr(rooms.error):nullptr;
        MsgRow& w=mrow[i];const float y=end,h=quiet?116.f:kMenH;
        const float width=joining&&rooms.join_until?140.f:184.f;
        art(b,w.bg,"men_row");b.set_rect(w.bg,{kRowX,y,kRowW,h});
        b.set_rect(w.loc,{1371,y+14,quiet?(status?458-width:471):360,30});
        text_style(b,w.loc,19,0,kSoft,0);
        const bool loc_is_pic=put_text(b,w.loc,w.loc_pic,r.server,text_rect(TEXT_SERVER,1371,y+14),kSoft,"",quiet&&status?458-width:360);
        w.text_is_pic=false;
        if(!quiet){
            char num[16];std::snprintf(num,sizeof num,"%d",r.count);
            const char* const seats=gone?"":mine&&chat.call_state=='c'?tr("In call"):num;
            b.set_rect(w.time,{1756,y+14,86,30});text_style(b,w.time,fit_size(seats,19,86),0,mine?kOnline:kDim,2);
            b.set_text(w.time,seats);
            b.set_rect(w.text,{1371,y+120,471,38});text_style(b,w.text,22,0,status?kAccentInk:kText,0);
            const char* const others=std::strchr(r.names,TEXT_PICTURE_MARK);
            if(others&&!status){
                char you[72]="";if(others!=r.names)std::snprintf(you,sizeof you,"%s, ",tr("You"));
                w.text_is_pic=put_text(b,w.text,w.text_pic,others,text_rect(TEXT_PEOPLE,1371,y+120),kText,you,471,22);
            }else{
                char names[128];room_names(r,names,sizeof names);
                b.set_text(w.text,status?status:names);
            }
        }else if(status){
            b.set_rect(w.time,{1842-width,y+14,width,30});text_style(b,w.time,fit_size(status,22,width),0,kAccentInk,2);
            b.set_text(w.time,status);
        }
        b.set_rect(w.avatar,{1371,y+(quiet?54:62),42,42});art(b,w.avatar,r.guild[0]?"bars":"headphones");
        tint(b,w.avatar,mine?kOnline:kDim);
        b.set_rect(w.name,{1433,y+(quiet?47:54),409,56});
        w.name_is_pic=put_text(b,w.name,w.name_pic,r.name,text_rect(TEXT_ROOM,1433,y+(quiet?47:54)),kStrong);
        show(b,w.bg,on);show(b,w.loc,on);show(b,w.avatar,on);show(b,w.name,on);
        show(b,w.time,on&&(!quiet||status));show(b,w.text,on&&!quiet);
        show(b,w.name_pic,on&&w.name_is_pic);show(b,w.text_pic,on&&w.text_is_pic);show(b,w.loc_pic,on&&loc_is_pic);
        if(selected)b.set_rect(men_focus,{kRowX,y,kRowW,h});
        end+=h;
    }
    show(b,men_focus,on);
    char range[48];std::snprintf(range,sizeof range,"%d–%d / %d",first+1,first+n,total);
    text_style(b,chat_position,19,0,kDim,2);b.set_text(chat_position,range);
    b.set_rect(chat_position,{kRowX,end+4,kRowW,26});show(b,chat_position,on);
    return end;
}

// The rows' texts and pictures for the open tab; returns where the panel's content ends (0: neither tab).
float render_pages(Builder& b){
    const bool shown=open&&!settings;
    render_tabs(b,shown);
    show(b,live_heading,false);show(b,other_heading,false);
    if(room_layout&&(!shown||page!=3)){
        room_layout=false;
        text_style(b,head_sub,20,0,kDim,0);
        for(int i=0;i<3;i++)text_style(b,reader_line[i],kReaderSize,0,kText,0);
        for(MsgRow& r:mrow){
            text_style(b,r.time,19,0,kDim,2);text_style(b,r.text,24,0,kText,0);
            tint(b,r.avatar,kPlain);
        }
    }
    show(b,chat_position,shown&&page==1&&!picker&&!loading()&&chat.kind!='-'&&chat.n>0&&!reveal); // R20-18
    if(shown&&page==1&&picker)return render_targets(b);
    const bool chat_on=shown&&page==1,men_on=shown&&page==2,wait=chat_on&&loading();
    const bool rows_chat=chat_on&&!wait&&chat.kind!='-'&&chat.n>0;
    const bool rows_men=men_on&&chat.nmen>0;
    float end=0;
    // Chat's header and input row.
    show(b,head_icon,chat_on);show(b,head_title,chat_on);show(b,head_sub,chat_on);
    const bool input=chat_on&&chat_ready();
    show(b,in_field,input);show(b,in_text,input);show(b,in_kb,input);
    if(chat_on){
        if(wait){
            const bool requested=pend_auto||pend_chan[0];
            b.set_text(head_title,requested&&pend_title[0]?pend_title:tr("Loading chat"));
            b.set_text(head_sub,requested&&pend_sub[0]?pend_sub:tr("Switching destination"));
            art(b,head_icon,"hash_icon");
        }else if(chat.kind=='-'){
            b.set_text(head_title,tr("No chat"));b.set_text(head_sub,tr("Open one in Dcord"));
            art(b,head_icon,"hash_icon");
        }else{
            b.set_text(head_title,chat.title);b.set_text(head_sub,chat.kind=='d'?place_text(chat.sub):chat.sub);
            if(chat.kind=='d'&&chat.icon[0])set_face(b,head_icon,chat.icon);
            else art(b,head_icon,"hash_icon");
        }
        if(chat.send_error[0])b.set_text(head_sub,tr(chat.send_error));
        b.set_rect(head_icon,{kRowX+6,kHeadY,64,64});
        const float room=kRowW-88;
        b.set_rect(head_title,{kRowX+88,kHeadY-2,room,38});
        b.set_rect(head_sub,{kRowX+88,kHeadY+36,room,28});
        b.set_rect(in_field,{kRowX,kInputY+30,kRowW,kInputH});
        b.set_rect(in_text,{kRowX+24,kInputY+49,kRowW-24-76,48}); // PUI sets text high in its box
        b.set_rect(in_kb,{kRowX+kRowW-24-40,kInputY+51,40,30});
        char hint[100];std::snprintf(hint,sizeof hint,"%s%s",tr("Message "),chat.title);
        b.set_text(in_text,hint);
        end=chat.kind=='-'&&!wait?kHeadY+64+40:kInputY+30+kInputH;
    }
    // The shared rows.
    int shown_rows=0;
    if(rows_chat||rows_men)layout_rows(b,rows_chat?1:2);
    if(rows_chat){
        const int first=chat.n-kMsgRows-scroll>0?chat.n-kMsgRows-scroll:0;
        shown_rows=chat.n-first<kMsgRows?chat.n-first:kMsgRows;
        if(msg_sel<0||msg_sel>=chat.n)msg_sel=chat.n-1;
        char position[96];std::snprintf(position,sizeof position,"%d-%d / %d  %s",first+1,first+shown_rows,chat.n,
            tr(max_scroll()&&scroll==max_scroll()?"Oldest  R2 latest":scroll?"Older  R2 latest":"Latest"));
        text_style(b,chat_position,19,0,kDim,0);
        b.set_text(chat_position,position);b.set_rect(chat_position,{kRowX,kInputY-2,kRowW,28});
        b.set_rect(men_focus,{kRowX,kChatY+kChatStep*(msg_sel-first),kRowW,kChatH});
        for(int i=0;i<shown_rows;i++){
            const Msg& m=chat.msgs[first+i];MsgRow& r=mrow[i];
            art(b,r.bg,m.mine?"msg_row_me":"msg_row");
            set_face(b,r.avatar,m.avatar);
            const float y=kChatY+kChatStep*i,x=kRowX+112;
            r.name_is_pic=put_text(b,r.name,r.name_pic,m.name,text_rect(TEXT_CHAT_NAME,x,y+14),kStrong);
            r.text_is_pic=put_text(b,r.text,r.text_pic,m.text,text_rect(m.mine?TEXT_CHAT_MINE:TEXT_CHAT,x+(m.mine?72:0),y+66),kText);
            b.set_text(r.time,m.time);
            if(row_mine[i]!=m.mine){row_mine[i]=m.mine;
                b.set_rect(r.text,{kRowX+112+(m.mine?72:0),kChatY+kChatStep*i+66,kRowW-112-20-(m.mine?72:0),44});}
        }
    }else if(rows_men){
        if(men_sel>=chat.nmen)men_sel=chat.nmen-1;
        if(men_sel<0)men_sel=0;
        shown_rows=men_shown();
        if(men_reader&&shown_rows>3)shown_rows=3;
        const int max_top=chat.nmen-shown_rows;
        if(men_top>max_top)men_top=max_top;
        if(men_top<0)men_top=0;
        if(men_sel<men_top)men_top=men_sel;
        if(men_sel>=men_top+shown_rows)men_top=men_sel-shown_rows+1;
        float y=kMenY;
        for(int i=0;i<shown_rows;i++){
            const Men& m=chat.men[men_top+i];MsgRow& r=mrow[i];
            const bool reading=men_reader&&men_top+i==men_sel;
            const float height=reading?326:kMenH;
            b.set_rect(r.bg,{kRowX,y,kRowW,height});
            b.set_rect(r.loc,{kRowX+24,y+14,kRowW-154,30});
            b.set_rect(r.time,{kRowX+kRowW-110,y+14,90,30});
            b.set_rect(r.avatar,{kRowX+24,y+58,56,56});
            b.set_rect(r.name,{kRowX+96,y+58,250,56});
            b.set_rect(r.text,{kRowX+24,y+122,kRowW-48,38});
            if(men_top+i==men_sel)b.set_rect(men_focus,{kRowX,y,kRowW,height});
            if(reading)render_reader(b,y,m);
            r.name_is_pic=put_text(b,r.name,r.name_pic,m.name,text_rect(TEXT_MENTION_NAME,kRowX+96,y+58),kStrong);
            r.text_is_pic=put_text(b,r.text,r.text_pic,m.text,text_rect(TEXT_MENTION,kRowX+24,y+122),kText);
            y+=height+10;
            art(b,r.bg,"men_row");
            set_face(b,r.avatar,m.avatar);
            b.set_text(r.loc,place_text(m.place));b.set_text(r.time,m.age);
        }
        end=y-10;
    }
    for(int i=0;i<kMsgRows;i++){
        MsgRow& r=mrow[i];
        const bool on=i<shown_rows&&(rows_chat||rows_men);
        show(b,r.bg,on);show(b,r.avatar,on);show(b,r.name,on);show(b,r.time,on);
        const bool line=on&&!(rows_men&&men_reader&&men_top+i==men_sel);
        show(b,r.text,line);show(b,r.text_pic,line&&r.text_is_pic);show(b,r.name_pic,on&&r.name_is_pic);
        show(b,r.chip,on&&rows_chat&&row_mine[i]);show(b,r.loc,on&&rows_men);show(b,r.loc_pic,false);
    }
    show(b,men_focus,rows_men||(rows_chat&&msg_sel>=chat.n-kMsgRows-scroll&&msg_sel<chat.n-scroll));
    for(int i=0;i<5;i++){const bool on=rows_men&&men_reader&&!reveal;show(b,reader_line[i],on);show(b,reader_pic[i],on&&reader_is_pic[i]);}
    show(b,reader_hint,rows_men&&men_reader&&!reveal);
    // The empty states.
    const char* none=wait?TN("Loading\xe2\x80\xa6"):(chat_on&&chat.kind!='-'&&!chat.n)?TN("No messages yet"):(men_on&&!chat.nmen)?TN("No mentions"):nullptr;
    show(b,empty_text,none!=nullptr);
    if(none){
        b.set_text(empty_text,tr(none));
        const float y=chat_on?kChatY+kChatStep*1:kMenY+20;
        b.set_rect(empty_text,{kRowX,y,kRowW,44});}
    if(men_on&&!chat.nmen)end=kMenY+110;
    if(reveal){ // the new page is laid out (and the panel sized for it); it shows next frame
        void* const heads[]={head_icon,head_title,head_sub,in_field,in_text,in_kb,men_focus,empty_text,chat_position};
        for(void* w:heads)show(b,w,false);
        for(MsgRow& r:mrow){void* const parts[]={r.bg,r.avatar,r.name,r.time,r.text,r.chip,r.loc,r.name_pic,r.text_pic,r.loc_pic};for(void* w:parts)show(b,w,false);}}
    return end;
}

// The timer's box ends at the cards' edge; the clock sits before it, centred on the digits.
void place_timer(Builder& b){
    // A right-aligned label keeps ~7 px after its text (the same photo): the box ends past the cards' edge by that.
    const float w=timer_w+8,right=kRowX+kRowW+7;
    // Measured on the console (a straight-on photo, the 132 px card as the ruler): at +2 the
    // digits' baseline was 10 px above the title's, the clock's middle 12 px below the digits'.
    b.set_rect(timer,{right-w,kTitleY+12,w,kTitleH});
    b.set_rect(clock,{right-w-34,kTitleY+16,26,26});
}

void place_call_title(Builder& b,bool range){
    const float edge=kRowX+kRowW+7-timer_w-8-34-12; // before the clock
    const float right=edge<1708?edge:1708;
    const float width=(range?right-135:edge)-kDockX-37;
    b.set_rect(title,{kDockX+37,kTitleY,width,kTitleH});
    title_is_pic=put_text(b,title,title_pic,st.call,text_rect(TEXT_CALL,kDockX+37,kTitleY),kStrong,"",width);
    if(range)b.set_rect(chat_position,{right-132,kTitleY+8,132,32});
}

// Settings and page visibility have already run. Their widgets draw above the call rows.
void render_controls(Builder& b,const Member& m,float y){
    for(int i=0;i<2;i++){
        const float top=y+i*kItemStep;
        b.set_rect(set_bg[i],{kRowX,top,kRowW,kItemH});
        setting_label(b,set_name[i],tr(i?"Mute for me":"Volume"),kRowX+22,top,260,22,3,0);
        show(b,set_bg[i],true);show(b,set_name[i],true);
    }
    char value[8];std::snprintf(value,sizeof value,"%d%%",m.gain());
    setting_label(b,set_value[0],value,kRowX+430,y,67,21,0,2);
    place_slider(b,0,0,y,m.gain()/200.f);
    b.set_rect(set_toggle[1],{kRowX+kRowW-82,y+kItemStep+14,60,34});
    art(b,set_toggle[1],m.mute()?"toggle_on":"toggle_off");
    b.set_rect(set_focus,{kRowX,y+kItemStep*control,kRowW,kItemH});
    void* const parts[]={set_value[0],set_toggle[1],slider_track[0],slider_fill[0],slider_knob[0],set_focus};
    for(void* w:parts)show(b,w,true);
}

int render_people(Builder& b,bool on){
    // A line from an older core still supplies read-only rows until a roster arrives.
    const int count=on?(chat.count?chat.count:st.count):0;
    const int limit=chat.count?kRows-(control>=0):kRows;
    const int n=count<limit?count:limit;
    if(on){
        if(person_top>count-n)person_top=count-n;
        if(person_sel>=0&&person_sel<person_top)person_top=person_sel;
        if(person_sel>=person_top+n)person_top=person_sel-n+1;
        const bool range=chat.count>n;
        place_call_title(b,range);
        if(range){
            char text[32];std::snprintf(text,sizeof text,"%d-%d / %d",person_top+1,person_top+n,count);
            text_style(b,chat_position,19,0,kDim,2);
            b.set_text(chat_position,text);show(b,chat_position,!reveal);
        }
        rows_layout=0; // Mentions must restore its location labels, including their ink.
    }
    int slots=0;
    for(int i=0;i<kRows;i++){
        const bool used=i<n;
        show(b,row_bg[i],used);show(b,row_avatar[i],used);show(b,row_name[i],used);
        show(b,row_icon[i],used);
        if(!used){show(b,row_ring[i],false);continue;}
        const int index=person_top+i;
        const Member* m=chat.count?&chat.people[index]:nullptr;
        const Person& who=m?m->who:st.people[index];
        bool speaking=false;
        for(int j=0;j<st.count;j++)
            if(st.people[j].flag=='t'&&!std::strcmp(st.people[j].id,who.id))speaking=true;
        const bool selected=index==person_sel;
        const bool editing=m&&selected&&control>=0;
        char detail[96]="";
        if(m&&!editing){
            if(m->self)std::snprintf(detail,sizeof detail,"%s",tr("You"));
            else if(m->gain()!=100)std::snprintf(detail,sizeof detail,"%s%s%d%%",m->mute()?tr("Muted for me"):"",m->mute()?" · ":"",m->gain());
            else if(m->mute())std::snprintf(detail,sizeof detail,"%s",tr("Muted for me"));
        }
        const float y=kRowY+kRowStep*slots++;
        b.set_rect(row_bg[i],{kRowX,y,kRowW,kRowH});
        b.set_rect(row_avatar[i],{kRowX+16,y+13,kAvatar,kAvatar});
        b.set_rect(row_ring[i],{kRowX+16,y+13,kAvatar,kAvatar});
        b.set_rect(row_name[i],{kRowX+150,y+(detail[0]?21:40),280,52});
        b.set_rect(row_icon[i],{kRowX+kRowW-66,y+48,36,36});
        set_avatar(b,row_avatar[i],who);
        // An older roster's names come from the card's line.
        const bool named=put_text(b,row_name[i],mrow[i].name_pic,who.name,text_rect(m?TEXT_PERSON:TEXT_CARD,kRowX+150,y+(detail[0]?21:40)),kStrong);
        show(b,mrow[i].name_pic,named&&!reveal);
        art(b,row_icon[i],who.flag=='m'?"mic_off":who.flag=='d'?"headphones_off":"bars");
        tint(b,row_icon[i],speaking?kAccent:kDim);show(b,row_ring[i],speaking);
        if(detail[0]){
            void* loc=mrow[i].loc;
            b.set_rect(loc,{kRowX+150,y+73,300,32});
            text_style(b,loc,19,0,m->mute()&&!m->self?kAccentInk:kDim,0);
            b.set_text(loc,detail);show(b,loc,!reveal);
        }
        if(editing){render_controls(b,*m,y+kRowStep);++slots;}
        else if(selected){b.set_rect(men_focus,{kRowX,y,kRowW,kRowH});show(b,men_focus,true);}
    }
    return slots;
}

// The live badge at this moment: 1 is the open notch, 0 the light that stays.
float live_open(){
    const float t=float(frame_now-live_from),grow=t/kLiveGrow,shrink=live_lit?(t-kLiveHold)/kLiveGrow:0;
    const auto ease=[](float k){k=k<0?0:k>1?1:k;return 1-(1-k)*(1-k)*(1-k);};
    return ease(grow)-ease(shrink);
}
void place_live(Builder& b){
    const int place=st.set[kBadgePlace];
    const float measured=b.text_width(live_word); // a word's label is laid out a frame or two later
    if(measured>0&&measured<400)live_word_w=measured;
    const float notch=kNotchWord+live_word_w+kNotchPad,wide=notch+2*kNotchSide;
    const auto from_edge=[&](float y,float height){return place?1080-y-height:y;};
    const bool opening=float(frame_now-live_from)<kLiveHold;
    const float k=live_open(),calm=opening?0:1-k; // the notch widens and flattens into the light's shape
    const float h=opening?kNotchH*k:kBarH+(kNotchH-kBarH)*k,w=kLightW+(wide-kLightW)*k;
    b.set_rect(live_plate,{(1920-w)/2,from_edge(0,h),w,h});
    b.set_tint(live_plate,{16/255.f,17/255.f,19/255.f,0.92f*(calm>0.5f?2-2*calm:1)}); // the light comes first
    b.set_rect(live_light,{(1920-kLightW)/2,from_edge(0,kLightH),kLightW,kLightH});
    b.set_tint(live_light,{1,1,1,0.9f*(calm<0.5f?2*calm:1)}); // steady and a little dimmed: it stays for hours
    const float middle=from_edge(h/2,0),left=(1920-notch)/2; // of what the notch says
    b.set_rect(live_disc,{left+16,middle-14,28,28});b.set_rect(live_waves,{left+16,middle-14,28,28});
    b.set_rect(live_word,{left+kNotchWord,middle-14,400,36}); // a label's text sits 4 px above its box's middle
    const float said=h>kNotchH-10?(h-kNotchH+10)/10:0; // gone before the notch gets too flat for it
    b.set_tint(live_disc,{242/255.f,63/255.f,67/255.f,said});b.set_tint(live_waves,{1,1,1,said});
    if(said!=live_said)b.set_text_style(live_word,21,1,{1,1,1,said},0);
    live_said=said;
}

void render(Builder& b){
    const bool in_call=st.state=='c'||st.state=='j';

    // The live badge; the card's mode never gates it. Going live, or being live again after a
    // break, opens the notch. The panel hides the badge and does not start it over.
    const bool live=st.state!='x'&&st.live[0],live_on=live&&!open;
    if(live&&!live_was){live_from=frame_now;live_new=true;live_place=-1;}
    live_was=live;
    if(live_on){
        const int place=st.set[kBadgePlace];
        if(place!=live_place||!live_lit){ // not in place_live: a missing picture is asked for with the next news, not every frame
            live_place=place;
            if(!art(b,live_plate,place?"live_notch_bottom":"live_notch_top"))live_place=-1; // the other edge's: ask again
            live_lit=art(b,live_light,place?"live_light_bottom":"live_light_top");
        }
        b.set_text(live_word,tr("You're live"));place_live(b);
    }
    for(void* w:{live_plate,live_light,live_disc,live_waves,live_word})show(b,w,live_on);

    // C: "Always" lists the call (talkers first, as the core sends them).
    const bool always=st.set[3]==2;
    const int at=st.set[kCardCorner],opacity=st.set[kCardOpacity];
    const bool across=at>=kPlaceAcross;
    const int style=across?2:st.set[kCardStyle]; // the row has no room for names
    const CardLayout& layout=kCards[style];
    const bool names=layout.name_w>0,shadow=names&&opacity>=3;
    int talking=0;bool talks[kTalkRows]={};const char* said[kTalkRows]={};
    for(int i=0;i<st.count&&talking<kTalkRows;i++)
        if(always||st.people[i].flag=='t'){
            set_avatar(b,talk_avatar[talking],st.people[i]);
            said[talking]=st.people[i].name;
            talks[talking]=st.people[i].flag=='t';
            ++talking;}
    const bool card_on=!open&&in_call&&st.glance&&st.set[3]!=0&&talking>0;
    const float cw=layout.width+(across&&talking?kAcrossStep*(talking-1):0);
    const float ch=layout.padding+layout.step*(across?1:talking);
    const float cx=across?std::round((1920-cw)/2):at%2?1920-31-cw:31;
    const float inset=live_on&&at==kPlaceAcross+st.set[kBadgePlace]?kNotchH+14:34;
    const float cy=at<2||at==kPlaceAcross?inset:at<kPlaceSides||across?1080-inset-ch:std::round((1080-ch)/2);
    const int plate_rows=across?-talking:talking;
    const bool plate=card&&card_on&&opacity<4;
    if(plate&&(card_style!=style||card_rows!=plate_rows)){
        char bg[24];std::snprintf(bg,sizeof bg,"%s_%d",across&&talking>1?"glance_row":layout.art,talking);
        if(art(b,card,bg)){card_style=style;card_rows=plate_rows;}
    }
    card_waits=plate&&(card_style!=style||card_rows!=plate_rows);
    if(card)b.set_rect(card,{cx,cy,cw,ch});
    if(plate)b.set_tint(card,{1,1,1,1-0.25f*opacity});
    show(b,card,plate&&card_style==style&&card_rows==plate_rows);
    for(int i=0;i<kTalkRows;i++){
        const float c=cy+(layout.padding+layout.step)/2+(across?0:layout.step*i);
        const float x=cx+layout.ring_x+(across?kAcrossStep*i:0),d=layout.ring_size;
        b.set_rect(talk_avatar[i],{x+3,c-d/2+3,d-6,d-6});
        b.set_rect(talk_ring[i],{x,c-d/2,d,d});
        if(names)b.set_rect(talk_name[i],{cx+layout.name_x,c-18,layout.name_w,36});
        if(shadow)b.set_rect(talk_shadow[i],{cx+layout.name_x+1,c-16,layout.name_w,36});
        if(style==0)b.set_rect(talk_bars[i],{cx+256,c-15,30,30});
        const bool on=card_on&&i<talking;
        const bool name_pic=names&&i<talking&&put_text(b,talk_name[i],talk_pic[i],said[i],text_rect(TEXT_CARD,cx+layout.name_x,c-18),kPlain);
        const bool shadow_pic=shadow&&i<talking&&put_text(b,talk_shadow[i],talk_shadow_pic[i],said[i],text_rect(TEXT_CARD,cx+layout.name_x+1,c-16),Color{0,0,0,0.95f});
        show(b,talk_pic[i],on&&name_pic);show(b,talk_shadow_pic[i],on&&shadow_pic);
        show(b,talk_avatar[i],on);show(b,talk_ring[i],on&&talks[i]);
        show(b,talk_shadow[i],on&&shadow);show(b,talk_name[i],on&&names);
        show(b,talk_bars[i],on&&talks[i]&&style==0);}

    // A: the panel (call page, Chat, Mentions, Rooms, or the mini settings).
    const bool call_page=open&&!settings&&page==0;
    if(title_mode!=(settings?0:1)){ // the call page's title shares its line with the timer, under the tabs
        title_mode=settings?0:1;
        b.set_rect(title,settings?Rect{kDockX+37,kDockY+40,kDockW-74,54}:Rect{kDockX+37,kTitleY,kDockW-74-170,kTitleH});
        text_style(b,title,settings?40:32,1,kStrong);
        b.set_text_valign(title,settings?0:1);} // bottom-aligned with the timer on the call page only
    if(call_page&&!in_call)b.set_rect(title,{kDockX+37,kTitleY,kDockW-74-170,kTitleH}); // a call narrows it
    title_is_pic=false; // place_call_title
    if(settings||!in_call||st.call[0]!=TEXT_PICTURE_MARK)b.set_text(title,settings?tr("Settings"):in_call?st.call:tr("Not in a call"));
    if(std::strcmp(st.timer,timer_shown)){
        const bool format=std::strlen(st.timer)!=std::strlen(timer_shown);
        std::snprintf(timer_shown,sizeof timer_shown,"%s",st.timer);b.set_text(timer,st.timer);
        if(format){ // a new format: its widest text on the probe, measured two frames on (layout first)
            char widest[16];int i=0;for(;st.timer[i]&&i<15;i++)widest[i]=st.timer[i]==':'?':':'8';widest[i]=0;
            b.set_text(timer_probe,widest);probe_wait=2;
            timer_w=0;for(const char* c=st.timer;*c;c++)timer_w+=*c==':'?7:14; // until measured: 25 px digits
            place_timer(b);}}
    show(b,timer_probe,call_page&&in_call);
    const bool muted=st.me=='m'||st.me=='d';
    art(b,tile_icon[0],muted?"mic_off":"mic");
    tint(b,tile_icon[0],muted?kLeaveInk:kOnline);
    art(b,tile_icon[1],st.me=='d'?"headphones_off":"headphones");
    const char* const tile_words[kTiles]={tr(muted?"Unmute":"Mute"),tr(st.me=='d'?"Undeafen":"Deafen"),tr(st.live[0]?"Stop":"Go Live"),tr("Leave")};
    for(int i=0;i<kTiles;i++){b.set_text(tile_label[i],tile_words[i]);
        text_style(b,tile_label[i],fit_size(tile_words[i],19,kTileW-8),3,tile_ink(i),1);}
    b.set_text(tile_sub,st.live[0]?st.live:st.quality);
    float pages_end=render_pages(b);
    render_settings(b);
    const int n=render_people(b,call_page&&in_call);
    const bool room_page=open&&!settings&&page==3;
    if(room_page)pages_end=render_rooms(b);
    const float tiles_top=kRowY+kRowStep*n+(n?10:0);
    if(settings)place(b,0,settings_end());
    else if(page>0)place(b,0,pages_end);
    else if(in_call)place(b,tiles_top,tiles_top+kTileH);
    else place(b,0,kDockY+130);
    const bool tiles_on=call_page&&in_call;
    for(int i=0;i<kTiles;i++){show(b,tile[i],tiles_on);show(b,tile_icon[i],tiles_on);show(b,tile_label[i],tiles_on);}
    show(b,tile_sub,tiles_on);show(b,tile_focus,tiles_on&&person_sel<0);
    show(b,dock,open);show(b,dock_mid,open);show(b,dock_end,open);show(b,title,open&&(settings||page==0));show(b,title_pic,title_is_pic);show(b,clock,call_page&&in_call&&st.timer[0]);show(b,timer,call_page&&in_call);
    show(b,rule,open);

    // Hints: Cross, Circle and Options (Chat and Mentions: the action, L1/R1, Close); their words follow the page.
    const bool lists=!settings&&page>0;
    const char* action=person_sel<0?TN("Select"):control<0?TN("Volume"):control?TN("Toggle"):TN("Reset");
    if(room_page)action=room_action();
    set_hint(b,0,settings?TN("Select"):page==2?(men_reader?TN("Chat"):TN("Read")):page==1?(picker?(picker_failed?TN("Retry"):TN("Pick")):TN("Type")):action?action:"");
    art(b,hint_icon[0],!settings&&((page==1&&!picker)||(page==2&&men_reader))?"glyph_triangle":"glyph_cross");
    set_hint(b,1,(settings&&!expanded)||(!settings&&(men_reader||picker||control>=0||rooms.choice>=0))?TN("Back"):TN("Close"));
    const bool help_hint=settings&&!settings_help&&!expanded&&!recording&&selected_help();
    set_hint(b,2,help_hint?TN("Help"):lists?TN("Tabs"):TN("Settings"));
    art(b,hint_icon[2],help_hint?"glyph_triangle":lists?"chip_l1r1":"chip_options");

    const bool jump=room_page&&room_jump();
    set_hint(b,3,jump?(rooms.want+rooms.sel<chat.room_live?TN("Other"):TN("Live")):picker?TN("Auto"):TN("Chats"));
    art(b,hint_icon[3],picker?"glyph_triangle":"glyph_square");
    const bool act=settings?!settings_help:room_page?action!=nullptr:page==0||(page==1?(picker?(picker_failed||(!picker_wait&&target_sel>=0&&target_sel<chat.ntargets&&!chat.targets[target_sel].readonly)):chat_ready()):chat.nmen>0);
    const bool hints[4]={act,true,(!settings&&rooms.choice<0)||help_hint,jump||(!settings&&page==1&&!kb)}; // picker available even without a current destination
    for(int i=0;i<4;i++){
        const bool on=open&&hints[i];
        show(b,hint_icon[i],on);show(b,hint_text[i],on);}
    if(hints[0]&&hints[2]&&hints[3])share_hints(b);
    size_hints(b,hints);
    render_kb(b);
}

}  // namespace

void reset(){
    unshown[0]=0;unshown_at=sent_at=0;
    rooms=Rooms{};room_layout=false;chat.nrooms=chat.room_offset=chat.room_live=0;chat.room_total=-1;
    chat.room_focus[0]=0;
    rooms_after=last_join_seq=chat.join_seq=0;chat.join_room[0]=chat.room_error[0]=0;chat.call_state='-';
    person_sel=control=-1;person_top=stick_hold=0;chat.count=0;chat.call[0]=chat.since[0]=chat.call_server[0]=chat.call_name[0]=0;
    st=State{};chat.n=chat.nmen=chat.unseen=0;chat.kind='-';chat.chan[0]=chat.title[0]=chat.sub[0]=chat.icon[0]=chat.focus[0]=0;chat.send_error[0]=0;
    clear_pending_chat();latest_pending=false;latest_revision=0;
    msg_sel=-1;chat_position=live_heading=other_heading=nullptr;
    picker=picker_wait=picker_failed=pend_auto=false;picker_retry_at=picker_deadline=0;chat.account_epoch=chat.revision=0;chat.target[0]=0;
    target_sel=target_want=picker_rev=0;chat.ntargets=chat.target_offset=chat.target_total=chat.target_rev=0;chat.targets_loaded=false;
    men_reader=reader_failed=false;reader_deadline=reader_retry_at=0;reader_scroll=reader_lines=0;reader_hint=nullptr;for(void*& line:reader_line)line=nullptr;for(void*& pic:reader_pic)pic=nullptr;
    chat.reader_id[0]=chat.reader_text[0]=0;
    page=scroll=men_sel=men_top=0;men_id[0]=last_focus[0]=pend_chan[0]=0;reveal=0;pill_x=-1;slide_t=99;
    tabs_bg=tab_on=tab_badge=tab_count=head_icon=head_title=head_sub=men_focus=in_field=in_text=in_kb=empty_text=nullptr;
    for(void*& w:page_word)w=nullptr;
    for(MsgRow& r:mrow)r=MsgRow{};
    rows_layout=0;strip_page=-1;title_mode=1;for(bool& m:row_mine)m=false;
    kb_channel[0]=0;kb_title[0]=0;language=LANGUAGE_ENGLISH;
    for(KbDraft& d:kb_drafts)d=KbDraft{};
    kb_draft_clock=0;
    open=false;focus=0;stick=0;settings=false;settings_help=false;tab=row=option=0;expanded=false;frame_now=0;alive_at=0;seen[0]=0;
    for(Pending& p:pending)p=Pending{};
    audio_pick=audio_next=AudioPick{};
    recording=record_release=false;recorder=ButtonRecorder{};combo_save=recorded_combo=0;combo_next=combo_deadline=0;combo_status="";
    for(void*& w:combo_note)w=nullptr;
    chip_l1=chip_r1=set_focus=drop_bg=drop_on=drop_check=nullptr;
    for(int i=0;i<kTabCount;i++)tab_pill[i]=tab_word[i]=nullptr;
    for(int i=0;i<kSettingRows;i++)set_bg[i]=set_name[i]=set_value[i]=set_chevron[i]=set_toggle[i]=nullptr;
    for(int i=0;i<kSliders;i++)slider_track[i]=slider_fill[i]=slider_knob[i]=nullptr;
    for(int j=0;j<kOptions;j++)drop_word[j]=nullptr;
    nitro_note[0]=nitro_note[1]=nullptr;
    kb=false;kb_text[0]=0;kb_len=kb_chars=kb_caret=0;kb_shift=kb_page=0;kb_row=1;kb_col=0;kb_x=0.5f;kb_sx=kb_sy=0;
    kb_field=kb_input=kb_pages=kb_hl=kb_destination=kb_measure=kb_bar=nullptr;kb_blink=kb_hold=0;kb_shown[0]=0;kb_style=-1;
    title_is_pic=false;dock=dock_mid=dock_end=title=title_pic=clock=timer=timer_probe=tile_sub=tile_focus=rule=nullptr;std::snprintf(timer_shown,sizeof timer_shown,"\x01");probe_wait=0;timer_w=0;
    theme=0;for(Worn& wear:worn)wear=Worn{};
    card=live_plate=live_light=live_disc=live_waves=live_word=nullptr;live_was=live_new=live_lit=false;live_from=0;live_place=-1;live_said=-1;live_word_w=110;
    card_style=-1;card_rows=0;card_waits=false;
    for(int i=0;i<kRows;i++)row_bg[i]=row_avatar[i]=row_ring[i]=row_name[i]=row_icon[i]=nullptr;
    for(int i=0;i<kTiles;i++)tile[i]=tile_icon[i]=tile_label[i]=nullptr;
    for(int i=0;i<4;i++)hint_icon[i]=hint_text[i]=nullptr;
    for(int i=0;i<kTalkRows;i++)talk_avatar[i]=talk_ring[i]=talk_shadow[i]=talk_name[i]=talk_shadow_pic[i]=talk_pic[i]=talk_bars[i]=nullptr;
}

bool build(Builder& b){
    // A: the panel, back to front.
    dock=image(b,{kDockX,kDockY,kDockW,40},"dock_top");
    dock_mid=image(b,{kDockX,kDockY+40,kDockW,kDockH-80},"dock_mid");
    dock_end=image(b,{kDockX,kDockY+kDockH-40,kDockW,40},"dock_bottom");
    title=label(b,{kDockX+37,kTitleY,kDockW-74-170,kTitleH},32,1,kStrong); // the call page's: under the tabs, with the timer at its right
    title_pic=b.add_image({kDockX+37,kTitleY,1,1},"");
    clock=image(b,{kRowX+kRowW-130-34,kTitleY,26,26},"clock");
    tint(b,clock,kDim);
    timer=label(b,{kRowX+kRowW-130,kTitleY+12,130,kTitleH},25,3,kDim,2); // right-aligned; placed by place_timer
    timer_probe=label(b,{kRowX,kTitleY,300,kTitleH},25,3,Color{1,1,1,0}); // inkless: measures the widest timer text
    b.set_text_valign(title,1);b.set_text_valign(timer,1); // accepted on 13.00, no visible effect: kept so every load matches the measured state
    for(int i=0;i<kRows;i++){
        const float y=kRowY+kRowStep*i;
        row_bg[i]=image(b,{kRowX,y,kRowW,kRowH},"row");
        row_avatar[i]=b.add_image({kRowX+16,y+13,kAvatar,kAvatar},"");
        row_ring[i]=image(b,{kRowX+16,y+13,kAvatar,kAvatar},"ring");
        row_name[i]=label(b,{kRowX+150,y+40,280,52},27,3,kStrong);
        row_icon[i]=image(b,{kRowX+kRowW-66,y+48,36,36},"bars");
    }
    const char* icons[kTiles]={"mic","headphones","golive","leave"};
    const char* tiles[kTiles]={"tile","tile","tile_live","tile_leave"};
    const Rect at{0,0,1,1}; // place() puts them under the rows
    for(int i=0;i<kTiles;i++){
        tile[i]=image(b,at,tiles[i]);
        tile_icon[i]=image(b,at,icons[i]);
        const Ink ink=tile_ink(i);
        tint(b,tile_icon[i],ink);
        tile_label[i]=label(b,at,19,3,ink,1);
    }
    tile_sub=label(b,at,14,0,kOnAccent,1);
    tile_focus=image(b,at,"tile_focus");
    rule=image(b,at,"line");
    const char* glyphs[4]={"glyph_cross","glyph_circle","chip_options","glyph_square"};
    const char* words[4]={"Select","Close","Settings","Chat"};
    for(int i=0;i<4;i++){
        hint_icon[i]=image(b,at,glyphs[i]);
        hint_text[i]=label(b,at,21,3,kText,0,words[i]);
    }

    for(void*& w:combo_note)w=label(b,{kRowX+22,kItemY,kRowW-44,32},23,0,kDim);
    // The mini settings, back to front (placed in render_settings).
    chip_l1=image(b,at,"chip_l1");chip_r1=image(b,at,"chip_r1");
    for(int i=0;i<kTabCount;i++){
        // Reuse the same rounded pill art, stretched to each name's width.
        tab_pill[i]=image(b,at,"pill_96");
        tab_word[i]=label(b,at,18,3,kStrong,1,kTabs[i].name);}
    for(int i=0;i<kSettingRows;i++){
        set_bg[i]=image(b,at,"setting_row");
        set_name[i]=label(b,at,22,3,kStrong);
        set_value[i]=label(b,at,21,0,kText,2);
        set_chevron[i]=image(b,at,"chevron_down");
        tint(b,set_chevron[i],kDim);
        set_toggle[i]=image(b,at,"toggle_off");}
    for(int i=0;i<kSliders;i++){
        slider_track[i]=image(b,at,"slider_track");slider_fill[i]=image(b,at,"slider_fill");
        slider_knob[i]=image(b,at,"slider_knob");}
    set_focus=image(b,at,"setting_focus");
    drop_bg=image(b,at,"dropdown_3");drop_on=image(b,at,"option_on");drop_check=image(b,at,"check");
    for(int j=0;j<kOptions;j++)drop_word[j]=label(b,at,21,3,kStrong);
    nitro_note[0]=label(b,at,19,3,kText,0,"Needs Nitro or a boosted server");
    nitro_note[1]=label(b,at,19,0,kDim);
    for(void* w:set_name)if(!w)return false;
    for(void* w:drop_word)if(!w)return false;

    // The live badge (place_live).
    live_plate=image(b,at,"live_notch_bottom");live_light=image(b,at,"live_light_bottom");
    live_disc=image(b,at,"live_disc");live_waves=image(b,at,"golive");live_word=label(b,at,21,1,Color{1,1,1,0});

    // C: the talking-only card.
    card=b.add_image(at,"");
    for(int i=0;i<kTalkRows;i++){
        talk_avatar[i]=b.add_image(at,"");
        talk_ring[i]=image(b,at,"ring_small");
        talk_shadow_pic[i]=b.add_image(at,"");
        talk_shadow[i]=label(b,at,21,3,{0,0,0,0.95f});
        talk_name[i]=label(b,at,21,3,kPlain);
        talk_pic[i]=b.add_image(at,"");
        talk_bars[i]=image(b,at,"bars");
        tint(b,talk_bars[i],kGlanceRing);
    }

    // The tabs, Chat, Mentions and Rooms (placed in render_pages).
    tabs_bg=image(b,{kRowX,kStripY,kRowW,kStripH},"tabs_bg");
    tab_on=image(b,at,"tab_on");
    for(int i=0;i<kPages;i++)page_word[i]=label(b,at,24,3,kDim,1,kPageNames[i]);
    tab_badge=image(b,at,"badge_dot");
    tab_count=label(b,at,18,1,kOnAccent,1);
    head_icon=image(b,at,"hash_icon");
    head_title=label(b,at,32,1,kStrong);
    head_sub=label(b,at,20,0,kDim);
    for(MsgRow& r:mrow){
        r.bg=image(b,at,"msg_row");
        r.avatar=b.add_image(at,"");
        r.name=label(b,at,25,3,kStrong);
        r.time=label(b,at,19,0,kDim,2);
        r.text=label(b,at,24,0,kText);
        r.chip=image(b,at,"chip_you");
        r.loc=label(b,at,19,0,kDim);
        r.name_pic=b.add_image(at,"");r.text_pic=b.add_image(at,"");r.loc_pic=b.add_image(at,"");}
    men_focus=image(b,at,"men_focus");
    for(void*& line:reader_line)line=label(b,at,kReaderSize,0,kText);for(void*& pic:reader_pic)pic=b.add_image(at,"");reader_hint=label(b,at,18,0,kDim);
    in_field=image(b,at,"chat_field");
    in_text=label(b,at,24,0,kDim);
    in_kb=image(b,at,"kb_glyph");
    tint(b,in_kb,kDim);
    empty_text=label(b,at,26,3,kDim,1);
    chat_position=label(b,at,19,0,kDim); // R20-18
    live_heading=label(b,at,24,3,kOnline);
    other_heading=label(b,at,24,3,kStrong);

    // The keyboard, on top of everything (placed in render_kb).
    kb_field=image(b,{kKbX,kKbFieldY,kKbW,kKbFieldH},"kb_field");
    kb_destination=label(b,{kKbX+28,kKbFieldY+3,kKbW-56,25},20,0,kDim);
    kb_input=label(b,{kKbX+28,kKbFieldY+28,kKbW-56,40},30,3,kStrong);
    kb_pages=image(b,{kKbX,kKbY,kKbW,kKbH},"kb_lower");
    kb_hl=image(b,at,"kb_hl_1");
    kb_measure=label(b,{kKbTextX,kKbFieldY+28,kKbW-56,40},kKbTextSize,3,Color{1,1,1,0});
    kb_bar=image(b,at,"kb_caret");tint(b,kb_bar,kAccent);

    // Text is the overlay's job; pictures may be missing on a firmware without ImageBox.
    if(!title||!timer||!tile_sub||!live_word)return false;
    for(void* w:row_name)if(!w)return false;
    for(void* w:tile_label)if(!w)return false;
    for(void* w:talk_name)if(!w)return false;
    for(void* w:talk_shadow)if(!w)return false;
    if(!kb_input||!head_title||!in_text||!empty_text||!tab_count||!reader_hint||!chat_position||!live_heading||!other_heading)return false;
    for(void* line:reader_line)if(!line)return false;
    for(const MsgRow& r:mrow)if(!r.name||!r.time||!r.text||!r.loc)return false;
    for(void* w:page_word)if(!w)return false;
    for(void* w:combo_note)if(!w)return false;
    render(b);
    return true;
}

namespace {
bool audio_option_present(int dir,const AudioOption& d){
    if(dir<0||dir>1)return false;
    const AudioList& list=st.audio[dir];
    for(int i=0;i<list.count;i++){
        const AudioOption& o=list.options[i];
        if(o.choice==d.choice&&(d.choice!=4||(o.vid==d.vid&&o.pid==d.pid)))return true;
    }
    return false;
}
// cmd.bin holds one command: wait for the core's echoed identity before the next write.
void send_audio(Builder& b){
    if(!audio_pick.active){
        if(!audio_next.active)return;
        audio_next.next=audio_pick.next;audio_next.until=frame_now+600;
        audio_pick=audio_next;audio_next.active=false;
    }
    if(frame_now>=audio_pick.until||!st.audio_wire||!audio_option_present(audio_pick.direction,audio_pick.device)){
        audio_pick.active=false;return;
    }
    if(frame_now<audio_pick.next)return;
    const AudioOption& d=audio_pick.device;
    char command[48];
    bool final_step=false;
    if(d.choice==4&&st.audio_vid[audio_pick.direction]!=d.vid)std::snprintf(command,sizeof command,"set usb_%s_vid %d",audio_pick.direction?"out":"in",d.vid);
    else if(d.choice==4&&st.audio_pid[audio_pick.direction]!=d.pid)std::snprintf(command,sizeof command,"set usb_%s_pid %d",audio_pick.direction?"out":"in",d.pid);
    else{
        std::snprintf(command,sizeof command,"set %s %d",audio_pick.direction?"speaker":"microphone",d.choice);
        final_step=true;
    }
    if(send_command(b,command)&&final_step)audio_pick.active=false;
    audio_pick.next=frame_now+30;
}
// The buttons that open the menu; none while it is switched off, so the game keeps them all.
void listen(Builder& b){b.set_open(st.set[kMenu]?st.set[kOpenMode]:-1,std::uint32_t(st.set[kOpenCombo]));}

void apply(int s,int v,Builder& b){
    const Setting& set=kSettings[s];
    v=v<set.min?set.min:v>set.max?set.max:v;
    if(v==st.set[s])return;
    st.set[s]=v;
    pending[s]={v,frame_now+kPendingFrames};
    char command[48];std::snprintf(command,sizeof command,"set %s %d",set.key,v);
    send_command(b,command);
    if(s==5)b.set_hold((v+3)*100);
    if(s==kOpenMode||s==kOpenCombo)listen(b);
}

// Typing. ponytail: no caret blink, no key repeat.
void kb_type(const char* s){
    const int n=int(std::strlen(s));
    if(kb_chars>=kKbMax||kb_len+n>int(sizeof kb_text)-1)return;
    std::memmove(kb_text+kb_caret+n,kb_text+kb_caret,std::size_t(kb_len-kb_caret+1));
    std::memcpy(kb_text+kb_caret,s,std::size_t(n));
    kb_len+=n;kb_caret+=n;kb_chars++;
    if(kb_shift==1&&n==1&&s[0]>='A'&&s[0]<='Z')kb_shift=0; // one-shot: used by a letter
}
void kb_erase(){
    if(!kb_caret)return;
    const int p=cp_before(kb_text,kb_caret);
    std::memmove(kb_text+p,kb_text+kb_caret,std::size_t(kb_len-kb_caret+1));
    kb_len-=kb_caret-p;kb_caret=p;kb_chars--;
}
void kb_move_caret(int dir){
    if(dir<0&&kb_caret)kb_caret=cp_before(kb_text,kb_caret);
    else if(dir>0&&kb_caret<kb_len){int n;cp_at(kb_text,kb_caret,&n);kb_caret+=n;}
}
void kb_shift_key(){if(!kb_page)kb_shift=kb_shift==0?1:kb_shift==1?2:0;} // twice in a row: caps lock

void kb_send(Builder& b){
    if(!kb_len||!kb_channel[0])return;
    if(!b.send_text(kb_text,kb_channel))return;
    kb_clear_draft_slot(kb_channel);
    kb_text[0]=0;kb_len=kb_chars=kb_caret=0;kb_shift=0;kb_page=0;
    kb=false;
}

void kb_press(Builder& b){
    if(kb_row<4){char one[2];kb_type(key_text(kb_row,kb_col,one));return;}
    switch(kFuncs[kb_col].fn){
    case Fn::shift:kb_shift_key();break;
    case Fn::page:kb_page^=1;break;
    case Fn::space:kb_type(" ");break;
    case Fn::back:kb_erase();break;
    case Fn::left:kb_move_caret(-1);break;
    case Fn::right:kb_move_caret(1);break;
    case Fn::send:kb_send(b);break;}
}

// The keyboard's buttons (the panel stays captured; Options taps do nothing here).
void kb_pad(std::uint32_t down,float lx,float ly,Builder& b){
    if(down&kCircle){kb=false;render(b);return;}
    int dx=((down&kRight)?1:0)-((down&kLeft)?1:0),dy=((down&kDown)?1:0)-((down&kUp)?1:0);
    // The stick: a step at once, then steps while held (after 300 ms; faster the further it
    // is pushed), along its stronger axis. Up is negative. The D-pad repeats in the engine.
    const float ax=lx<0?-lx:lx,ay=ly<0?-ly:ly,big=ax>ay?ax:ay;
    int sx=0,sy=0;
    if(big>kStickMove){if(ax>=ay)sx=lx<0?-1:1;else sy=ly<0?-1:1;}
    if(sx||sy){
        if(sx!=kb_sx||sy!=kb_sy){kb_sx=sx;kb_sy=sy;kb_hold=0;dx+=sx;dy+=sy;}
        else{const int every=big>0.95f?4:big>0.8f?6:9;if(++kb_hold>=18&&(kb_hold-18)%every==0){dx+=sx;dy+=sy;}}}
    else if(big<kStickRest){kb_sx=kb_sy=0;kb_hold=0;}
    dx=dx<0?-1:dx>0?1:0;dy=dy<0?-1:dy>0?1:0;
    if(!down&&!dx&&!dy)return;
    kb_blink=0;
    if(dx){const int n=key_count(kb_row);kb_col=((kb_col+dx)%n+n)%n;kb_x=key_center(kb_row,kb_col);}
    if(dy){const int r=kb_row+dy;if(r>=0&&r<5){kb_row=r;kb_col=key_near(r,kb_x);}}
    if(down&kSquare)kb_erase();
    if(down&kTriangle)kb_type(" ");
    if(down&kL1)kb_move_caret(-1);
    if(down&kR1)kb_move_caret(1);
    if(down&kL2)kb_shift_key();
    if(down&kCross)kb_press(b);
    if(down&kR2)kb_send(b);
    if(!kb){render(b);return;} // sent
    if(!(down&~(kLeft|kUp|kRight|kDown))){place_hl(b);show(b,kb_bar,true);return;} // a move only
    render_kb(b);
}

void mark_mentions_seen(Builder& b){
    if(open&&!settings&&page==2&&chat.unseen>0){chat.unseen=0;send_command(b,"seen");}
}

void close_settings(Builder& b){
    settings=false;
    if(page==3&&!rooms_ready()){rooms.refresh=frame_now;rooms.deadline=frame_now+180;}
    mark_mentions_seen(b);render(b);
}

// The mini settings' buttons. ponytail: the D-pad only; the stick moves the call page's tiles.
void settings_pad(std::uint32_t down,Builder& b){
    if(settings_help){
        if(down&kCircle){settings_help=false;render(b);}
        return;
    }
    if((down&kTriangle)&&!expanded&&selected_help()){
        settings_help=true;render(b);return;
    }
    const Tab& t=kTabs[tab];
    const int s=setting_at(t,row);
    const int move=((down&kDown)?1:0)-((down&kUp)?1:0);
    const int change=((down&kRight)?1:0)-((down&kLeft)?1:0);
    if(expanded){
        if(!can_open(s)){expanded=false;render(b);return;}
        const char* names[kOptions];int current=0;
        const int count=choices(s,names,current);
        if(!count){expanded=false;render(b);return;}
        if(option<0)option=0;
        if(option>=count)option=count-1;
        // Above 720p · 30 fps the note under the choices says what it needs; one Select picks.
        if(down&kCircle)expanded=false;
        else if(move&&count)option=((option+move)%count+count)%count;
        else if(down&kCross){
            if(s==kInput||s==kOutput){
                const int dir=s==kOutput;
                if(option>=0&&option<st.audio[dir].count){
                    const AudioOption d=st.audio[dir].options[option];
                    if(audio_next.direction==dir)audio_next.active=false; // this one is newer
                    if(audio_pick.active&&audio_pick.direction!=dir)audio_next={true,dir,d};
                    else if(d.choice==4){audio_pick={true,dir,d,frame_now,frame_now+600};send_audio(b);}
                    else{
                        audio_pick.active=false;
                        char command[48];std::snprintf(command,sizeof command,"set %s %d",dir?"speaker":"microphone",d.choice);
                        send_command(b,command);}
                }
            }
            else if(s>=0)apply(s,kSettings[s].min+option,b);
            else{
                char command[48];
                if(option>=st.devices)std::snprintf(command,sizeof command,"bt disconnect");
                else std::snprintf(command,sizeof command,"bt connect %s",st.dev_addr[option]);
                if(option>=st.devices||std::strcmp(st.dev_addr[option],st.connected))send_command(b,command);}
            expanded=false;}
        render(b);return;}
    if(down&kCircle){close_settings(b);return;}
    const int switch_tab=((down&kR1)?1:0)-((down&kL1)?1:0);
    if(switch_tab){tab=((tab+switch_tab)%kTabCount+kTabCount)%kTabCount;row=0;render(b);return;}
    const int n=rows_in(t);
    if(move&&n){row=((row+move)%n+n)%n;render(b);return;} // s is the old row: Cross in the same frame would open the new one with it
    if(s>=0&&change){
        const Kind k=kind_of(s);
        if(k==Kind::slider||k==Kind::stepper)apply(s,st.set[s]+change,b);}
    if(down&kCross){
        if(s==kSetButtons){
            recording=true;recorder=ButtonRecorder{};combo_status="";
            pending[kOpenMode]=Pending{};pending[kOpenCombo]=Pending{};
            b.set_recording(true);
        }else if(s==kBluetooth){
            st.bt_on=!st.bt_on;
            pending[kSettingCount]={st.bt_on,frame_now+kPendingFrames*4}; // the adapter takes a few seconds
            send_command(b,st.bt_on?"bt on":"bt off");}
        else if(s>=0&&kind_of(s)==Kind::toggle)apply(s,!st.set[s],b);
        else if(can_open(s)){
            const char* names[kOptions];int current=0;
            const int count=choices(s,names,current);
            if(count>0){expanded=true;option=(current>=0&&current<count)?current:0;}}}
    if(change||(down&kCross))render(b);
}
}  // namespace

// Renew while viewing. A pending join can move outside the current window.
void request_rooms(Builder& b,bool follow=false){
    const char* id="";
    if(rooms.join_until&&rooms.follow_join)id=rooms.joining;
    else if(follow&&rooms.target<0&&(rooms.stale||chat.room_offset||chat.room_total>kRoomMax)){
        if(rooms.ended.chan[0])id=rooms.ended.chan;
        else if(rooms.sel<chat.nrooms)id=chat.rooms[rooms.sel].chan;
    }
    char command[48];std::snprintf(command,sizeof command,"rooms %d%s%s",rooms.want,*id?" ":"",id);
    rooms.refresh=frame_now+(rooms_ready()?240:60);
    send_command(b,command);
}

void load_rooms(int offset,int sel,Builder& b,int slot=0){
    rooms.want=offset;rooms.choice=-1;rooms.ended={};
    rooms.deadline=frame_now+180;
    rooms.target=sel;rooms.slot=slot;
    if(rooms_ready()){
        rooms.sel=sel;rooms.top=sel-slot;rooms.target=-1;
        rooms.enter=false;
    }
    if(!rooms.join_until){rooms.error[0]=rooms.joining[0]=0;}
    request_rooms(b);
}

void jump_rooms(Builder& b){
    if(!room_jump())return;
    rooms.follow_join=false;
    const int at=rooms.want+rooms.sel<chat.room_live?chat.room_live:0;
    int top=at;
    if(top>chat.room_total-kMsgRows)top=chat.room_total>kMsgRows?chat.room_total-kMsgRows:0;
    if(top>=rooms.want&&(top+kMsgRows<=rooms.want+chat.nrooms||chat.nrooms==chat.room_total)){
        rooms.sel=at-rooms.want;rooms.top=top-rooms.want;rooms.refresh=frame_now+15;
    }else load_rooms(top,at-top,b);
    render(b);
}

int find_room(const Chat& feed,const char* channel,const char* guild=nullptr){
    for(int i=0;i<feed.nrooms;i++)
        if(!std::strcmp(channel,feed.rooms[i].chan)&&(!guild||!std::strcmp(guild,feed.rooms[i].guild)))return i;
    return -1;
}

void room_failure(const char* reason){
    rooms.join_until=0;
    std::snprintf(rooms.error,sizeof rooms.error,"%s",reason);
}

void rooms_pad(int dy,bool cross,Builder& b){
    if(rooms.choice>=0){
        if(dy){rooms.choice=dy>0;render(b);return;}
        if(!cross)return;
        const bool stay=rooms.choice==0;
        rooms.choice=-1;
        if(stay){render(b);return;}
    }else if(rooms_ready()&&rooms.ended.chan[0]&&(dy||cross)){
        rooms.ended={};
        if(dy<0&&rooms.sel)rooms.sel--;
        if(rooms.sel>=chat.nrooms)rooms.sel=chat.nrooms?chat.nrooms-1:0;
        if(!chat.nrooms&&rooms.want)load_rooms(0,0,b);
        else if(cross)request_rooms(b);
        render(b);return;
    }else if(dy&&rooms_ready()&&chat.nrooms){
        const int at=rooms.sel+dy;
        if(rooms.want+at<0||rooms.want+at>=chat.room_total)return;
        rooms.follow_join=false;
        if(at>=0&&at<chat.nrooms){
            rooms.sel=at;
            if(chat.room_total>kRoomMax)rooms.refresh=frame_now+15;
        }
        else{
            // Overlap three rows. A section jump can start off the five-row grid.
            const int step=kRoomMax-kMsgRows+1;
            if(at<0){
                const int back=rooms.want<step?rooms.want:step;
                load_rooms(rooms.want-back,back-1,b);
            }else load_rooms(rooms.want+step,kMsgRows-1,b,kMsgRows-1);
        }
        render(b);return;
    }else{
        if(!cross||!room_action())return;
        if(!rooms_ready()){
            rooms.deadline=frame_now+180;request_rooms(b,true);render(b);return;
        }
        if(chat.call[0]||st.state=='c'||st.state=='j'){
            rooms.choice=0;render(b);return;
        }
    }
    const Room& r=chat.rooms[rooms.sel];
    char command[48];std::snprintf(command,sizeof command,"join %s %s",r.guild[0]?r.guild:"0",r.chan);
    std::snprintf(rooms.joining,sizeof rooms.joining,"%s",r.chan);
    rooms.error[0]=0;rooms.accepted=rooms.saw_joining=false;rooms.follow_join=true;
    if(send_command(b,command))rooms.join_until=frame_now+60*21; // voice.c gives the gateway 20 s
    else room_failure(TN("Couldn’t join"));
    render(b);
}

void on_gesture(Gesture gesture,Builder& b){
    if(gesture==Gesture::ForcedClose){
        recording=record_release=false;recorder=ButtonRecorder{};
        combo_save=recorded_combo=0;combo_next=combo_deadline=0;combo_status="";
        b.set_recording(false);
        open=false;
    }else{
        if(recording||record_release)return;
        // The core is gone: nothing to show or do. Or the menu was switched off after the press.
        if(!open&&(st.state=='x'||!st.set[kMenu]))return;
        open=!open;
    }
    close_reader(b);close_picker();if(pend_auto){clear_pending_chat();latest_pending=false;}
    rooms.choice=-1;reveal=0;slide_t=kSlide;
    focus=0;stick=stick_hold=person_top=0;person_sel=control=-1;
    settings=false;settings_help=false;expanded=false;kb=false;page=0; // the draft stays
    b.set_capture(open);
    render(b);
}

// Switches the tab. Mentions seen: the badge goes and the core is told.
void set_page(int to,Builder& b){
    person_sel=control=-1;
    close_reader(b);close_picker();if(pend_auto){clear_pending_chat();latest_pending=false;}
    if(to!=3)rooms.choice=-1;
    if(to==3&&page!=to){
        rooms.follow_join=rooms.join_until!=0;rooms.enter=!rooms.follow_join;
        int sel=!chat.room_offset&&chat.nrooms>1&&ours(chat.rooms[0])?1:0;
        if(rooms.join_until){
            const int at=find_room(chat,rooms.joining);
            if(at>=0)sel=at;
        }
        load_rooms(rooms.join_until?chat.room_offset:0,sel,b,sel);
    }
    if(to!=page){reveal=2;pill_from=pill_x<0?pill_target():pill_x;width_from=pill_w;slide_t=0;}
    page=to;
    mark_mentions_seen(b);
    render(b);
}

void open_kb(const char* channel,const char* name,Builder& b){
    const char* next_chan=channel?channel:"";
    const char* next_name=name?name:"";
    if(std::strcmp(kb_channel,next_chan)!=0){
        kb_save_draft(kb_channel);
        kb_load_draft(next_chan);
        kb_shift=0;kb_page=0;
    }
    if(!next_chan[0])return;
    kb=true;std::snprintf(kb_channel,sizeof kb_channel,"%s",next_chan);std::snprintf(kb_title,sizeof kb_title,"%s",next_name);
    kb_x=key_center(kb_row,kb_col);render(b);
}

// R20-17: page requests fit existing 47-byte Command payload.
void request_targets(int offset,Builder& b){
    if(offset<0||offset>100000||offset%4)return;
    char command[48];std::snprintf(command,sizeof command,"targets %d",offset);
    if(!send_command(b,command))return;
    if(pend_auto){clear_pending_chat();latest_pending=false;}
    target_want=offset;picker=true;picker_rev=chat.target_rev;picker_failed=false;
    picker_wait=true;target_sel=0;picker_retry_at=frame_now+60;picker_deadline=frame_now+300;
    render(b);
}
void targets_pad(std::uint32_t down,Builder& b){
    if(down&kCircle){close_picker();render(b);return;}
    if(down&kTriangle){ // reachable unpin: core returns to current voice call/app chat
        if(!send_command(b,"chat back"))return;
        close_picker();clear_pending_chat();pend_auto=true;pend_auto_rev=chat.revision;
        picker_retry_at=frame_now+60;picker_deadline=frame_now+300;
        std::snprintf(pend_title,sizeof pend_title,"%s",tr("Automatic"));
        std::snprintf(pend_sub,sizeof pend_sub,"%s",tr("Call or app chat"));
        follow_latest();render(b);return;
    }
    if(picker_failed){if(down&(kCross|kSquare))request_targets(target_want,b);return;}
    if(picker_wait)return;
    if((down&kLeft)&&chat.target_offset>0){request_targets(chat.target_offset>4?chat.target_offset-4:0,b);return;}
    if((down&kRight)&&chat.target_offset+4<chat.target_total){request_targets(chat.target_offset+4,b);return;}
    const int move=((down&kDown)?1:0)-((down&kUp)?1:0);
    if(move){target_sel+=move;if(target_sel<0)target_sel=0;if(target_sel>=chat.ntargets)target_sel=chat.ntargets?chat.ntargets-1:0;render(b);}
    if((down&kCross)&&target_sel>=0&&target_sel<chat.ntargets&&!chat.targets[target_sel].readonly){
        const Target& t=chat.targets[target_sel];char command[48];
        std::snprintf(command,sizeof command,"target %s",t.chan);
        if(!send_command(b,command))return;
        std::snprintf(pend_chan,sizeof pend_chan,"%s",t.chan);std::snprintf(pend_title,sizeof pend_title,"%s",t.title);
        std::snprintf(pend_sub,sizeof pend_sub,"%s",t.sub);
        close_picker();pend_auto=false;follow_latest();render(b);
    }
}

// Chat: D-pad selects and scrolls; R2 jumps latest; Triangle types; Square picks destination.
void chat_pad(std::uint32_t down,Builder& b){
    // R20-18: selection moves within viewport, then scrolls at its edges.
    const int move=((down&kDown)?1:0)-((down&kUp)?1:0);
    if(chat_ready()&&chat.n&&(move||(down&kR2))){
        latest_pending=false;
        if(msg_sel<0||msg_sel>=chat.n)msg_sel=chat.n-1;
        if(down&kR2){msg_sel=chat.n-1;scroll=0;}
        else {
            msg_sel+=move;if(msg_sel<0)msg_sel=0;if(msg_sel>=chat.n)msg_sel=chat.n-1;
            const int first=chat.n>kMsgRows+scroll?chat.n-kMsgRows-scroll:0;
            if(msg_sel<first)scroll=chat.n-kMsgRows-msg_sel;
            if(msg_sel>=chat.n-scroll)scroll=chat.n-1-msg_sel;
            if(scroll<0)scroll=0;if(scroll>max_scroll())scroll=max_scroll();
        }
        render(b);
    }
    if((down&kTriangle)&&chat_ready())open_kb(chat.chan,chat.title,b);
    if(down&kSquare)request_targets(0,b); // R20-17
}

// Mentions: D-pad selects; Cross expands reader; Circle collapses; Triangle opens its chat.
void men_pad(std::uint32_t down,Builder& b){
    const int move=((down&kDown)?1:0)-((down&kUp)?1:0);
    if(men_reader){
        if(down&kCircle){close_reader(b);render(b);return;}
        if(move){reader_scroll+=move;render(b);return;}
    }
    if(move&&chat.nmen&&!men_reader){
        const int to=men_sel+move<0?0:men_sel+move>=chat.nmen?chat.nmen-1:men_sel+move;
        if(to!=men_sel){men_sel=to;std::snprintf(men_id,sizeof men_id,"%s",chat.men[to].id);render(b);}}
    if((down&kCross)&&!men_reader&&men_sel>=0&&men_sel<chat.nmen){
        const Men& m=chat.men[men_sel];char command[48];
        std::snprintf(command,sizeof command,"read %s",m.id);
        if(send_command(b,command)){men_reader=true;reader_failed=false;reader_deadline=frame_now+180;reader_retry_at=frame_now+60;reader_scroll=0;std::snprintf(men_id,sizeof men_id,"%s",m.id);render(b);}
        return;
    }
    if((down&kTriangle)&&men_reader&&men_sel>=0&&men_sel<chat.nmen){
        const Men& m=chat.men[men_sel];
        char command[64];
        if(std::snprintf(command,sizeof command,"chat %s %s",m.chan,m.id)>=48)return; // cmd.bin holds 47
        if(!send_command(b,command))return;
        close_reader(b,true);clear_pending_chat();latest_pending=false;
        std::snprintf(pend_chan,sizeof pend_chan,"%s",m.chan);
        char server[80],chan[80];split_place(m.place,server,sizeof server,chan,sizeof chan);
        std::snprintf(pend_title,sizeof pend_title,"%s",chan[0]?chan:m.name[0]==TEXT_PICTURE_MARK?"":m.name);
        std::snprintf(pend_sub,sizeof pend_sub,"%s",server[0]?server:tr("Direct message"));
        scroll=0;msg_sel=-1;last_focus[0]=0;
        set_page(1,b);}
}

int other_person(const Chat& roster,int i,int step){
    for(;i>=0&&i<roster.count;i+=step)if(!roster.people[i].self)return i;
    return -1;
}

void on_pad(std::uint32_t down,float lx,float ly,Builder& b){
    if(!open||recording||record_release||combo_save)return;
    const bool repeated=down&kPadRepeat;down&=~kPadRepeat; // the engine's repeat of a held button
    if(kb){kb_pad(down,lx,ly,b);return;}
    if(rooms.choice>=0){
        if(down&kCircle){rooms.choice=-1;render(b);return;}
        if(down&(kOptionsButton|kL1|kR1))return;
    }
    if(down&kOptionsButton){
        close_reader(b);person_sel=control=-1;settings_help=false;tab=row=0;expanded=false;
        if(settings)close_settings(b);
        else{settings=true;render(b);}
        return;
    }
    if(settings){settings_pad(down,b);return;}
    if(page==1&&picker&&(down&kCircle)){targets_pad(down,b);return;}
    if(page==2&&men_reader&&(down&kCircle)){men_pad(down,b);return;}
    if(control>=0&&(down&kCircle)){control=-1;render(b);return;}
    if(down&kCircle){on_gesture(Gesture::Chord,b);return;}
    if(down&(kL1|kR1)){ // a held L1/R1 does not cycle the tabs: only new presses switch
        const int by=((down&kR1)?1:0)-((down&kL1)?1:0);
        if(by&&!repeated){set_page((page+by+kPages)%kPages,b);return;}
        if(repeated)return;}
    if(page==1){if(picker)targets_pad(down,b);else chat_pad(down,b);return;}
    if(page==2){men_pad(down,b);return;}
    if(page!=3&&st.state!='c'&&st.state!='j')return;
    const float ax=lx<0?-lx:lx,ay=ly<0?-ly:ly;
    if(ax>kStickMove||ay>kStickMove){
        const int dir=ax>=ay?(lx<0?kLeft:kRight):(ly<0?kUp:kDown);
        if(dir!=stick){stick=dir;stick_hold=0;down|=dir;}
        else if(++stick_hold>=18&&(stick_hold-18)%5==0)down|=dir;
    }else if(ax<kStickRest&&ay<kStickRest)stick=0;
    const int dx=!!(down&kRight)-!!(down&kLeft),dy=!!(down&kDown)-!!(down&kUp);
    const bool cross=!repeated&&(down&kCross);
    if(page==3){
        if(down&kSquare){if(!repeated)jump_rooms(b);}
        else if(dy||cross)rooms_pad(dy,cross,b);
        return;
    }
    if(!dx&&!dy&&!cross)return;
    if(person_sel<0){
        if(dy<0){
            const int end=person_top+kRows<chat.count?person_top+kRows:chat.count;
            person_sel=other_person(chat,end-1,-1);
        }else if(dx||dy)focus=(focus+kTiles+(dy?dy:dx))%kTiles;
        else if(cross)send_command(b,kCommands[focus]);
    }else if(dy){
        if(control>=0&&control+dy>=0&&control+dy<2)control+=dy;
        else{
            control=-1;
            const int next=other_person(chat,person_sel+dy,dy);
            if(next>=0||dy>0)person_sel=next;
        }
    }else if(control<0){
        if(cross)control=0;
    }else if(cross||(!control&&dx)){
        Member& m=chat.people[person_sel];
        int volume=m.gain(),muted=m.mute();
        if(control)muted=!muted;
        else volume=cross?100:volume+dx*10;
        if(volume<0)volume=0;
        if(volume>200)volume=200;
        if(!cross&&volume==m.gain())return;
        char command[48];
        std::snprintf(command,sizeof command,"person %s %d %d",m.who.id,volume,muted);
        if(send_command(b,command)){m.edit={volume,frame_now+kPendingFrames};m.edit_mute=muted;}
    }
    render(b);
}

// The core is gone (state x): close an open panel so the game gets its pad back.
void go_inert(Builder& b){
    rooms=Rooms{};
    close_reader(b);close_picker();clear_pending_chat();latest_pending=false;
    recording=record_release=false;combo_save=0;b.set_recording(false);
    if(!open)return;
    open=settings=settings_help=expanded=kb=false;
    b.set_capture(false);
}

void on_text(const char* line,Builder& b){
    // Only the beat changed (the digit after the state, every second): alive, nothing to draw.
    char now[2048];
    std::snprintf(now,sizeof now,"%s",line?line:"");
    if(now[0]&&now[1]&&now[2]&&now[3]>='0'&&now[3]<='9')std::memmove(now+3,now+4,std::strlen(now+4)+1);
    const bool same=!std::strcmp(now,seen);
    std::snprintf(seen,sizeof seen,"%s",now);
    bool pending_expired=false;
    for(const Pending& p:pending)if(p.until&&frame_now>=p.until){pending_expired=true;break;}
    if(same&&!combo_save&&!pending_expired&&st.state!='x'){
        alive_at=frame_now;
        if(card_waits)render(b); // only the picture again: an old line confirms no setting
        return;
    }
    const int hold=st.set[5];
    overlay::hook_diag::stage(overlay::hook_diag::text_feed,3); // state parse
    if(!parse(line,st))return;
    if(rooms.choice>=0&&st.state!='c'&&st.state!='j')rooms.choice=-1; // another call: update_rooms, by its id
    overlay::hook_diag::stage(overlay::hook_diag::text_feed,4); // parsed; reconcile UI state
    // Only the actual core echo acknowledges a save, before optimistic values merge.
    if(combo_save==1&&st.set[kOpenCombo]==recorded_combo){combo_save=2;combo_next=0;}
    if(combo_save==2&&st.set[kOpenMode]==1){combo_save=0;combo_status=TN("Buttons saved");}
    alive_at=frame_now;
    for(int i=0;i<kSettingCount;i++){ // confirmed by a new line, or given up on: the core's value again
        Pending& p=pending[i];
        if(!p.until)continue;
        if(frame_now>=p.until||(!same&&st.set[i]==p.value))p.until=0;else st.set[i]=p.value;}
    if(st.state!='x')wear_theme(b,st.set[kTheme]); // the core's last line has no settings
    Pending& bt=pending[kSettingCount];
    if(bt.until){if(frame_now>=bt.until||(!same&&st.bt_on==(bt.value!=0)))bt.until=0;else st.bt_on=bt.value!=0;}
    AudioPick* const picks[]={&audio_pick,&audio_next};
    for(AudioPick* p:picks)if(p->active&&(!st.audio_wire||!audio_option_present(p->direction,p->device)))p->active=false;
    if(expanded){
        const int s=setting_at(kTabs[tab],row);
        if(!can_open(s))expanded=false;
        else{
            const char* names[kOptions];int current=0;
            const int count=choices(s,names,current);
            if(!count)expanded=false;
            else if(option<0)option=0;
            else if(option>=count)option=count-1;
        }
    }
    if(row>=rows_in(kTabs[tab])){row=rows_in(kTabs[tab])-1;expanded=false;}
    if(st.set[5]!=hold)b.set_hold((st.set[5]+3)*100);
    listen(b);
    if(open&&!st.set[kMenu])on_gesture(Gesture::ForcedClose,b); // switched off in the app or the Control Center
    if(st.state!='c'&&st.state!='j'){person_sel=control=-1;person_top=chat.count=0;}
    if(st.state=='x')go_inert(b);
    if(st.state!='c'&&st.state!='j'&&!kb_channel[0])kb=false; // the draft stays
    overlay::hook_diag::stage(overlay::hook_diag::text_feed,5); // widget updates
    render(b);
    overlay::hook_diag::stage(overlay::hook_diag::text_feed,6); // widget updates returned
}

// Follow the channel, never transfer a prompt to the new occupant of its row.
void update_rooms(Chat& next,Builder& b){
    const bool same=rooms.joining[0]&&!std::strcmp(next.call,rooms.joining);
    const bool pending=rooms.join_until!=0;
    if(same&&(next.room_total>=0?next.call_state=='c':st.state=='c')){
        rooms.join_until=0;rooms.joining[0]=rooms.error[0]=0;
        if(pending&&open&&!settings&&page==3){focus=person_top=0;set_page(0,b);}
    }else if(pending){
        if(next.join_seq>last_join_seq&&!std::strcmp(next.join_room,rooms.joining)){
            if(next.room_error[0])room_failure(next.room_error);
            else{
                // Not joining: it may have been dropped at once, so do not wait the full time.
                rooms.accepted=true;rooms.brief=next.call_state!='j';
                if(rooms.brief)rooms.join_until=frame_now+60*3;
            }
        }
        // The core samples the call after dispatch. This may be the only feed with 'j'.
        if(rooms.join_until&&rooms.accepted&&next.room_total>=0){
            if(next.call_state=='j'){
                // A switch is 'j' with the old call's id until Discord confirms the new one.
                if(rooms.brief){rooms.brief=false;rooms.join_until=frame_now+60*21;}
                rooms.saw_joining=same;
            }
            else if(rooms.saw_joining)room_failure(TN("Couldn’t join"));
        }
    }
    if(page!=3){rooms.stale=false;return;}
    const Room* old=rooms.target>=0?nullptr:rooms.ended.chan[0]?&rooms.ended:
                    rooms.sel<chat.nrooms?&chat.rooms[rooms.sel]:nullptr;
    const bool follow=rooms.join_until&&rooms.follow_join;
    const int at=follow?find_room(next,rooms.joining):old?find_room(next,old->chan,old->guild):-1;
    const bool joining=rooms.join_until&&old&&!std::strcmp(old->chan,rooms.joining);
    // While following a join, a replacement at the same slot is not our target.
    const bool selected=old&&!rooms.ended.chan[0]&&(!follow||joining);
    // The core looks for its focused channel on every page. Only a page made for
    // this room can tell that it is gone; until then it may just have moved.
    const bool ask=selected&&old->guild[0]&&next.room_focus[0];
    const bool waiting=at<0&&(ask?std::strcmp(next.room_focus,old->chan)!=0:next.room_offset!=rooms.want);
    if(next.room_total<0||waiting){
        rooms.choice=-1;
        if(rooms_ready()){rooms.deadline=frame_now+180;rooms.refresh=frame_now;}
        rooms.stale=true;
        static_cast<RoomPage&>(next)=chat;
        return;
    }
    if(!next.nrooms&&next.room_offset){
        // The requested page disappeared. The cached page may itself be
        // offset zero, but only the next feed can satisfy this new request.
        rooms.stale=true;
        load_rooms(0,0,b);
        static_cast<RoomPage&>(next)=chat;
        return;
    }
    rooms.stale=false;
    rooms.want=next.room_offset;
    if(std::strcmp(chat.call,next.call))rooms.choice=-1;
    if(at>=0){
        const int slot=old?rooms.sel-rooms.top:0;
        rooms.sel=at;rooms.top=at>slot?at-slot:0;rooms.ended={};
    }else if(selected&&!joining){
        rooms.ended=*old;rooms.choice=-1;
        if(!std::strcmp(old->chan,rooms.joining))rooms.joining[0]=rooms.error[0]=0;
    }else if(rooms.target>=0){
        rooms.sel=rooms.target;rooms.top=rooms.sel-rooms.slot;
        if(rooms.enter&&next.nrooms>1&&!std::strcmp(next.rooms[0].chan,next.call)){rooms.sel=1;rooms.top=0;} // our call stays in view
    }
    rooms.target=-1;rooms.enter=false;
    if(rooms.ended.chan[0]){
        // Keep the old slot within its section, even when the boundary moves.
        int live=0;
        while(live<next.nrooms&&next.rooms[live].count)++live;
        if(rooms.ended.count?rooms.sel>live:rooms.sel<live)rooms.sel=live;
    }
    const int count=next.nrooms+!!rooms.ended.chan[0];
    if(rooms.sel>=count)rooms.sel=count?count-1:0;
}

// A new chat feed: messages, mentions, the call and Rooms. The view stays on what it showed.
void on_chat(const char* feed,Builder& b){
    const int was_account=chat.account_epoch;
    char selected[24]="";const bool follow=scroll==0&&(latest_pending||msg_sel<0||msg_sel==chat.n-1);
    if(msg_sel>=0&&msg_sel<chat.n)std::snprintf(selected,sizeof selected,"%s",chat.msgs[msg_sel].id);
    char anchor[24]="",sel[24]="";
    if(scroll>0&&chat.n>scroll)std::snprintf(anchor,sizeof anchor,"%s",chat.msgs[chat.n-1-scroll].id);
    std::snprintf(sel,sizeof sel,"%s",men_id);
    char was_chan[24];std::snprintf(was_chan,sizeof was_chan,"%s",chat.chan);
    overlay::hook_diag::stage(overlay::hook_diag::chat_feed,3); // chat parse
    static Chat next; // bounded feed state, off callback stack
    if(!parse_chat(feed,next))return;
    if(chat.account_epoch!=next.account_epoch||std::strcmp(chat.call,next.call)||std::strcmp(chat.since,next.since)){
        person_sel=control=-1;person_top=0;
    }else{
        // Reconcile both the open control and unconfirmed saves by ID, never by row.
        int found=-1;
        for(int i=0;i<chat.count;i++){
            const Member& old=chat.people[i];
            if(i!=person_sel&&!old.edit.until)continue;
            for(int j=0;j<next.count;j++){
                Member& m=next.people[j];
                if(m.self||std::strcmp(m.who.id,old.who.id))continue;
                if(i==person_sel)found=j;
                if(old.edit.until>frame_now&&(m.volume!=old.edit.value||m.muted!=old.edit_mute)){
                    m.edit=old.edit;m.edit_mute=old.edit_mute;
                }
                break;
            }
        }
        if(person_sel>=0&&found<0){
            control=-1;
            const int at=person_sel<next.count?person_sel:next.count;
            found=other_person(next,at,1);
            if(found<0)found=other_person(next,at-1,-1);
        }
        person_sel=found;
    }
    const bool account_changed=was_account>0&&next.account_epoch>0&&was_account!=next.account_epoch;
    if(!account_changed)update_rooms(next,b);
    last_join_seq=next.join_seq; // a restarted core counts from 1 again; its first feed has no J
    chat=next;
    if(account_changed){
        audio_pick.active=audio_next.active=false; // not into the next user's settings
        rooms=Rooms{};
        if(page==3)rooms.deadline=frame_now+180;
        close_reader(b,true);close_picker();clear_pending_chat();latest_pending=false;
        kb=false;kb_text[0]=0;kb_len=kb_chars=kb_caret=0;kb_channel[0]=kb_title[0]=0;
        for(KbDraft& d:kb_drafts)d=KbDraft{};
        kb_draft_clock=0;
    }
    else if(picker){
        if(chat.targets_loaded&&chat.target_rev!=picker_rev){picker_wait=picker_failed=false;picker_retry_at=picker_deadline=0;}
        else if(!picker_wait&&!picker_failed&&!chat.targets_loaded)close_picker();
    }
    if(target_sel<0)target_sel=0;
    if(target_sel>=chat.ntargets)target_sel=chat.ntargets?chat.ntargets-1:0;
    if(pend_auto&&chat.revision!=pend_auto_rev)clear_pending_chat();
    overlay::hook_diag::stage(overlay::hook_diag::chat_feed,4); // parsed; reconcile selection
    if(std::strcmp(was_chan,chat.chan)){scroll=0;msg_sel=chat.n-1;}
    else {
        int found=-1;
        for(int i=0;i<chat.n;i++)if(!std::strcmp(chat.msgs[i].id,selected)){found=i;break;}
        msg_sel=follow?chat.n-1:found>=0?found:(msg_sel<chat.n?msg_sel:chat.n-1);
    }
    if(std::strcmp(was_chan,chat.chan))scroll=0;
    else if(anchor[0]){
        scroll=0;
        for(int i=0;i<chat.n;i++)if(!std::strcmp(chat.msgs[i].id,anchor)){scroll=chat.n-1-i;break;}}
    if(!latest_pending&&chat.focus[0]&&std::strcmp(chat.focus,last_focus)){ // Open chat: the mentioned message shows, with what follows it
        for(int i=0;i<chat.n;i++)if(!std::strcmp(chat.msgs[i].id,chat.focus)){
            msg_sel=i;scroll=chat.n-1-(i+1<chat.n?i+1:i);break;}}
    std::snprintf(last_focus,sizeof last_focus,"%s",chat.focus);
    if(scroll>max_scroll())scroll=max_scroll();
    if(msg_sel>=0&&msg_sel<chat.n){
        const int first=chat.n>kMsgRows+scroll?chat.n-kMsgRows-scroll:0;
        if(msg_sel<first)scroll=chat.n-kMsgRows-msg_sel;
        if(msg_sel>=chat.n-scroll)scroll=chat.n-1-msg_sel;
        if(scroll>max_scroll())scroll=max_scroll();if(scroll<0)scroll=0;
    }
    if(pend_chan[0]&&!std::strcmp(chat.chan,pend_chan))clear_pending_chat(); // it arrived
    if(latest_pending&&chat.revision!=latest_revision&&!chat.focus[0]&&!loading())latest_pending=false;
    men_sel=0;bool found_mention=false;
    for(int i=0;i<chat.nmen;i++)if(!std::strcmp(chat.men[i].id,sel)){men_sel=i;found_mention=true;break;}
    if(!found_mention&&men_reader)close_reader(b);
    if(men_reader&&!std::strcmp(chat.reader_id,men_id))reader_failed=false;
    if(chat.nmen)std::snprintf(men_id,sizeof men_id,"%s",chat.men[men_sel].id);else{men_id[0]=0;men_top=0;}
    mark_mentions_seen(b); // read as they come in while Mentions is visible
    overlay::hook_diag::stage(overlay::hook_diag::chat_feed,5); // widget updates
    render(b);
    overlay::hook_diag::stage(overlay::hook_diag::chat_feed,6); // widget updates returned
}

void on_tick(std::uint64_t frame,Builder& b){
    frame_now=frame;
    if(rooms.join_until&&frame>=rooms.join_until){
        room_failure(TN("Couldn’t join"));
        if(open&&!settings&&page==3)render(b);
    }
    if(open&&!settings&&page==3){
        if(audio_pick.active){if(rooms.deadline)rooms.deadline=frame+180;}
        else if(!rooms_ready()&&rooms.deadline&&frame>=rooms.deadline){
            rooms.deadline=0;render(b);
        }
        else if(frame>=rooms.refresh&&(rooms_ready()||rooms.deadline))request_rooms(b,true);
    }
    // A failed save may never change chat.bin, so expire edits even without a feed.
    bool reverted=false;
    for(int i=0;i<chat.count;i++){
        Pending& edit=chat.people[i].edit;
        if(edit.until&&frame>=edit.until){edit.until=0;reverted=true;}
    }
    if(reverted&&open&&!settings&&!page)render(b);
    if(recording){
        const auto previous=recorder.combo;
        const int result=recorder.poll(b.held_buttons(),b.now_ms());
        if(result){
            recording=false;record_release=true;
            if(result<0)combo_status=TN("Recording cancelled");
            else{recorded_combo=result;combo_save=1;combo_next=0;combo_deadline=frame_now+600;combo_status=TN("Saving buttons...");}
        }
        if(result||previous!=recorder.combo)render(b);
    }
    if(record_release&&!b.held_buttons()){record_release=false;b.set_recording(false);render(b);}
    if(pend_auto&&!settings){
        if(frame_now>=picker_deadline){
            clear_pending_chat();latest_pending=false;std::snprintf(chat.send_error,sizeof chat.send_error,TN("Auto not confirmed. Open Chats."));render(b);
        }else if(frame_now>=picker_retry_at&&!combo_save&&!audio_pick.active){
            send_command(b,"chat back");picker_retry_at=frame_now+60;
        }
    }
    if(picker&&picker_wait&&!settings){
        if(frame_now>=picker_deadline){picker_wait=false;picker_failed=true;render(b);}
        else if(frame_now>=picker_retry_at&&!combo_save&&!audio_pick.active){
            char command[48];std::snprintf(command,sizeof command,"targets %d",target_want);
            send_command(b,command);picker_retry_at=frame_now+60;
        }
    }
    if(men_reader&&std::strcmp(chat.reader_id,men_id)&&!settings){
        if(!reader_failed&&frame_now>=reader_deadline){reader_failed=true;render(b);}
        else if(!reader_failed&&frame_now>=reader_retry_at&&!combo_save&&!audio_pick.active){
            char command[48];std::snprintf(command,sizeof command,"read %s",men_id);
            send_command(b,command);reader_retry_at=frame_now+60;
        }
    }
    if(combo_save){
        if(frame_now>=combo_deadline){combo_save=0;combo_status=TN("Save failed. Retry");render(b);}
        else if(frame_now>=combo_next){
            char command[48];std::snprintf(command,sizeof command,"set %s %d",combo_save==1?"overlay_combo":"overlay_open",combo_save==1?recorded_combo:1);
            send_command(b,command);combo_next=frame_now+60;}
    }else send_audio(b);
    if(open&&slide_t<kSlide){ // the tab highlight slides to its tab
        const float t=float(++slide_t)/kSlide,e=1-(1-t)*(1-t);
        pill_x=pill_from+(pill_target()-pill_from)*e;
        pill_w=width_from+(pill_width()-width_from)*e;
        b.set_rect(tab_on,{pill_x,kStripY+4,pill_w,56});}
    if(reveal&&open&&!--reveal)render(b); // the content, laid out by now
    if(unshown[0]&&frame>=unshown_at&&frame>=sent_at+20&&!combo_save&&!audio_pick.active){
        unshown[0]=0;unshown_at=frame+120;
        render(b); // sets it again when the picture still fails
        if(unshown[0]){char command[32];std::snprintf(command,sizeof command,"plain %s",unshown);send_command(b,command);}}
    if(live_new){live_new=false;live_from=frame_now;} // a scene's first feed comes before its first frame
    const std::uint64_t live_age=frame_now-live_from;
    if(live_was&&!open&&(live_age<=kLiveGrow||(live_age>=kLiveHold&&live_age<=kLiveHold+kLiveGrow)))place_live(b);
    if(probe_wait&&open&&!--probe_wait){ // the widest timer text, laid out by now
        const float w=b.text_width(timer_probe);
        if(w>0){
            timer_w=w;place_timer(b);
            if(!settings&&!page)place_call_title(b,chat.count>kRows-(control>=0));
        }}
    if(kb&&open&&kb_bar){ // the caret blinks (0.5 s on, 0.5 s off) while no key is pressed
        if(++kb_blink>=30&&kb_blink%30==0)show(b,kb_bar,(kb_blink/30)%2==0);}
    if(st.state!='x'&&frame_now-alive_at>kStaleFrames){ // no beat: as if the core quit
        st.state='x';
        go_inert(b);
        render(b);}
}

bool pump_io(){return false;} // nothing to do in the background

}}  // namespace oui::app
