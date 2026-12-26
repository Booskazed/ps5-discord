// SPDX-License-Identifier: AGPL-3.0-or-later
#include "../src/core/protocol.hpp"
#include "../src/core/hook.hpp"
#include "../src/core/shellui_lock.hpp"
#include <cassert>
#include <cstdlib>
#include <initializer_list>
int overlay_abort_requested=0;
using namespace overlay;
static void* mapped=nullptr;static std::size_t mapped_size=0;static int reported_prot=PROT_READ|PROT_EXEC;
static bool deny_restore=false;static int restore_prot=0;
static int mapped_prot=0;static bool deny_write=false,deny_trampoline=false;
static int query(void* at,void** lo,void** hi,int* prot){
    if(at!=mapped)return -1;*lo=mapped;*hi=static_cast<char*>(mapped)+mapped_size;*prot=reported_prot;return 0;
}
static Hook active;static int observed=0;
static void replacement(int* n){reinterpret_cast<void(*)(int*)>(active.trampoline)(n);++observed;}
static void* host_mmap(void* at,std::size_t n,int p,int f,int fd,long off){return mmap(at,n,p,f,fd,off);}
static int host_munmap(void* at,std::size_t n){return munmap(at,n);}
static int host_mprotect(void* at,std::size_t n,int prot){
    if(deny_restore&&at==mapped&&prot==restore_prot)return -1;
    if((deny_write&&at==mapped&&(prot&PROT_WRITE))||
       (deny_trampoline&&at!=mapped&&(prot&PROT_EXEC)))return -1;
    int rc=mprotect(at,n,prot);if(!rc&&at==mapped)mapped_prot=prot;return rc;
}
static int refused_query(void*,void**,void**,int*){return -1;}
static void check_jump(const std::uint8_t* code,const void* to){
    assert(code[0]==0x48&&code[1]==0xb8&&code[10]==0xff&&code[11]==0xe0);
    std::uintptr_t address=0;std::memcpy(&address,code+2,8);assert(address==reinterpret_cast<std::uintptr_t>(to));
}
static void check_preserving_jump(const std::uint8_t* code,const void* to){
    assert(code[0]==0xff&&code[1]==0x25);
    for(int i=2;i<6;i++)assert(!code[i]);
    std::uintptr_t address=0;std::memcpy(&address,code+6,8);assert(address==reinterpret_cast<std::uintptr_t>(to));
}
// With a pool and RWX target pages, hooks must not call any of these.
static int no_mprotect(void*,std::size_t,int){assert(!"mprotect called");return -1;}
static void* no_mmap(void*,std::size_t,int,int,int,long){assert(!"mmap called");return nullptr;}
static int no_munmap(void*,std::size_t){assert(!"munmap called");return -1;}
static bool ours_live=false;
// nexHEN's jump, without the nop it adds to make 14 bytes: mov r11, to; jmp r11.
static void r11_jump(std::uint8_t* out,const void* to){
    const auto address=reinterpret_cast<std::uintptr_t>(to);const std::uint8_t tail[]={0x41,0xff,0xe3};
    out[0]=0x49;out[1]=0xbb;std::memcpy(out+2,&address,8);std::memcpy(out+10,tail,sizeof tail);
}
static void counted_replacement(int* n){
    reinterpret_cast<void(*)(int*)>(active.trampoline)(n);
    if(ours_live)*n+=256;
}
static int call_target(){int n=0;reinterpret_cast<void(*)(int*)>(mapped)(&n);return n;}
// Pool slots, chaining over another overlay's detour and teardown below a later one. Each layer
// adds its own amount: original 1, the overlay below us 16, ours 256, the overlay on top 4096.
static void test_pool_and_chaining(){
    const auto page=std::size_t(sysconf(_SC_PAGESIZE));
    auto* code=static_cast<std::uint8_t*>(mmap(nullptr,2*page,prot_rwx,MAP_PRIVATE|MAP_ANONYMOUS,-1,0));
    assert(code!=MAP_FAILED);
    mapped=code;mapped_size=page;reported_prot=prot_rwx;
    std::uint8_t* below=code+0x400,*below_trampoline=code+0x500,*top=code+0x600,*slots=code+page;
    // push rbp; mov rbp,rsp; nop; add dword [rdi],1; nops; pop rbp; ret
    std::uint8_t function[18];std::memset(function,0x90,sizeof function);
    const std::uint8_t head[]={0x55,0x48,0x89,0xe5,0x90,0x83,0x07,0x01};
    std::memcpy(function,head,sizeof head);function[16]=0x5d;function[17]=0xc3;
    const std::uint8_t add_16[]={0x83,0x07,0x10},add_4096[]={0x81,0x07,0x00,0x10,0x00,0x00};
    std::memcpy(top,add_4096,sizeof add_4096);
    preserving_jump(top+sizeof add_4096,reinterpret_cast<void*>(&counted_replacement));
    TrampolinePool pool(reinterpret_cast<std::uintptr_t>(slots),page);assert(pool.provided());
    for(std::size_t detour:{0,5,12,13,14})for(bool stacked:{false,true}){
        std::memcpy(code,function,sizeof function);
        if(detour){
            // The other overlay moved exactly the bytes it overwrote and returns right after them.
            std::memcpy(below,add_16,sizeof add_16);preserving_jump(below+sizeof add_16,below_trampoline);
            std::memcpy(below_trampoline,function,detour);preserving_jump(below_trampoline+detour,code+detour);
            if(detour==5)assert(near_jump(code,code,below));
            else if(detour==12)absolute_jump(code,below);
            else if(detour==13)r11_jump(code,below);
            else preserving_jump(code,below);
        }
        const int prior=detour?17:1;assert(call_target()==prior);
        std::uint8_t entry[16];std::memcpy(entry,code,16);
        active=Hook{};ours_live=true;
        assert(prepare_hook(active,code,reinterpret_cast<void*>(&counted_replacement),query,no_mprotect,no_mmap,no_munmap,nullptr,&pool));
        const auto slot=reinterpret_cast<std::uintptr_t>(active.trampoline);
        assert(active.pooled&&active.chained==detour&&!(slot&(trampoline_slot-1)));
        assert(slot>=reinterpret_cast<std::uintptr_t>(slots)&&slot+trampoline_slot<=reinterpret_cast<std::uintptr_t>(slots)+page);
        assert(install_hook(active,query)&&call_target()==prior+256);
        // Bytes the overlay below may return to are untouched.
        if(detour)assert(!std::memcmp(code+detour,entry+detour,16-detour));
        for(std::size_t i=12;i<detour;i++)assert(code[i]==0x90); // and no half of its jump is left
        ours_live=false; // as drain_callbacks does before removal
        if(!stacked){
            assert(remove_hook(active,query)&&!active.installed&&!active.passthrough);
            assert(!std::memcmp(code,entry,16)&&call_target()==prior);
            continue;
        }
        if(detour==5)assert(near_jump(code,code,top)); // the one below still returns to code+5
        else if(detour==12)absolute_jump(code,top); // the one below returns to code+12
        else{r11_jump(code,top);if(detour!=13)code[13]=0x90;}
        std::memcpy(entry,code,16);
        assert(remove_hook(active,query)&&!active.installed&&active.passthrough&&active.was_installed);
        assert(!std::memcmp(code,entry,16)); // the overlay on top keeps its hook
        discard_uninstalled_hook(active,no_munmap);assert(active.trampoline);
        assert(call_target()==prior+4096); // everyone but us still runs
    }
    // Seen on 13.00: nexHEN wrote 14 bytes over our 12 and our trampoline returned into them.
    // Update's real entry: five instructions, ending at 1, 4, 8, 12 and 16.
    const std::uint8_t update[16]={0x55,0x48,0x8b,0xec,0x48,0x83,0xec,0x60,0x4c,0x89,0x6d,0xe8,0x4c,0x89,0x75,0xf0};
    std::memcpy(code,update,sizeof update);active=Hook{};
    assert(prepare_hook(active,code,reinterpret_cast<void*>(&counted_replacement),query,no_mprotect,no_mmap,no_munmap,nullptr,&pool));
    check_preserving_jump(static_cast<std::uint8_t*>(active.trampoline)+16,code+16);
    // Prepared but never installed: the slot is dropped, not unmapped. An exhausted pool refuses.
    std::memcpy(code,function,sizeof function);
    TrampolinePool one(reinterpret_cast<std::uintptr_t>(slots),trampoline_slot);
    Hook first,second;
    assert(prepare_hook(first,code,reinterpret_cast<void*>(&counted_replacement),query,no_mprotect,no_mmap,no_munmap,nullptr,&one));
    discard_uninstalled_hook(first,no_munmap);assert(!first.trampoline&&!first.target);
    assert(!prepare_hook(second,code,reinterpret_cast<void*>(&counted_replacement),query,no_mprotect,no_mmap,no_munmap,nullptr,&one));
    // An empty pool falls back to our own mapping, for a 5-byte detour within its reach.
    TrampolinePool none(0,0);assert(!none.provided());
    assert(near_jump(code,code,below));
    assert(prepare_hook(second,code,reinterpret_cast<void*>(&counted_replacement),query,host_mprotect,host_mmap,host_munmap,nullptr,&none));
    assert(!second.pooled&&second.chained==5);discard_uninstalled_hook(second,host_munmap);
    // Refused: a detour to itself or to our replacement (both would loop), or one out of range.
    absolute_jump(code,code);Hook loop;
    assert(!prepare_hook(loop,code,reinterpret_cast<void*>(&counted_replacement),query,no_mprotect,no_mmap,no_munmap,nullptr,&pool));
    absolute_jump(code,reinterpret_cast<void*>(&counted_replacement));
    assert(!prepare_hook(loop,code,reinterpret_cast<void*>(&counted_replacement),query,no_mprotect,no_mmap,no_munmap,nullptr,&pool));
    std::uint8_t jump[5];
    assert(!near_jump(jump,reinterpret_cast<void*>(std::uintptr_t(0x10000)),reinterpret_cast<void*>(std::uintptr_t(0x200000000))));
    std::uintptr_t to=0;const std::uint8_t null_jump[16]={0x48,0xb8,0,0,0,0,0,0,0,0,0xff,0xe0};
    assert(!home_bridge::decode_detour(null_jump,0x20000,&to));
    const std::uint8_t back[16]={0xe9,0xfb,0xff,0xfe,0xff}; // rel32 = -0x10005
    assert(home_bridge::decode_detour(back,0x30000,&to)==5&&to==0x20000);
    munmap(code,2*page);active=Hook{};
}
static void test_shellui_lock(){
    using Result=ShelluiLock::Result;
    char directory[]="/tmp/overlay-lock-test-XXXXXX";assert(mkdtemp(directory));
    {ShelluiLock first(0,directory);assert(first.result==Result::held);
     ShelluiLock second(40,directory);assert(second.result==Result::timed_out);
     first.release();
     ShelluiLock third(0,directory);assert(third.result==Result::held);}
    ShelluiLock missing(1000,"/nonexistent/shellui-coord");assert(missing.result==Result::unavailable);
    char file[256];assert(path(file,sizeof file,directory,"pt.lock"));
    assert(!std::remove(file)&&!rmdir(directory));
}
static int page_query(void* at,void** lo,void** hi,int* prot){
    const auto page=std::uintptr_t(sysconf(_SC_PAGESIZE)),start=reinterpret_cast<std::uintptr_t>(at)&~(page-1);
    *lo=reinterpret_cast<void*>(start);*hi=reinterpret_cast<void*>(start+page);*prot=prot_rwx;return 0;
}
// Entries as other firmwares may have them: each runs for real, before and through the hook.
static void test_moved_entries(){
    const auto page=std::size_t(sysconf(_SC_PAGESIZE));
    auto* code=static_cast<std::uint8_t*>(mmap(nullptr,3*page,prot_rwx,MAP_PRIVATE|MAP_ANONYMOUS,-1,0));
    assert(code!=MAP_FAILED&&!mprotect(code+page,page,PROT_NONE)); // reading past the entry's page crashes
    TrampolinePool pool(reinterpret_cast<std::uintptr_t>(code+2*page),page);
    const std::uint8_t taken[]={0x83,0x07,0x20,0xc3},tail[]={0x83,0x07,0x04,0xc3};
    struct Entry{std::uint8_t bytes[24];std::size_t size;int result;}; // result -1: must be refused
    const Entry entries[]={
        {{0x90,0x90,0x90,0x90,0x90,0x90,0x90,0x90,0x90,0x90,0x90,0x90,0x90,0x81,0x07,1,0,0,0,0xc3},20,1}, // straddles byte 16
        {{0x48,0x83,0xec,8,0xe8,0xf7,2,0,0,0x83,0x07,1,0x48,0x83,0xc4,8,0xc3},17,-1}, // a call: Mono cannot unwind through a trampoline
        {{0x83,0x07,1,0x75,0x3b},5,0x21},{{0x83,0x07,1,0x74,0x3b},5,5}, // short branch to code+0x40
        {{0x83,0x07,1,0x0f,0x85,0x37,0,0,0},9,0x21},{{0x83,0x07,1,0x0f,0x84,0x37,0,0,0},9,5},
        {{0x83,0x07,1,0x90,0x90,0x90,0x90,0x90,0x90,0x90,0xeb,0x34,0xcc},13,0x21}, // ends in a jump at 12
        {{0x83,0x07,1,0x90,0x90,0x90,0x90,0x90,0x74,3,0xeb,0x34,0xcc},13,-1}, // the same, but branches to 13
        {{0x90,0x90,0x90,0x90,0x90,0x90,0x90,0x90,0x90,0x90,0x90,0x90,0xe8,0,0,0,0,0xc3},18,-1}, // only 12 can move
        {{0x90,0x90,0x90,0x90,0x90,0x90,0x90,0x90,0x90,0x90,0x90,0x90,0xf3,0x0f,0x11,0x44,0x24,0xf8},18,4}, // movss at 12
        {{0x8b,0x05,0xfa,1,0,0,0x01,0x07},8,7+4}, // loads code+0x200
        {{0x8b,0x05,2,0,0,0,0x01,0x07},8,-1}, // loads bytes we would patch
        {{0x83,0x07,1,0x75,3},5,-1},{{0x83,0x07,1,0xe8,3,0,0,0},8,-1}, // into the moved bytes
        {{0x83,0x07,1,0xc3},4,-1},{{0x83,0x07,1,0xeb,0x3b},5,-1}, // ends before 12: not ours behind it
        {{0x83,0x07,1,0xe3,0x3b},5,-1}, // jrcxz
        {{0x48,0xb8,0,0,0,0,0,0,0,0,0xff,0xe0},12,-1}, // a jump to nowhere, not a detour
        {{0x49,0xbb,0,0,0,0,0,0,0,0,0x41,0xff,0xe3},13,-1},
    };
    ours_live=true;
    for(const auto& entry:entries){
        std::memset(code,0x90,0x40);std::memcpy(code+20,tail,sizeof tail);
        std::memcpy(code+0x40,taken,sizeof taken);code[0x200]=7;
        std::memcpy(code,entry.bytes,entry.size);
        const auto run=[&]{int n=0;reinterpret_cast<void(*)(int*)>(code)(&n);return n;};
        std::uint8_t before[0x40];std::memcpy(before,code,sizeof before);active=Hook{};
        TrampolinePool slot=pool;
        const bool ok=prepare_hook(active,code,reinterpret_cast<void*>(&counted_replacement),page_query,no_mprotect,no_mmap,no_munmap,nullptr,&slot);
        assert(ok==(entry.result>=0)&&!std::memcmp(code,before,sizeof before));
        if(!ok){assert(active.entry_size==entry_window&&!std::memcmp(active.entry,before,entry_window));continue;}
        assert(run()==entry.result&&active.length>=12);
        assert(install_hook(active,page_query)&&run()==entry.result+256);
        assert(!std::memcmp(code+16,before+16,sizeof before-16));
        if(active.length>=14){ // an overlay hooking on top moves 14 of our bytes and writes 14
            const std::uint8_t add_4096[]={0x81,0x07,0,0x10,0,0};auto* top=code+0x400;
            std::memcpy(top,add_4096,sizeof add_4096);std::memcpy(top+6,code,14);preserving_jump(top+20,code+14);
            std::uint8_t ours[16];std::memcpy(ours,code,16);r11_jump(code,top);code[13]=0x90;
            assert(run()==entry.result+256+4096);std::memcpy(code,ours,16);
        }
        assert(remove_hook(active,page_query)&&!std::memcmp(code,before,sizeof before)&&run()==entry.result);
    }
    // The last 16 bytes of a page: the unreadable page behind them is left alone.
    auto* last=code+page-16;std::memset(last,0x90,16);last[0]=0x83;last[1]=0x07;last[2]=1;last[15]=0xc3;active=Hook{};
    assert(prepare_hook(active,last,reinterpret_cast<void*>(&counted_replacement),page_query,no_mprotect,no_mmap,no_munmap,nullptr,&pool));
    int n=0;assert(active.entry_size==16&&install_hook(active,page_query));reinterpret_cast<void(*)(int*)>(last)(&n);assert(n==257);
    // An operand further away than a disp32 can reach is refused, not truncated.
    std::uint8_t out[trampoline_slot];const std::uint8_t load[]={0x48,0x8b,0x05,0,1,0,0,0x90,0x90,0x90,0x90,0x90,0x90,0x90};
    const auto here=reinterpret_cast<std::uintptr_t>(out);
    assert(move_entry(out,sizeof out,load,sizeof load,here));
    assert(!move_entry(out,sizeof out,load,sizeof load,here+(std::uintptr_t(1)<<32)));
    // Moving only the first 12 bytes would reach, but a second overlay could then overwrite our return.
    std::memset(code,0x90,0x40);std::memcpy(code,"\x83\x07\x01",3);
    std::memcpy(code+12,"\x8b\x05\xee\x01\x00\x00\x01\x07\xc3",9);
    auto* far=static_cast<std::uint8_t*>(mmap(code-(std::uintptr_t(1)<<33),page,prot_rwx,MAP_PRIVATE|MAP_ANONYMOUS,-1,0));assert(far!=MAP_FAILED);
    const auto apart=std::int64_t(far-code);assert(apart>INT32_MAX||apart<INT32_MIN);
    TrampolinePool far_pool(reinterpret_cast<std::uintptr_t>(far),page);active=Hook{};
    assert(!prepare_hook(active,code,reinterpret_cast<void*>(&counted_replacement),page_query,no_mprotect,no_mmap,no_munmap,nullptr,&far_pool)&&!munmap(far,page));
    ours_live=false;active=Hook{};assert(!munmap(code,3*page));
}
int main(){
    test_shellui_lock();
    test_pool_and_chaining();
    test_moved_entries();
    Request r;r.pid=123;r.epoch=456;r.build=789;r.token=1;r.deadline_ms=15000;
    for(auto& f:r.functions)f=0x100000;
    assert(valid(r,123,789,456,10000));
    assert(!valid(r,123,789,457,10000)); // independent startup epoch rejects the unchanged request
    auto bad=r;bad.pid=124;assert(!valid(bad,123,789,456,10000));
    bad=r;bad.build++;assert(!valid(bad,123,789,456,10000));
    bad=r;bad.epoch++;assert(!valid(bad,123,789,456,10000));
    bad=r;bad.token=0;assert(!valid(bad,123,789,456,10000));
    bad=r;bad.size--;assert(!valid(bad,123,789,456,10000));
    bad=r;bad.signature++;assert(!valid(bad,123,789,456,10000));
    bad=r;bad.protocol++;assert(!valid(bad,123,789,456,10000));
    bad=r;bad.mode=static_cast<Mode>(4);assert(!valid(bad,123,789,456,10000));
    bad=r;bad.deadline_ms=9999;assert(!valid(bad,123,789,456,10000));
    bad=r;bad.deadline_ms=130001;assert(!valid(bad,123,789,456,10000));
    bad=r;bad.functions[0]=1;assert(!valid(bad,123,789,456,10000));
    bad=r;bad.functions[0]=0x800000000000ULL;assert(!valid(bad,123,789,456,10000));
    bad=r;bad.functions[RunningBigApp]=0;bad.functions[SetControllerFocus]=0;assert(valid(bad,123,789,456,10000)); // optional: may be missing
    bad=r;bad.functions[ClassValueSize]=0;assert(valid(bad,123,789,456,10000));
    bad=r;bad.functions[0]=0;assert(!valid(bad,123,789,456,10000));
    // The trampoline pool is optional, but a half-filled or odd one is refused.
    bad=r;bad.trampoline_pool=0x200000;bad.trampoline_pool_size=0x4000;assert(valid(bad,123,789,456,10000));
    bad.trampoline_pool=0x200040;assert(!valid(bad,123,789,456,10000));
    bad.trampoline_pool=0;assert(!valid(bad,123,789,456,10000));
    bad=r;bad.trampoline_pool=0x200000;assert(!valid(bad,123,789,456,10000));
    char directory[]="/tmp/overlay-poc-test-XXXXXX";assert(mkdtemp(directory));
    assert(write_file(directory,"request.bin",r));Request copy;assert(read_file(directory,"request.bin",copy));assert(copy.token==r.token);
    char file[256];path(file,sizeof file,directory,"request.bin");FILE* extra=std::fopen(file,"ab");assert(extra);std::fputc(1,extra);std::fclose(extra);
    assert(!read_file(directory,"request.bin",copy));std::remove(file);assert(!rmdir(directory));
    alignas(16) std::uint8_t expected[16]{},desired[16];std::memset(desired,0x5a,16);
    alignas(16) std::uint8_t block[16]{};assert(replace16(block,expected,desired));assert(!replace16(block,expected,desired));
    assert(!replace16(block+1,expected,desired));assert(replace16(block,desired,expected));
    const std::uint8_t rip_relative[]={0x48,0x8b,0x05,0,0,0,0},relative_call[]={0xe8,0,0,0,0};
    assert(!home_bridge::decode_relocatable_instruction(rip_relative,sizeof rip_relative));
    assert(!home_bridge::decode_relocatable_instruction(relative_call,sizeof relative_call));
    // R9-29: valid destination addresses whose little-endian bytes include FF 25 must pass.
    {std::uint8_t jump[16]{};const void* target=reinterpret_cast<const void*>(std::uintptr_t(0x0000123425ff5678ULL));
     absolute_jump(jump,target);check_jump(jump,target);}
    const int protections[]={PROT_READ|PROT_EXEC,PROT_EXEC};
    for(int original_prot:protections){
        active=Hook{};observed=0;
        mapped_size=std::size_t(sysconf(_SC_PAGESIZE));mapped=mmap(nullptr,mapped_size,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS,-1,0);assert(mapped!=MAP_FAILED);
        auto* code=static_cast<std::uint8_t*>(mapped);
        reported_prot=original_prot;
        for(std::size_t length=12;length<=16;length++){
            assert(!host_mprotect(mapped,mapped_size,PROT_READ|PROT_WRITE));std::memset(code,0xcc,16);
            std::memset(code,0x90,length-10);code[length-10]=0x49;code[length-9]=0xbb;
            std::memset(code+length-8,0,8);
            assert(native_patch_length(code)==(length<14?0:length));assert(!host_mprotect(mapped,mapped_size,original_prot));
            Hook prepared;if(length<14){assert(!prepare_hook(prepared,mapped,reinterpret_cast<void*>(&replacement),query,host_mprotect,host_mmap,host_munmap));continue;}
            assert(prepare_hook(prepared,mapped,reinterpret_cast<void*>(&replacement),query,host_mprotect,host_mmap,host_munmap));
            assert(mapped_prot==original_prot);check_jump(prepared.after,reinterpret_cast<void*>(&replacement));
            for(std::size_t i=12;i<length;i++)assert(prepared.after[i]==0x90);
            for(std::size_t i=length;i<16;i++)assert(prepared.after[i]==prepared.before[i]);
            check_preserving_jump(static_cast<std::uint8_t*>(prepared.trampoline)+length,code+length);
            assert(!munmap(prepared.trampoline,prepared.page_size));
        }
        assert(!host_mprotect(mapped,mapped_size,PROT_READ|PROT_WRITE));
        std::memset(code,0x90,32);code[0]=0x31;code[1]=0xc0; // xor eax,eax
        code[12]=0x83;code[13]=0xc0;code[14]=0x07;code[15]=0xc3; // add eax,7; ret
        assert(!host_mprotect(mapped,mapped_size,original_prot));
        Hook rax;assert(prepare_hook(rax,mapped,reinterpret_cast<void*>(&replacement),query,host_mprotect,host_mmap,host_munmap));
        assert(reinterpret_cast<int(*)()>(rax.trampoline)()==7);
        assert(!munmap(rax.trampoline,rax.page_size));
        assert(!host_mprotect(mapped,mapped_size,PROT_READ|PROT_WRITE));std::memset(code,0x90,16);code[11]=0xc3;
        assert(!host_mprotect(mapped,mapped_size,original_prot));
        Hook invalid;assert(!prepare_hook(invalid,mapped,reinterpret_cast<void*>(&replacement),query,host_mprotect,host_mmap,host_munmap));
        assert(mapped_prot==original_prot);
        assert(!host_mprotect(mapped,mapped_size,PROT_READ|PROT_WRITE));
        std::memset(code,0x90,16);
        // Isolated executable fixture, never a system process: push rbp; mov rbp,rsp;
        // NOPs; increment caller's integer; pop rbp; ret.
        code[0]=0x55;code[1]=0x48;code[2]=0x89;code[3]=0xe5;code[16]=0xff;code[17]=0x07;code[18]=0x5d;code[19]=0xc3;
        assert(!host_mprotect(mapped,mapped_size,original_prot));
        if(original_prot==PROT_EXEC){
            Hook pending;restore_prot=original_prot;deny_restore=true;
            assert(!prepare_hook(pending,mapped,reinterpret_cast<void*>(&replacement),query,host_mprotect,host_mmap,host_munmap));
            assert(!pending.installed&&!pending.target&&pending.restore_pending);
            assert(pending.page==mapped&&pending.page_size==mapped_size&&pending.original_prot==original_prot);
            assert(!restore_hook_protection(pending)&&pending.restore_pending);
            deny_restore=false;assert(restore_hook_protection(pending)&&!pending.restore_pending);
            assert(mapped_prot==original_prot);
        }
        Hook refused;reported_prot=PROT_READ|PROT_WRITE;assert(!prepare_hook(refused,mapped,reinterpret_cast<void*>(&replacement),query,host_mprotect,host_mmap,host_munmap));
        reported_prot=PROT_READ|PROT_EXEC;assert(!prepare_hook(refused,code+1,reinterpret_cast<void*>(&replacement),query,host_mprotect,host_mmap,host_munmap));
        reported_prot=original_prot;deny_trampoline=true;
        assert(!prepare_hook(refused,mapped,reinterpret_cast<void*>(&replacement),query,host_mprotect,host_mmap,host_munmap));
        assert(mapped_prot==original_prot);deny_trampoline=false;
        assert(prepare_hook(active,mapped,reinterpret_cast<void*>(&replacement),query,host_mprotect,host_mmap,host_munmap));
        assert(mapped_prot==original_prot);check_jump(active.after,reinterpret_cast<void*>(&replacement));
        assert(!active.was_installed); // preparation alone must not count as patched
        assert(!install_hook(active,refused_query));assert(mapped_prot==original_prot);
        deny_write=true;assert(!install_hook(active,query));assert(mapped_prot==original_prot);deny_write=false;
        int n=0;reinterpret_cast<void(*)(int*)>(mapped)(&n);assert(n==1&&observed==0);
        assert(install_hook(active,query));assert(active.was_installed&&mapped_prot==original_prot);
        reinterpret_cast<void(*)(int*)>(mapped)(&n);assert(n==2&&observed==1);
        assert(!remove_hook(active,refused_query));assert(mapped_prot==original_prot);
        deny_write=true;assert(!remove_hook(active,query));assert(mapped_prot==original_prot);deny_write=false;
        assert(remove_hook(active,query));assert(active.was_installed&&!active.installed&&mapped_prot==original_prot);
        assert(!host_mprotect(mapped,mapped_size,PROT_READ|PROT_EXEC));
        assert(!std::memcmp(mapped,active.before,16));
        assert(!host_mprotect(mapped,mapped_size,original_prot));
        reinterpret_cast<void(*)(int*)>(mapped)(&n);assert(n==3&&observed==1);
        assert(install_hook(active,query));assert(!host_mprotect(mapped,mapped_size,PROT_READ|PROT_WRITE));
        std::uint8_t foreign[16];std::memcpy(foreign,active.after,16);foreign[15]^=1;std::memcpy(mapped,foreign,16);
        assert(!host_mprotect(mapped,mapped_size,original_prot));
        // Foreign bytes: teardown succeeds as a pass-through and leaves them alone.
        assert(remove_hook(active,query)&&!active.installed&&active.passthrough);assert(mapped_prot==original_prot);
        assert(!host_mprotect(mapped,mapped_size,PROT_READ|PROT_EXEC));assert(!std::memcmp(mapped,foreign,16));
        assert(!host_mprotect(mapped,mapped_size,PROT_READ|PROT_WRITE));std::memcpy(mapped,active.before,16);
        assert(!host_mprotect(mapped,mapped_size,PROT_READ|PROT_WRITE));
        code[15]^=1;assert(!host_mprotect(mapped,mapped_size,original_prot));
        assert(!install_hook(active,query));assert(mapped_prot==original_prot&&!active.installed);
        restore_prot=original_prot;deny_restore=true;
        assert(!install_hook(active,query)); // CAS fails on foreign bytes, restore still pending
        assert(!active.installed&&active.restore_pending);
        assert(!remove_hook(active,query)&&active.restore_pending);
        deny_restore=false;assert(remove_hook(active,query)&&!active.restore_pending);
        assert(!host_mprotect(mapped,mapped_size,PROT_READ|PROT_WRITE));std::memcpy(mapped,active.before,16);
        assert(!host_mprotect(mapped,mapped_size,original_prot));
        deny_restore=true;assert(!install_hook(active,query));
        assert(active.installed&&active.restore_pending);
        assert(!remove_hook(active,query)&&!active.installed&&active.restore_pending);
        deny_restore=false;assert(restore_hook_protection(active)&&!active.restore_pending);
        assert(mapped_prot==original_prot);
        munmap(active.trampoline,active.page_size);munmap(mapped,mapped_size);
    }
    std::puts("PASS: protocol identity/deadline guards, exact files, atomic ownership, instruction rejection, 12..16-byte register jumps, RX/exec-only hook/trampoline/restore and refusal cleanup, trampoline pool, 5/12/13/14-byte detour chaining, stacked teardown, moved branches and RIP-relative entries, ShellUI lock; no console calls");
}
