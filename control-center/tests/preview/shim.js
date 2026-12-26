// Browser stand-in for the bits of Sony's react-native the panel uses.
const {React,createRoot}=R; const h=React.createElement;
const flat=s=>Array.isArray(s)?Object.assign({},...s.map(flat)):s||{};
const css=s=>{s={...flat(s)};const o={};
 for(let[k,v]of Object.entries(s)){
  if(k==='paddingHorizontal'){o.paddingLeft??=v;o.paddingRight??=v}
  else if(k==='paddingVertical'){o.paddingTop??=v;o.paddingBottom??=v}
  else if(k==='marginHorizontal'){o.marginLeft??=v;o.marginRight??=v}
  else if(k==='marginVertical'){o.marginTop??=v;o.marginBottom??=v}
  else if(k==='lineHeight')o.lineHeight=v+'px'; else if(k==='flex'){o.flexGrow=v;o.flexShrink=1;o.flexBasis=0} else o[k]=v}
 if(['borderWidth','borderTopWidth','borderBottomWidth','borderLeftWidth','borderRightWidth'].some(k=>k in s)){const w=s.borderWidth||0;delete o.borderWidth;for(const e of['Top','Right','Bottom','Left'])o['border'+e+'Width']=s['border'+e+'Width']??w;o.borderStyle='solid'}
 return o};
const View=React.forwardRef((p,ref)=>{const el=React.useRef();
 React.useImperativeHandle(ref,()=>({focus(){el.current&&el.current.focus()}}));
 const key=e=>{const m={ArrowLeft:'onLeftKeyDown',ArrowRight:'onRightKeyDown',ArrowUp:'onUpKeyDown',ArrowDown:'onDownKeyDown',Escape:'onBackKeyDown',s:'onSquareKeyDown'}[e.key];
  if(m&&p[m]){if(p[m]({keyEventType:e.repeat?'Repeat':'Down'})===false)e.stopPropagation()} else if(e.key==='Enter'&&p.focusable){p.onPress&&p.onPress();e.stopPropagation()}};
 return h('div',{ref:el,className:'v'+(p.focusable?' f':''),tabIndex:p.focusable?0:undefined,'data-id':p.testID,'aria-label':p.accessibilityLabel,style:css(p.style),onFocus:p.onFocus?e=>{e.stopPropagation();p.onFocus()}:undefined,onClick:p.onPress?e=>{e.stopPropagation();p.onPress()}:undefined,onKeyDown:key},p.children)});
const FS={Size4XSmall:15,Size3XSmall:18,Size2XSmall:21,SizeXSmall:24,SizeSmall:27,SizeNormal:30,SizeLarge:36}; // the PS5's own, from its log; its letters are about 4% narrower than Adwaita Sans
const Text=p=>{const f=flat(p.style).fontSize;if(!Object.values(FS).includes(f))throw Error('Unsupported fontSize: '+f);const n=p.numberOfLines;return h('div',{className:n===1?'t':'t w',style:{...css(p.style),fontSize:f*.97,...(n>1?{display:'-webkit-box',WebkitLineClamp:n,WebkitBoxOrient:'vertical',overflow:'hidden'}:{})}},p.children)};
const Image=p=>h('img',{src:p.source.uri.replace('/user/data/dcord/menu/','../../assets/').replace('/user/data/dcord/overlay/av/','../../assets/').replace(/^.user.data.dcord.overlay.tx.(.*)\.png$/,(_,id)=>tx[id]),style:{position:'relative',...css(p.style)}});
const TextInput=React.forwardRef((p,ref)=>h('input',{ref,onFocus:e=>{e.stopPropagation();p.onFocus&&p.onFocus()},style:css(p.style),placeholder:p.placeholder,'data-id':p.testID,defaultValue:p.defaultValue,onChange:e=>p.onChangeText(e.target.value),onKeyDown:e=>{if(e.key==='Enter')p.onSubmitEditing()}}));
 const Selectable=()=>null;
const PopupMenuPS=p=>{const r=React.useRef();React.useEffect(()=>{r.current.children[p.initialFocusItem.itemIndex].focus()},[]);
 return h('div',{ref:r,className:'menu',style:{position:'absolute',right:0,top:200,background:'#2b3032',zIndex:9,padding:8,minWidth:280},onKeyDown:e=>{e.stopPropagation();if(e.key==='Escape'){p.onRequestClose();p.onClose()}}},p.contextItems.map((c,i)=>h('div',{key:i,tabIndex:0,'data-id':'opt'+i,style:{height:70,fontSize:28},onKeyDown:e=>{if(e.key==='Enter'){e.stopPropagation();p.onItemSelect({nativeEvent:{position:i}});p.onRequestClose({});p.onClose({})}}},(c.props.checked?'\u2713 ':'')+c.props.label)))};
const jsx={jsx:(t,p,k)=>h(t,k===undefined?p:{...p,key:k}),jsxs:(t,p,k)=>h(t,k===undefined?p:{...p,key:k})};
// The dock button in the sizes of Sony's own styles: a 56 wide button, the 48 wide icon in its middle, in a view that the
// PS5 squeezes to the 48 of the box around it (a browser would not), so 50% there is not the button's middle. Selected, Sony draws a white circle as wide as the button and turns the icon dark.
const Button=p=>h('div',{style:{...css(p.style),display:'flex',borderRadius:28,background:p.selected?'#fff':'none'}},h('img',{id:'dock-icon',src:p.icon.uri.replace('/user/data/dcord/menu/','../../assets/'),style:{...css(p.iconSize),filter:p.selected?'brightness(.12)':'none'}}));
globalThis.dock=selected=>{const e=document.createElement('div');e.id='dock';e.style.cssText='position:fixed;inset:0;background:#0b0f10;zoom:4';document.body.append(e);const c={display:'flex',justifyContent:'center',alignItems:'center'};
 globalThis.dockRoot=createRoot(e);dockRoot.render(h('div',{style:{...c,position:'absolute',left:26,top:26,width:48,height:48}},h('div',{style:{position:'relative',width:48,height:56}},dockProps.getIcon({style:{...c,width:56,height:56},iconSize:{width:48,height:48},icon:dockProps.icon,selected}))))};
const RNmod={View,Text,Image,TextInput,StyleSheet:{create:x=>x},FontSizePS:FS,FocusLayerPS:View,PopupMenuPS,Button,MenuListItemPS:{Selectable},findNodeHandle:x=>x};
const ReactMod={...React};
globalThis.base_dll={c:{r:{exports:ReactMod},j:{exports:jsx}}};
globalThis.__dcordRequire={c:{1:{exports:RNmod}}};
globalThis.logs=[];const ol=console.log;console.log=(...a)=>{if(a[0]==='[dcord] key')return __dcordKey('ab'.repeat(32));if(a[0]==='[dcord] pull')return;logs.push(a.join(' '));ol(...a)};
// A pretend core with long names, a full call and more rooms than fit.
const who=(id,name,o)=>({id,name,self:false,avatar:'',mute:false,deaf:false,volume:100,silenced:false,...o});
globalThis.fake={ready:true,icons:{9:'dcord',50:'',51:'dcord'},rooms_total:14,rooms_live:4,prefs:{mic_gain:4,call_volume:5,headset_volume:10,golive_quality:0,notify_dm:1,notify_server:1,overlay_hold:3},
 call:{state:'connected',channel:'1',guild:'9',name:'Squad Lounge',server:'Night Shift',icon:'dcord',mute:false,system_mute:false,deaf:false,since_ms:Date.now()-768000,live:'off',viewers:0,speaking:['2'],
  people:[who('1','Me',{self:true}),who('2','Nova'),who('3','Rin the Magnificent',{mute:true}),who('4','Kai'),who('5','\u00c9lodie'),who('6','\ud83d\ude80 Zed')]},
 rooms:['Squad Lounge','A very long voice channel name that never ends','Midnight Crew','Ember','Lantern','Pier','Free Play','AFK','Music','General','Lounge','Duo 1','Duo 2','Trio'].map((name,i)=>({guild:i===2?'':'9',channel:String(i+1),name,server:i===2?'Group call':'Night Shift',owned:false,names:i<4?'Nova, Rin the Magnificent, Kai':'',count:i<4?6-i:0,faces:i<4?[{name:'Nova',avatar:'dcord'},{name:'Rin',avatar:''},{name:'Kai',avatar:''}]:[]})).concat(['My own server','Cinder Circuit','Mosslight','A server with a really long name that never ends','Zed'].map((server,i)=>({guild:String(50+i),channel:String(500+i),name:'General',server,owned:!i,names:'',count:0})))};
const chatOf=(id,name,o)=>({id,name,icon:'',guild:'',server:'',user:'',can_send:true,unread:false,mentions:0,...o});
Object.assign(fake,{waiting:3});
globalThis.talk={chats:{recent:[chatOf('20','Nova',{icon:'dcord',unread:true,mentions:2}),chatOf('11','announcements-with-a-long-name',{guild:'9',server:'Night Shift',can_send:false,unread:true,mentions:1}),chatOf('21','Rin the Magnificent, Kai, \u00c9lodie',{server:'Group'}),chatOf('22','Kai')],
 friends:['Nova','Rin the Magnificent','Kai','\u00c9lodie','\ud83d\ude80 Zed','Ash','Bo','Cat'].map((name,i)=>({id:String(i+2),name,icon:i%2?'':'dcord',chat:i?'':'20',status:['online','idle','dnd'][i]||'offline',game:i?'':'A game with quite a long name that goes on'})),
 servers:['Night Shift','Cinder Circuit','A server with a really long name that never ends'].map((name,i)=>({id:String(9+i),name,icon:i?'':'dcord',channels:12-i,unread:i<2,mentions:i?0:1}))},
 channels:Array.from({length:12},(_,i)=>chatOf(String(600+i),i?'channel-'+i:'dev',{guild:'9',server:'Night Shift',category:i<2?'':'Category '+(i>>1),unread:i===3})),
 all:Array.from({length:40},(_,i)=>({id:String(100+i),name:i%3?'Nova':'Me',icon:i%3?'dcord':'',text:i%4?'Message '+i:'A much longer message that has to wrap over to the second line because somebody had a lot to say about the last round and then went on about the one before it as well, number '+i,at:Date.now()/1000-(40-i)*90,self:!(i%3),mention:i===37}))};
// The core's pictures of text the PS5's font lacks, here in the browser's fonts.
globalThis.tx={};const drawText=t=>{const c=document.createElement('canvas'),g=c.getContext('2d'),f=(t.bold?'bold ':'')+t.size*2+'px "Noto Sans Malayalam","Noto Sans",sans-serif',out=[];g.font=f;let line='';
 const put=()=>{const w=Math.min(t.width,Math.ceil(g.measureText(line).width/2)+1),id='t'+Object.keys(tx).length;c.width=w*2;c.height=Math.floor(t.size*9/5)*2;g.font=f;g.textAlign='left';g.direction=/^[\u0590-\u08ff]/.test(line)?'rtl':'ltr';g.fillStyle='#'+t.color.toString(16).padStart(6,'0');g.fillText(line,0,Math.round(t.size*2.12));tx[id]=c.toDataURL();out.push({file:id,width:w})};
 for(const word of t.text.split(' ')){if(line&&out.length<t.lines-1&&g.measureText(line+' '+word).width>t.width*2){put();line=word}else line+=(line?' ':'')+word}put();return out};
{const long='\u0d15\u0d42\u0d1f\u0d4d\u0d1f\u0d41\u0d15\u0d3e\u0d30\u0d41\u0d1f\u0d46 \u0d15\u0d33\u0d3f\u0d38\u0d4d\u0d25\u0d32\u0d02 \u0d30\u0d3e\u0d24\u0d4d\u0d30\u0d3f \u0d2e\u0d41\u0d34\u0d41\u0d35\u0d7b \u0d24\u0d41\u0d31\u0d28\u0d4d\u0d28\u0d3f\u0d30\u0d3f\u0d15\u0d4d\u0d15\u0d41\u0d02';if(location.hash==='#scripts'){fake.call.name=fake.call.server=long;fake.call.people.slice(1).forEach(p=>p.name=long);fake.rooms.forEach(r=>{r.name=long;r.server=r.server&&r.server.slice(0,6)+' '+long;if(r.names)r.names=long});talk.chats.recent.concat(talk.chats.friends,talk.chats.servers,talk.channels).forEach(q=>{q.name=long;if(q.server)q.server=long});talk.all.forEach(m=>m.name=long)}}
talk.all[39].text='\u0d2e\u0d1a\u0d4d\u0d1a\u0d3e\u0d28\u0d47, \u0d07\u0d28\u0d4d\u0d28\u0d4d \u0d30\u0d3e\u0d24\u0d4d\u0d30\u0d3f 9 \u0d2e\u0d23\u0d3f\u0d15\u0d4d\u0d15\u0d4d match \u0d15\u0d33\u0d3f\u0d15\u0d4d\u0d15\u0d3e\u0d02? '.repeat(3).trim();talk.all[38].text='\u092d\u093e\u0908, \u0906\u091c \u0930\u093e\u0924 9 \u092c\u091c\u0947 ranked?';talk.all[37].name='\u05e0\u05d5\u05e2\u05d4';talk.all[37].text='\u05d0\u05d7\u05d9, \u05de\u05e9\u05d7\u05e7\u05d9\u05dd \u05d4\u05e2\u05e8\u05d1?';
globalThis.menuWords=globalThis.menuWords||{language:1};globalThis.settingsList=globalThis.settingsList||[]; // run.py: tests/settings.json
globalThis.XMLHttpRequest=class{open(m,u){this.m=m;this.u=u}setRequestHeader(){}abort(){}send(b){setTimeout(()=>{const f=globalThis.fake,p=new URL(this.u).pathname;b=b&&JSON.parse(b);
 if(this.m==='POST'){if(p==='/api/voice/set')Object.assign(f.call,b);if(p==='/api/voice/leave')Object.assign(f.call,{state:'idle',channel:'',people:[],live:'off'});if(p==='/api/voice/broadcast')f.call.live=b.on?'live':'off';if(p==='/api/prefs')Object.assign(f.prefs,b);
  if(p==='/api/voice/person'){const q=f.call.people.find(x=>x.id===b.user);if('muted'in b)q.silenced=b.muted;else q.volume=b.volume}
  if(p==='/api/menu/join'){const r=f.rooms.find(x=>x.channel===b.channel);Object.assign(f.call,{state:'connected',channel:r.channel,name:r.name,server:r.server,live:'off',since_ms:Date.now(),people:[who('1','Me',{self:true})]})}}
 const q=new URL(this.u).searchParams,all=talk.all,end=q.get('before')?all.findIndex(m=>m.id===q.get('before')):all.length;
 let extra=q.get('chats')?{chats:talk.chats}:q.get('guild')?{guild:q.get('guild'),channels:talk.channels}:q.get('chat')?{chat:q.get('chat'),newest:all[all.length-1].id}:{};
 if(q.get('audio'))extra={audio:{overlay:'off',list:'0.0.0.0;in:'+(f.prefs.microphone||0)+':0.0.0~Automatic (TV / Controller),1.0.0~TV / Controller;out:'+Math.min(f.prefs.speaker||0,2)+':0.0.0~Automatic (Headphone Zone x ddHiFi DA),1.0.0~TV / Controller,3.0.0~Rin%E2%80%99s Buds'}};
 if(p==='/api/menu/text')extra={texts:b.texts.map(drawText)};
 if(p==='/api/menu/messages')extra={status:200,messages:all.slice(Math.max(0,end-30),end),more:end>30,oldest:all[Math.max(0,end-30)].id,last:all[Math.max(0,end-1)].id,newest:all[all.length-1].id,unread:false};
 if(p==='/api/send')all.push({id:String(+all[all.length-1].id+1),name:'Me',icon:'',text:b.content,at:Date.now()/1000,self:true,mention:false});
 this.readyState=4;this.status=this.m==='POST'&&p!=='/api/send'&&p!=='/api/menu/text'?202:200;this.responseText=JSON.stringify(p==='/api/menu/text'?extra:this.m==='POST'?{status:200,body:{id:'20'}}:{...f,language:menuWords.language,theme:menuWords.theme,colors:this.u.includes('settings=1')?menuWords.colors:undefined,words:this.u.includes('settings=1')?menuWords.words:undefined,settings:this.u.includes('settings=1')?globalThis.settingsList:undefined,...extra});this.onreadystatechange()},20)}};
globalThis.StockButton=function(p){globalThis.dockProps=p;return h('div',{id:'popup',style:{position:'absolute',left:67,bottom:178,width:p.menuWidth||652,height:p.menuHeight,maxHeight:810,background:'#2e3331'}},h(React.Fragment,{},globalThis.__open===false?null:p.getMenu({})))};
globalThis.start=()=>{ // sniff ControlButton exactly as Control Center would
 base_dll.c.j.exports.jsx(StockButton,{label:'x',icon:'y',getMenu(){}});
 globalThis.root=createRoot(document.getElementById('root'));root.render(h(__dcordPanel.DcordControl,{}))};
