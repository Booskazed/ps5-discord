"""Walks the menu in a browser. Prints focus and overflow, and fails when one is wrong. Run from control-center/.

  run.py [code...]   in these languages (de, pt_BR...; en: English, the default), all at once.
                     scripts: in English, with long names the PS5's font lacks
  THEME=32 run.py    in the colours of a theme (src/themes.h id)"""
import json, os, re, subprocess, sys
if len(sys.argv)>2:
    runs=[(c,subprocess.Popen([sys.executable,__file__,c],stdout=subprocess.PIPE,stderr=subprocess.STDOUT,text=True)) for c in sys.argv[1:]]
    outs=[(c,r.communicate()[0],r.returncode) for c,r in runs]
    for c,out,failed in outs: print(c+':',out if len(outs)==1 else (out[out.rfind('FAILED'):] if 'FAILED' in out else out[-600:]).strip() if failed else out.strip().splitlines()[-1])
    sys.exit(any(failed for _,_,failed in outs))
CODE=sys.argv[1] if len(sys.argv)>1 else 'en'
language,words=1,{} # as GET /api/menu sends them
if CODE not in ('en','scripts'):
    table=re.findall(r'^    // (\w+)\n((?:    ".*"\n?)+)',open('../src/menu_words.inc').read().replace('",\n','"\n'),re.M)
    language=2+[c for c,_ in table].index(CODE)
    words=json.loads(''.join(json.loads(x) for x in re.findall(r'^    (".*")$',dict(table)[CODE],re.M)))
THEME=int(os.environ.get('THEME',0)) # as GET /api/menu sends it: the default has no colours
colors=dict(zip(('fill','mark','disc'),('#'+c for c in re.findall(r'\{0x(\w+), 0x(\w+), 0x(\w+)\}\},',open('../src/themes.h').read())[THEME]))) if THEME else None
OUT='build/preview'+('' if CODE=='en' else '/'+CODE)+(f'/theme{THEME}' if THEME else '')
bad=[]
LONG=('Rin the Magnificent','long name','long-name','never ends','ddHiFi') # names that are too long on purpose: cut with dots
def say(*a,ok=True):
    print(*a)
    if not ok: bad.append(' '.join(map(str,a)))
from playwright.sync_api import sync_playwright
os.makedirs(OUT,exist_ok=True)
E=os.environ.get('CHROMIUM') # when Playwright's own browser is missing
with sync_playwright() as p:
    b=p.chromium.launch(executable_path=E); pg=b.new_page(viewport=dict(width=1920,height=1080))
    pg.set_default_timeout(4000); errs=[]; pg.on('pageerror',lambda e:errs.append(str(e))); pg.on('console',lambda m:errs.append(m.text) if m.type in('error','warning') else None)
    pg.add_init_script('globalThis.settingsList='+open('tests/settings.json').read()+';globalThis.menuWords='+json.dumps(dict(language=language,words=words,theme=THEME,colors=colors)))
    pg.goto('file://'+os.path.abspath('tests/preview/index.html')+'#'+CODE); pg.wait_for_timeout(500)
    foc=lambda:pg.evaluate("document.activeElement.dataset.id")
    clip=dict(x=40,y=60,width=1250,height=860)
    fits=lambda:pg.evaluate("""(()=>{const P=document.querySelector('#popup').getBoundingClientRect();let bad=[];document.querySelectorAll('#popup *').forEach(e=>{const r=e.getBoundingClientRect();if(r.bottom>P.bottom+1||r.right>P.right+1||r.left<P.left-1||r.top<P.top-1)bad.push((e.dataset.id||e.textContent.slice(0,20)||e.src||e.tagName)+' '+Math.round(r.right-P.right)+','+Math.round(r.bottom-P.bottom))});
          document.querySelectorAll('.t').forEach(e=>{const b=e.closest('.f');if(e.scrollWidth>e.clientWidth+1||b&&e.offsetWidth>b.clientWidth)bad.push('CLIP '+e.textContent)});document.querySelectorAll('#popup img[src^=data]').forEach(e=>{const p=e.parentElement;if(e.offsetWidth>p.clientWidth+1||p.offsetWidth>p.parentElement.clientWidth+1||!e.naturalWidth)bad.push('CLIP drawn text '+e.offsetWidth+' in '+p.clientWidth)});return bad})()""")
    def shot(n):
        pg.wait_for_timeout(350); pg.screenshot(path=f'{OUT}/{n}.png',clip=clip)
        o=fits()
        say(n,'focus',foc(),'overflow',o[:12],ok=all(x.startswith('CLIP') and any(l in x for l in LONG) for x in o))
    press=lambda k:(pg.keyboard.press(k),pg.wait_for_timeout(60))
    go=lambda i:(pg.focus(f'[data-id="dcord-{i}"]'),press('Enter'),pg.wait_for_timeout(300))
    def step(): # Down: the menu's own handler at the end of the list, else the next row as on the PS5
        was=foc(); press('ArrowDown')
        if foc()==was: pg.evaluate("(()=>{const a=[...document.querySelectorAll('#popup [data-id]')],n=a[a.indexOf(document.activeElement)+1];n&&n.focus()})()"); pg.wait_for_timeout(60)
    def chk(n,*ok):
        pg.wait_for_timeout(350); f=foc(); good=f in ['dcord-'+x for x in ok]; say('FOCUS',n,f,'OK' if good else 'BAD',ok=good)
    chk('open','voice','rooms'); shot('home')
    for name in ('dock','dock-selected'): # the badge has to lie over the bubble's top right corner
        pg.evaluate(f"dock({str(name!='dock').lower()})"); pg.wait_for_timeout(150); pg.screenshot(path=f'{OUT}/{name}.png',clip=dict(x=0,y=0,width=400,height=400))
        at=pg.evaluate("(()=>{const r=i=>document.querySelector(i).getBoundingClientRect(),i=r('#dock-icon'),b=r('[data-id=dcord-status]');return [(b.x+b.width/2-i.x)/i.width*48,(b.y+b.height/2-i.y)/i.width*48,b.width/i.width*48]})()")
        say(name,'badge at',at,ok=all(abs(a-w)<.1 for a,w in zip(at,(37.5,13.5,17)))); pg.evaluate("dockRoot.unmount();document.getElementById('dock').remove()")
    go('voice'); shot('voice'); pg.focus('[data-id=dcord-2]'); press('ArrowRight'); press('ArrowRight'); go('3'); shot('voice2')
    pg.focus('[data-id=dcord-4]'); press('ArrowDown'); chk('people list moves','5'); press('ArrowDown'); chk('last person','6'); shot('voice3')
    go('chat'); chk('messages','chat-20'); shot('chats'); go('friends'); chk('friends','friend-2'); shot('friends'); press('Escape'); chk('friends back','friends')
    go('guilds'); chk('servers','guild-9'); shot('guilds'); go('guild-9'); chk('channels','chat-600'); shot('channels')
    pg.focus('[data-id=dcord-chat-603]')
    for n in range(4,12): press('ArrowDown'); chk('down',f'chat-{600+n}')
    shot('channels-end'); press('Escape'); chk('channels back','guild-9'); press('Escape'); chk('servers back','guilds'); pg.focus('[data-id=dcord-chat-20]')
    go('chat-20'); chk('newest message','msg-139'); shot('chat')
    for n in range(138,109,-1): pg.focus(f'[data-id=dcord-msg-{n}]') if pg.query_selector(f'[data-id=dcord-msg-{n}]') else press('ArrowUp')
    chk('oldest loaded','msg-110'); press('ArrowUp'); chk('older row','older'); shot('older'); press('Enter'); chk('older loaded','msg-109'); shot('older2')
    go('msg-108'); chk('one message','back'); shot('message'); press('Escape'); chk('message back','msg-108')
    pg.fill('[data-id=dcord-compose]','typed msg'); pg.focus('[data-id=dcord-compose]'); press('Enter'); chk('sent','compose'); pg.input_value('[data-id=dcord-compose]') and errs.append('the draft stayed after sending'); shot('sent')
    press('Escape'); chk('one back','chat-20'); pg.focus('[data-id=dcord-chat-11]'); go('chat-11'); shot('readonly'); press('Escape'); chk('read only back','chat-11')
    press('Escape'); chk('chat back','chat'); press('Escape'); chk('home','voice')
    pg.evaluate("Object.assign(fake.call,{mute:true,deaf:true,live:'live'})"); pg.wait_for_timeout(1300); shot('home-off'); go('voice'); shot('voice-off'); press('Escape')
    pg.evaluate("Object.assign(fake.call,{mute:false,deaf:false,live:'off'})"); pg.wait_for_timeout(1300)
    go('live'); shot('live'); go('broadcast'); shot('homelive'); go('rooms'); chk('own call','room-1'); shot('rooms')
    press('s'); chk('square to groups','room-3'); press('s'); chk('square to servers','server-50'); shot('rooms-servers')
    pg.focus('[data-id=dcord-server-52]'); press('ArrowDown'); chk('server list moves','server-54')
    shot('rooms-end'); press('s'); chk('square to top','room-1')
    press('s'); press('s'); chk('servers','server-50'); pg.focus('[data-id=dcord-server-9]')
    go('server-9'); chk('own room','room-1'); shot('server')
    press('s'); chk('square to empty','room-5'); press('s'); chk('square to live','room-1')
    pg.focus('[data-id=dcord-room-2]'); pg.evaluate("Object.assign(fake.rooms[1],{count:0,names:''})"); pg.wait_for_timeout(1300); chk('everybody left: row moved, focus kept','room-2')
    pg.evaluate("Object.assign(fake.rooms[1],{count:5,names:'Nova, Rin the Magnificent, Kai'})"); pg.wait_for_timeout(1300); chk('and back again','room-2')
    pg.focus('[data-id=dcord-room-7]')
    for n in range(8,15): press('ArrowDown'); chk('down',f'room-{n}')
    shot('server-end')
    pg.focus('[data-id=dcord-room-14]'); pg.evaluate("fake.rooms.splice(13,1)"); pg.wait_for_timeout(1300); chk('focused room ended','room-13')
    press('Escape'); chk('server back','server-9'); go('server-50'); shot('small'); press('Escape'); chk('small back','server-50'); go('server-9')
    go('room-2'); shot('switch'); chk('switch','cancel'); press('Escape'); chk('switch back','room-2')
    go('room-2'); go('switch'); pg.wait_for_timeout(200); shot('alone'); chk('joined','mic'); press('Escape'); chk('joined back','voice')
    go('settings'); shot('settings')
    for x in ('Voice','Go Live','Overlay','Alerts'):
        go('set-'+x); shot('set-'+x)
        i=''
        while foc()!=i: # down to the last row, which a long page scrolls to
            i=foc(); pg.wait_for_timeout(80); low=[x for x in fits() if not x.startswith('CLIP')]; say('HELP',i,'BAD' if low else 'ok',low,ok=not low); step()
        shot('end-'+x)
        press('Escape'); chk('back '+x,'set-'+x)
    go('set-Voice')
    while foc()!='dcord-pref-bt_handsfree': was=foc(); step(); assert foc()!=was,'no such row'
    press('Enter'); pg.wait_for_timeout(300); print('PICKER',pg.evaluate('document.activeElement.innerText')); pg.focus('[data-id=opt1]'); press('Enter'); chk('picked','pref-bt_handsfree'); print('VALUE',pg.inner_text('[data-id=dcord-pref-bt_handsfree]')); shot('picked')
    for x in ('pref-input','pref-output'):
        go(x); shot('devices'); pg.focus('[data-id=opt1]'); press('Enter'); chk('device picked',x); was=pg.inner_text('[data-id=dcord-'+x+']'); pg.wait_for_timeout(1300)
        now=pg.inner_text('[data-id=dcord-'+x+']'); say('KEPT',x,now.split(chr(10)),ok=now==was and '(' not in now)
    shot('needs-overlay'); press('Escape')
    press('Escape')
    go('chat'); go('chat-22'); pg.focus('[data-id=dcord-compose]'); pg.keyboard.type('half a mess'); pg.evaluate("Object.assign(fake.call,{state:'idle',channel:'',people:[]})"); pg.wait_for_timeout(1500); chk('typing survives the end of a call','compose')
    pg.focus('[data-id=dcord-send]'); press('Escape'); chk('chats again','chat-22'); press('Escape'); chk('home again','chat'); go('rooms'); go('room-2'); pg.wait_for_timeout(300); press('Escape')
    go('voice'); go('leave'); shot('leave'); go('exit'); shot('left'); chk('left','rooms')
    go('chat'); shot('chatoff'); press('Escape'); go('rooms'); chk('rooms off','room-1','room-2'); go('room-1'); pg.wait_for_timeout(200); chk('rejoin','mic'); press('Escape'); chk('rejoin back','voice')
    # Keys at any moment of a refresh: the highlight must stay in the list of messages.
    pg.reload(); pg.wait_for_timeout(500); go('chat'); go('chat-20')
    tries,lost=pg.evaluate("""async()=>{
      const id=()=>document.activeElement.dataset.id||'none', wait=ms=>new Promise(r=>setTimeout(r,ms));
      const key=k=>document.activeElement.dispatchEvent(new KeyboardEvent('keydown',{key:k,bubbles:true}));
      const task=()=>new Promise(r=>{const c=new MessageChannel();c.port1.onmessage=r;c.port2.postMessage(0)});
      let n=0, lost=0; const end=performance.now()+8000;
      while(performance.now()<end&&menuWords.language===1){
        if(document.querySelector('[data-id=dcord-older]')) for(let i=0;i<30;i++){[...document.querySelectorAll('[data-id^=dcord-msg]')].pop().focus(); key('ArrowDown'); await wait(5)}
        document.querySelector('[data-id^=dcord-msg]').focus(); await wait(5);
        __dcordPanel.sync(); const at=performance.now()+Math.random()*6; while(performance.now()<at) await task();
        key('ArrowUp'); await wait(20); n++; if(!/msg|older/.test(id())) lost++;
      } return [n,lost]}""")
    say('KEYS during a refresh:',tries,'tries,',lost,'lost',ok=(tries>50 or CODE!='en') and not lost)
    print('\n'.join(pg.evaluate('logs')[:4])); print('ERRORS',errs[:8]); b.close()
if errs or bad: sys.exit('\n'.join(['FAILED']+bad+errs))
print('PASS: every page of the menu in a browser')
