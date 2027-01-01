'use strict';
// All state is disposable. This review never invokes a network, modem or camera API.
const $ = query => document.querySelector(query);
const paths = {
  'First run':'M2 5l7 7-7 7M12 19h10',
  lock:'M5 10h14v11H5zM8 10V7a4 4 0 0 1 8 0v3M12 14v3',
  Home:'M3 10l9-7 9 7v11h-6v-7H9v7H3z',
  Tools:'M3 3h7v7H3zM14 3h7v7h-7zM3 14h7v7H3zM14 14h7v7h-7z',
  Cover:'M6 2h12v8H6zM6 14h12v8H6zM10 18h4',
  Phone:'M3 3h5l2 5-3 2q2 5 7 7l2-3 5 2v4c-1 3-9 0-14-5S1 4 3 3z',
  Messages:'M3 4h18v13H9l-6 4zM7 9h10M7 13h6',
  Contacts:'M3 21v-2c0-7 18-7 18 0v2M12 3a4 4 0 1 0 .001 8A4 4 0 0 0 12 3z',
  Recents:'M3 10a9 9 0 1 1 1 7M3 4v6h6M12 7v5l3 2',
  'Wi-Fi':'M1 8q11-10 22 0M5 12q7-7 14 0M8 16q4-4 8 0M12 20h.1',
  Browser:'M12 2a10 10 0 1 0 0 20 10 10 0 1 0 0-20M2 12h20M12 2q-10 10 0 20 10-10 0-20',
  Wikipedia:'M2 4q5-2 10 1 5-3 10-1v15q-5-2-10 1-5-3-10-1zM12 5v15',
  WhatsApp:'M3 21l1-5a9.5 9.5 0 1 1 4 4zM9 7q-2 6 7 9l1-2-3-1M9 7l2 3-1 1',
  Uber:'M3 11l2-6h14l2 6v8H3zM3 11h18M7 15h1M16 15h1M5 19v2M19 19v2',
  Camera:'M3 7h4l2-3h6l2 3h4v13H3zM12 10a3.5 3.5 0 1 0 .1 7A3.5 3.5 0 0 0 12 10z',
  'QR scanner':'M3 8V3h5M16 3h5v5M21 16v5h-5M8 21H3v-5M7 7h3v3H7zM14 7h3v3h-3zM7 14h3v3H7zM14 14h3v3',
  keyboard:'M2 5h20v14H2zM6 9h.1M10 9h.1M14 9h.1M18 9h.1M6 12h.1M10 12h.1M14 12h.1M18 12h.1M8 15h8',
  Stopwatch:'M12 6a8 8 0 1 0 .1 16A8 8 0 0 0 12 6M10 2h4M12 2v4M12 10v4l3 2M18 8l2-2',
  Themes:'M12 2a10 10 0 1 0 0 20c4 0-1-6 4-6 10 0 6-14-4-14zM6 12h.1M9 8h.1M14 7h.1M18 10h.1',
  'Device info':'M12 2a10 10 0 1 0 .1 20A10 10 0 0 0 12 2M12 11v6M12 7v.2',
  Battery:'M2 7h18v10H2zM23 10v4M5 10h10v4H5z',
  end:'M2 15v-3c3-5 17-5 20 0v3h-5l-1-3h-8l-1 3z',
  up:'M5 15l7-7 7 7', down:'M5 9l7 7 7-7', left:'M15 5l-7 7 7 7', right:'M9 5l7 7-7 7',
  check:'M4 13l5 5L20 6'
};
const icon = name => `<svg viewBox="0 0 24 24" aria-hidden="true"><path d="${paths[name]}"/></svg>`;
const groups = {
  Device:['First run','Home','Tools','Cover'],
  Phone:['Phone','Messages','Contacts','Recents'],
  Online:['Wi-Fi','Browser','Wikipedia','WhatsApp','Uber'],
  Utilities:['Camera','QR scanner','Stopwatch','Themes','Device info']
};
const screens = Object.values(groups).flat();
const apps = [...OpenFlip.items({screen:'Tools'})];
for (const tool of ['Wi-Fi','QR scanner']) {
  if (!apps.includes(tool)) apps.splice(apps.indexOf('Themes'),0,tool);
}
const names = OpenFlip.items({screen:'Contacts'});
const themes = OpenFlip.themes;
const sample = ['Studio','Workshop','Garden'];
const networkRows = [['Scan QR code','QR scanner'],...sample.map(name=>[name,'Wi-Fi']),['Enter manually','keyboard']];
const pages = [
  ['Moon', 'The Moon is Earth’s only natural satellite. Its surface is marked by ancient craters, dark plains and bright highlands.',
    'From Earth, the same side of the Moon is always visible. The light we see comes from the Sun.',
    'A lunar day lasts about a month. Shadows stretch across the surface as the Sun rises above the horizon.',
    'The first people to walk on the Moon arrived in July 1969.'],
  ['Earth','Earth is the third planet from the Sun. The Moon travels around it, completing one orbit in about 27 days.',
    'Water covers most of the surface. Clouds form as water vapour rises and cools in the atmosphere.',
    'Sunlight powers the water cycle and makes it possible for plants to grow.'],
  ['Sun','The Sun is the star at the centre of the Solar System. Light from the Sun takes about eight minutes to reach Earth.',
    'The Moon reflects a small part of this light. On a clear night a full moon can cast a shadow.',
    'The outer atmosphere of the Sun is called the corona.']
];
const defaults = () => ({
  theme:0, closed:false, wifi:true, connected:null, linked:false,
  calls:[['Jamie Chen','Outgoing'],['Alex Morgan','Missed']],
  threads:{Messages:[['On my way. See you at six.'],['Are you free later?'],['Thanks!']],
           WhatsApp:[['Meet at the library?'],['The train is here.'],['Coffee tomorrow?']]},
  elapsed:0, started:null, call:null, digits:'', drafts:{}, stack:[], current:{name:'Home',i:0}
});
let state = defaults();
const view = () => state.current;
function go(name, fields = {}) {
  state.stack.push(state.current);
  state.current = {name, i:0, ...fields};
}
function openScreen(name) {
  clearTimeout(tapTimer);
  state.closed = name === 'Cover';
  state.call = null;
  state.warm = null;
  state.stack = [];
  state.current = {name:'Home',i:0};
  if (name==='First run') { state.connected=null; step('start'); return; }
  if (name !== 'Home' && !state.closed) go(name,{i:name === 'Themes' ? state.theme : 0});
}
function back() {
  state.current = state.stack.pop() || {name:'Home',i:0};
}
function selectRoute(name) {
  if (!screens.includes(name)) return;
  openScreen(name);
  render();
}
function elapsed() {
  return state.elapsed + (state.started === null ? 0 : Date.now() - state.started);
}
function clock(ms) {
  return [Math.floor(ms/3600000),Math.floor(ms/60000)%60,Math.floor(ms/1000)%60]
    .map(x => String(x).padStart(2,'0')).join(':');
}
const now = () => new Date().toTimeString().slice(0,5);
const today = () => new Date().toLocaleDateString('en-GB',{weekday:'short',day:'numeric',month:'short'});
const listKeys = {'↑ ↓':'Move selection',Enter:'Select',Q:'Back',E:'Right softkey',Esc:'Home'};
const guides = {
  Home:['Press the centre key for Tools, or use a direction to jump straight to an app.', {Enter:'Tools','← →':'Messages / Contacts','↑':'Themes',E:'Camera','0–9':'Dial'}],
  Tools:['The launcher remembers your place when you return from an app.',listKeys],
  Cover:['Close the flip from any screen. Try an incoming call, then reopen it to answer.',{F:'Open flip',I:'Incoming call',Esc:'Decline call'}],
  Phone:['Use the number pad to try a call. Only the sample names and digits appear here.',{'0–9':'Dial',A:'Call',Q:'Back',Backspace:'Delete',Esc:'End / Home'}],
  Messages:['Read a sample thread and try a local reply. No message leaves the prototype.',listKeys],
  Contacts:['Open a contact to place a simulated call or see your conversation.',listKeys],
  Recents:['Choose any entry to call back. Incoming and outgoing calls update this list.',listKeys],
  'Wi-Fi':['Try joining a sample network, disconnecting or turning Wi-Fi off. No real credentials are used.',listKeys],
  Browser:['Type Moon, Earth or Sun, or choose a quick link. The review only opens local samples.',{'↑ ↓':'Search / links','← →':'Choose link',Enter:'Open',Q:'Back',E:'Search'}],
  Wikipedia:['Try the navigation on a local sample article. Follow a link, then return to the same place.',listKeys],
  WhatsApp:['Try the sample linking flow, choose a chat and reply. This does not use a real account.',listKeys],
  Uber:['Review the pickup and destination flow. This is a local example with no booking or payment.',listKeys],
  Camera:['Try the viewfinder layout with a sample landscape. The camera is never accessed.',{Enter:'Capture / Retake',Q:'Back'}],
  'QR scanner':['The sample code is recognised automatically. The preview never accesses a camera.',{Q:'Back'}],
  Stopwatch:['Start the timer, leave the screen, then come back. The timer runs until paused.',{Enter:'Start / Pause','#':'Reset',Q:'Back'}],
  Themes:['Apply any of the three device themes. Use the switches below to compare them on the current screen.',listKeys],
  'Device info':['Review the proposed information hierarchy. Values describe the target device.',{Q:'Back',Esc:'Home'}]
};
const intro = (title,detail='') => `<div class="head">${title}<span class="mini">${detail}</span></div>`;
const center = (symbol,name,text) => `<div class="center">${icon(symbol)}<div class="big">${name}</div><div class="mini">${text}</div></div>`;
function keys(left,right,middle='',centerAction=false) {
  const slot=(label,key)=>key && label ? `<button data-soft="${key}">${label}</button>` : `<span>${label}</span>`;
  $('#soft').innerHTML=slot(left,'q')+slot(middle,centerAction?'ok':'')+slot(right,'e');
  $('[data-key="q"]').setAttribute('aria-label',left?'Left softkey, '+left:'Left softkey');
  $('[data-key="e"]').setAttribute('aria-label',right?'Right softkey, '+right:'Right softkey');
}
const actionKey = (action,detail='') => keys('Back',action,detail);
function list(title, items, action='Select', note='') {
  const v = view();
  v.count = items.length;
  v.i = Math.min(items.length-1,Math.max(0,v.i));
  const roomy = items.some(item => item[2]);
  const visible = roomy?5:7;
  const start = Math.max(0, Math.min(v.i - Math.floor(visible/2),items.length-visible));
  actionKey(action);
  return intro(title,note || `${v.i+1}/${items.length}`) + items.slice(start,start+visible).map(([label,symbol,sub,tag],j) =>
    `<div class="row ${v.i===start+j?'selected':''} ${roomy?'roomy':''}">${symbol?icon(symbol):''}<div class="label"><div>${label}</div>${sub?`<div class="sub">${sub}</div>`:''}</div>${tag?`<span class="tag">${tag}</span>`:''}</div>`).join('');
}
function setup() {
  $('#sections').innerHTML = Object.entries(groups).map(([title,entries]) =>
    `<h3>${title}</h3>` + entries.map(name=>`<button data-screen="${name}">${icon(name)}${name}</button>`).join('')).join('');
  $('#jump').innerHTML = screens.map(name=>`<option>${name}</option>`).join('');
  $('#themes').innerHTML = themes.map((t,i)=>`<button data-theme="${i}">${t.name}</button>`).join('');
  $('#digits').innerHTML = [...'123456789*0#'].map((key,i) => `<button aria-label="${key}" data-key="${key}">${key}<small>${['','ABC','DEF','GHI','JKL','MNO','PQRS','TUV','WXYZ','','+',''][i]}</small></button>`).join('');
  for (const btn of document.querySelectorAll('.pad button')) {
    btn.style.gridArea = btn.dataset.key;
    if (btn.dataset.key !== 'ok') btn.innerHTML=icon(btn.dataset.key);
  }
  $('[data-key="a"]').innerHTML=icon('Phone');
  $('[data-key="escape"]').innerHTML=icon('end');
}

const escapeText = text => text.replaceAll('&','&amp;').replaceAll('<','&lt;').replaceAll('>','&gt;');
const setupLink = new URLSearchParams(location.search).has('setup');
const setupKeys = {
  start:['First run','Start with Wi-Fi or go straight to Home. No real network connection is made.',
    {'↑ ↓':'Choose action',Enter:'Select',E:'Start offline'}],
  networks:['Choose Wi-Fi','Pick a sample network, scan a sample code or enter the name manually.',
    {'↑ ↓':'Move selection',Enter:'Select',Q:'Back',E:'Rescan'}],
  manual:['Network name','Try Studio, Workshop or Garden. Only these sample names are available.',
    {Enter:'Next',F1:'Back',F2:'Delete','#':'abc / ABC / 123','*':'Symbols'}],
  password:['Try the keypad','Use only the demo password 27202720. Hold a key for its digit or press # twice for numbers.',
    {'#':'abc / ABC / 123','*':'Symbols',Q:'Back',Enter:'Join',E:'Delete'}],
  failed:['Try again','The preview only accepts the demo password. Retry or go back to choose another network.',
    {Enter:'Retry',Q:'Back',E:'Rescan'}],
  connected:['Setup complete','The sample connection stays in this tab. Continue to the Home screen.',
    {Enter:'Home'}]
};
const symbols = [..."!@#$%&*?-_+=.,:;/\\'\"()[]{}<>^~|\x60"];
const letters = [' 0','.,!?-1','abc2','def3','ghi4','jkl5','mno6','pqrs7','tuv8','wxyz9'];
const modes = ['abc','ABC','123'];
const demo = $('#sample b').textContent;
let tapTimer;

function step(stage, i = 0, manual = false) {
  clearTimeout(tapTimer);
  state.current = {name:'First run',stage,i,mask:[],mode:0,symbol:-1,manual};
  if (stage==='manual') Object.assign(view(),{edit:'ssid',ssid:manual?sample[i]:''});
}
function signature() {
  // Match the 4x solid scanlines of the native splash and its status mark.
  const h=OPENFLIP_LOGO.length*4, w=Math.max(...OPENFLIP_LOGO.map(r=>r.length))*4;
  const stroke=OPENFLIP_LOGO[0].length*4, bar=OPENFLIP_LOGO.at(-1).indexOf('_')*4;
  const lines=Array.from({length:h},(_,y)=>`M${Math.min(y,h-1-y)} ${y}h${stroke}v1h-${stroke}z`).join('');
  return `<svg viewBox="0 0 ${w} ${h}" width="${w}" height="${h}" shape-rendering="crispEdges" aria-hidden="true"><path d="${lines}M${bar} ${h-stroke}H${w}V${h}H${bar}z"/></svg>`;
}
// Preserve the native 8 x 16 bitmap grid at twice its normal size.
function wordmark() {
  const {width,height,rows}=OPENFLIP_INK.body;
  const text='OpenFlip';
  let pixels='';
  [...text].forEach((letter,i)=>rows[letter].forEach((bits,y)=>{
    for(let x=0;x<width;x++) if(bits & (1<<(width-1-x))) pixels+=`M${i*width+x} ${y}h1v1h-1z`;
  }));
  return `<strong><span class="sr">${text}</span><svg aria-hidden="true" shape-rendering="crispEdges" viewBox="0 0 ${text.length*width} ${height}"><path d="${pixels}"/></svg></strong>`;
}
function setupChoice(label,i,active) {
  return `<button class="setup-choice" data-pick="${i}" aria-pressed="${active}">${label}</button>`;
}
function setupBody(v) {
  if (v.stage==='start'||v.stage==='connected') {
    keys('','');
    if (v.stage==='start') {
      $('[data-key="e"]').setAttribute('aria-label','Right softkey, Skip');
      return `<div class="landing first">${signature()}<p>Welcome to</p>${wordmark()}
        ${setupChoice('Set up Wi-Fi',0,v.i===0)}${setupChoice('Start offline',1,v.i===1)}</div>`;
    }
    return `<div class="landing success"><span class="checkmark">${icon('check')}</span>
      <strong>Connected</strong><p>${sample[v.i]}</p>${setupChoice('Go to Home',v.i,true)}</div>`;
  }
  if (v.stage==='failed') {
    keys('Back','Rescan','Retry',true);
    return `<div class="center">${icon('Wi-Fi')}<div class="big">Couldn’t join</div>
      <div class="mini">Check the demo password<br>and try again.</div></div>`;
  }
  const head='<div class="wifi-head">Wi-Fi setup<span class="mini">WPA2</span></div>';
  if (v.stage==='networks') {
    keys('Back','Rescan','Select',true);
    return `<div class="wifi-head">Wi-Fi setup<span class="mini">${v.rescanned?'Scan complete':sample.length+' networks'}</span></div>
      <div class="network-list">${networkRows.map(([name,symbol],i)=>
        `<button data-pick="${i}" class="row ${v.i===i?'selected':''}">${icon(symbol)}<span class="label">${name}</span>${symbol==='Wi-Fi'?icon('lock'):''}</button>`).join('')}</div>`;
  }
  const manual=v.stage==='manual';
  const n=manual?v.ssid.length:v.mask.length;
  const value=manual?escapeText(v.ssid.slice(-19)):'•'.repeat(Math.min(n,19));
  const cursor=v.tap?`<b>${escapeText(candidate(v))}</b>`:'<i class="cursor"></i>';
  const field=head+`<div class="setup-label">${manual?'Network name':'Password'}<span class="mini">${n+Number(!!v.tap)}/${manual?32:63}</span></div>
    ${manual?'':`<div class="mini setup-network">${sample[v.i]}</div>`}
    <div class="setup-field">${n>19?'…':''}${value}${cursor}</div>`;
  if (v.symbol!==-1) {
    keys('Back','','Insert',true);
    return field+`<div class="symbols">${symbols.map((symbol,i)=>`<button data-symbol="${i}" class="${i===v.symbol?'current':''}">${escapeText(symbol)}</button>`).join('')}</div>`;
  }
  keys('Back','Delete',manual?'Next':'Join',true);
  return field+`<div class="setup-note mini ${v.error?'error':''}">${v.error||(manual?'':'8–63 characters')}</div>
    <div class="scheme"><button class="mode" data-soft="#"># <b>${modes[v.mode]}</b></button>
    <button data-soft="*">* Symbols</button></div>`;
}
function candidate(v) {
  const c=letters[v.tap.key][v.tap.choice];
  return v.mode===1?c.toUpperCase():c;
}
function commit(v,c) {
  clearTimeout(tapTimer);
  if (v.stage==='manual') {
    if (v.ssid.length<32) v.ssid+=c;
    else v.error='Character limit reached';
    v.tap=null;
    return;
  }
  // A match flag is enough for this sample. Never collect a password.
  if (v.mask.length<63) v.mask.push(c===demo[v.mask.length]);
  else v.error='Character limit reached';
  v.tap=null;
}
function setupPress(key,digit) {
  const v=view();
  if (v.stage==='start') {
    if (key==='up'||key==='down') v.i=1-v.i;
    else if (key==='e'||(key==='ok'&&v.i===1)) openScreen('Home');
    else if (key==='ok') step('networks');
    return;
  }
  if (v.stage==='connected') {
    if (key==='ok') openScreen('Home');
    return;
  }
  if (v.stage==='networks'||v.stage==='failed') {
    const count=networkRows.length;
    if (key==='e') { step('networks'); view().rescanned=true; }
    else if (key==='q'||key==='backspace') {
      if (v.stage==='networks') step('start');
      else step('networks',v.manual?count-1:v.i+1);
    } else if (key==='ok') {
      if (v.stage==='failed') step('password',v.i,v.manual);
      else if (v.i===0) go('QR scanner');
      else if (v.i===count-1) step('manual');
      else step('password',v.i-1);
    }
    else if (v.stage==='networks' && (key==='up'||key==='down'))
      v.i=(v.i+count+(key==='up'?-1:1))%count;
    return;
  }
  v.error='';
  if (v.symbol>=0) {
    if (key==='ok') commit(v,symbols[v.symbol]);
    if (['q','backspace','*','ok'].includes(key)) v.symbol=-1;
    else v.symbol=(v.symbol+({up:-8,down:8,left:-1,right:1}[key]||0)+symbols.length)%symbols.length;
    return;
  }
  const manual=v.stage==='manual';
  const empty=!v.tap&&!(manual?v.ssid.length:v.mask.length);
  if (key==='q'||(key==='backspace'&&empty)) {
    if (manual) step('networks',networkRows.length-1);
    else if (v.manual) step('manual',v.i,true);
    else step('networks',v.i+1);
    return;
  }
  if (['e','left','backspace'].includes(key)) {
    clearTimeout(tapTimer);
    if (v.tap) v.tap=null;
    else if (manual) v.ssid=v.ssid.slice(0,-1);
    else if (v.mask.length) v.mask.pop();
    return;
  }
  if (v.tap && (digit || key!==v.tap.key)) commit(v,candidate(v));
  if (manual && key==='type') commit(v,digit);
  else if (key==='#') v.mode=(v.mode+1)%3;
  else if (key==='*') v.symbol=0;
  else if (key==='ok'&&manual) {
    const index=sample.findIndex(name=>name.toLowerCase()===v.ssid.toLowerCase());
    if (index<0) v.error='Unknown sample network';
    else step('password',index,true);
  }
  else if (key==='ok') {
    if (v.mask.length<8) v.error='Use at least 8 characters';
    else if (v.mask.length===demo.length && v.mask.every(Boolean)) {
      state.wifi=true;
      state.connected=sample[v.i];
      step('connected',v.i);
    } else step('failed',v.i);
  } else if (/^\d$/.test(key)) {
    if (v.mode===2 || digit) commit(v,key);
    else if (manual?v.ssid.length===32:v.mask.length===63) v.error='Character limit reached';
    else {
      v.tap={key,choice:v.tap?(v.tap.choice+1)%letters[key].length:0};
      clearTimeout(tapTimer);
      tapTimer=setTimeout(()=>{
        if (view()===v && v.tap) { commit(v,candidate(v)); render(); }
      },750);
    }
  }
}

function browserStart(v) {
  return v.name==='Browser' && v.page===undefined && !v.results && !v.external;
}
function searchPanel(v) {
  v.text??='';
  v.edit=v.i===0?'address':null;
  keys('Back','Search');
  return `<div class="start-page"><div><strong>Search or address</strong>
    <button data-address="0" class="search-field ${v.edit?'focused':''}">${v.text?escapeText(v.text):'<span>example.org</span>'}</button>
    <p class="${v.warning?'warning':''}">${v.warning||'Search with DuckDuckGo'}</p></div>
    <div class="quick-links">${['Wikipedia','YouTube'].map((title,i)=>
      `<button data-address="${i+1}" class="${v.i===i+1?'focused':''}"><span aria-hidden="true">${i?'<i></i>':'W'}</span>${title}</button>`).join('')}</div></div>`;
}
function searchPress(key,direct) {
  const v=view();
  const last=v.tap;
  v.tap=null;
  if (key==='q'||(key==='backspace'&&(!v.edit||!v.text))) return back();
  if (key==='e'||key==='up') { v.i=0; return; }
  if (key==='down'&&!v.i) { v.i=1; return; }
  if (key==='ok') {
    const url=v.i===1?'https://www.wikipedia.org/':v.i===2?'https://m.youtube.com/':OpenFlipBrowser.destination(v.text);
    if (!url) { v.warning='Use words or an HTTPS address without login details.'; return; }
    const host=new URL(url).hostname;
    if (host==='html.duckduckgo.com') {
      const query=new URL(url).searchParams.get('q')?.toLowerCase()||'';
      const results=pages.map((_,i)=>i).filter(i=>pages[i][0].toLowerCase().includes(query));
      go('Browser',{results});
    } else if (host==='www.wikipedia.org'||host==='en.wikipedia.org') read(0);
    else go('Browser',{external:host});
    return;
  }
  if (v.i) {
    if (key==='left') v.i=1;
    if (key==='right') v.i=2;
    return;
  }
  v.warning='';
  if (direct) v.text+=direct;
  else if (key==='backspace') v.text=v.text.slice(0,-1);
  else if (key==='#') v.upper=!v.upper;
  else if (/^[0-9*]$/.test(key)) {
    const chars=key==='*'?'*#@+-':key==='1'?'.,!?1/:_':letters[key];
    const repeat=last?.key===key && performance.now()-last.at<750;
    const i=repeat?(last.i+1)%chars.length:0;
    if (repeat) v.text=v.text.slice(0,-1);
    v.text+=v.upper?chars[i].toUpperCase():chars[i];
    v.tap={key,i,at:performance.now()};
  }
  v.text=v.text.slice(0,2048);
}

// Each visible viewfinder gets one simulation timer. Closing, navigating or
// interrupting it invalidates the job, including any already queued callback.
let scanJob;
function visibleScanner() {
  const v=view();
  return !document.hidden&&!state.closed&&!state.call&&v.name==='QR scanner'&&!v.qr?v:null;
}
function syncScanner() {
  const v=visibleScanner();
  if (scanJob?.view===v) return;
  if (scanJob) clearTimeout(scanJob.timer);
  scanJob=null;
  if (!v) return;
  const job=scanJob={view:v};
  job.timer=setTimeout(()=>{
    if (scanJob!==job) return;
    scanJob=null;
    if (visibleScanner()!==v) return;
    v.qr='confirm';
    render();
  },900);
}
// An illustration only. It contains no QR payload or network credentials.
function scannerBody(v) {
  const title=intro('QR scanner');
  if (v.qr==='confirm') {
    keys('Back','Rescan');
    return title+`<div class="scan-result">${icon('Wi-Fi')}<p>Wi-Fi network</p>
      <strong>${sample[0]}</strong><button data-soft="ok">Join network</button></div>`;
  }
  if (v.qr==='joined') {
    keys('Back','','Done',true);
    return title+`<div class="scan-result">${icon('check')}<p>Connected</p><strong>${sample[0]}</strong></div>`;
  }
  keys('Back','');
  return title+`<div class="scanner">
    <div class="scan-frame" role="img" aria-label="Sample Wi-Fi code">
      <svg viewBox="0 0 148 148" aria-hidden="true">
        <path d="M3 29V11Q3 3 11 3H29M119 3H137Q145 3 145 11V29M145 119V137Q145 145 137 145H119M29 145H11Q3 145 3 137V119"/>
        <rect x="21" y="21" width="106" height="106" rx="5" fill="#f1f7ee" stroke="none"/>
        <g transform="translate(32 32) scale(4)" fill="#121814" stroke="none">
          <path fill-rule="evenodd" d="M0 0h7v7H0zM1 1h5v5H1zM2 2h3v3H2zM14 0h7v7h-7zM15 1h5v5h-5zM16 2h3v3h-3zM0 14h7v7H0zM1 15h5v5H1zM2 16h3v3H2z"/>
          <path d="M8 0h3v2H9v2H8zM12 1h1v4h-2V3h1zM8 5h2v3H8zM11 6h2v2h2v2h-4zM0 8h2v3H0zM3 9h3V8h1v3H3zM1 12h6v1H1zM8 9h2v4H8zM11 11h3v2h-3zM16 8h3v2h-3zM20 8h1v5h-2v-2h1zM15 11h2v4h-2zM8 14h3v2H8zM9 17h1v2h2v2H8v-1h1zM12 14h2v3h-2zM13 18h2v3h-2zM16 16h2v2h-2zM18 14h3v2h-3zM19 17h2v4h-1v-2h-1zM16 19h2v2h-2z"/>
        </g>
      </svg>
    </div></div>`;
}
function scannerPress(key) {
  const v=view();
  if (key==='q'||key==='backspace'||(key==='ok'&&v.qr==='joined')) back();
  else if (key==='e'&&v.qr==='confirm') v.qr=null;
  else if (key==='ok'&&v.qr==='confirm') {
    state.wifi=true;
    state.connected=sample[0];
    if (state.stack.at(-1)?.name==='First run') {
      back();
      step('connected',0);
    } else v.qr='joined';
  } else return false;
  return true;
}
function renderBody(v) {
  if (state.call) {
    keys('Back',state.call.ringing?'Answer':'End');
    return center('Phone',state.call.name,state.call.ringing?'Incoming call · Demo':'In call · Demo');
  }
  if (state.closed || v.name==='Home') {
    keys('Tools','Camera',today());
    return themes[state.theme].rain && !motion.matches ? '' : `<div class="home"><time>${now()}</time>${state.closed?today():''}</div>`;
  }
  const app = v.name;
  if (v.stage) return setupBody(v);
  if (app==='QR scanner') return scannerBody(v);
  if (browserStart(v)) return searchPanel(v);
  if (v.external) {
    actionKey('Search');
    const video=v.external==='m.youtube.com';
    return center('Browser',video?'YouTube':'Site preview',video?'Video stays offline in this demo.':'Outside the sample library');
  }
  if (v.page !== undefined) {
    keys('Back','Search');
    const [title,...paragraphs] = pages[v.page];
    return `<article class="reader"><h4>${title}</h4>${
      paragraphs.map(p=>`<p>${p.replace(/\b(Earth|Sun|Moon)\b/g,word => word===title ? word : `<span class="link" data-page="${pages.findIndex(x=>x[0]===word)}">${word}</span>`)}</p>`).join('')
    }<div class="orbit">Sun ················· Earth ······· Moon</div></article>`;
  }
  if (v.edit) {
    actionKey(v.edit==='search'?'Find':'Send','Demo');
    return intro(v.edit==='search'?'Search':names[v.person]) +
      `<div class="entry"><span>${escapeText(v.text)}<i class="cursor"></i></span></div>` +
      (v.warning?`<div class="mini inset">${v.warning}</div>`:'');
  }
  if (v.results) {
    if (!v.results.length) {
      actionKey('Search');
      return center('Browser','No results','Sample library');
    }
    return list('Results',v.results.map(index=>[pages[index][0],'Wikipedia','Sample article']),'Open');
  }
  switch (app) {
    case 'Tools':return list('Tools',apps.map(a=>[a,a]),'Open');
    case 'Themes':return list(app,themes.map((t,i)=>[t.name,null,['Green on black','High contrast','Neutral dark'][i],state.theme===i?'On':'']),'Apply');
    case 'Wi-Fi':
      if (v.network) {
        const joined = state.connected===v.network;
        actionKey(joined?'Disconnect':'Join demo');
        return center(joined?'check':'Wi-Fi',v.network,joined?'Connected · Demo':'Sample network<br>Demo password supplied');
      }
      return list(app,[['Wi-Fi','Wi-Fi',state.wifi?'Available networks':'Turn on to browse',state.wifi?'On':'Off'],
        ...(state.wifi?sample.map(n=>[n,'Wi-Fi',state.connected===n?'Connected · Demo':'Sample network',state.connected===n?'On':'']):[])],'Select','Demo');
    case 'Wikipedia':
      return list(app,[[app==='Browser'?'Search':'Search articles','Browser','Sample library'],...pages.map(p=>[p[0],'Wikipedia','Saved page'])],'Open','Offline');
    case 'WhatsApp':
    case 'Messages': {
      if (app==='WhatsApp' && !state.linked) {
        actionKey('Try demo');
        return center('WhatsApp','Link phone','Preview with sample chats.<br>No account required.');
      }
      const chats = state.threads[app];
      if (v.person!==undefined) {
        actionKey('Reply','Demo');
        return intro(names[v.person],app==='Messages'?'SMS':'Chat') + '<div class="conversation">'+
          chats[v.person].slice(-3).map((text,i,arr)=>`<div class="bubble ${i===0 && arr.length===chats[v.person].length?'':'mine'}">${escapeText(text)}</div>`).join('')+'</div>';
      }
      return list(app,names.map((n,i)=>[n,'Messages',escapeText(chats[i].at(-1))]),'Read','Demo');
    }
    case 'Contacts':
      return v.person === undefined ? list(app,names.map(n=>[n,'Contacts']),'Open') :
        list(names[v.person],[['Call','Phone'],['Message','Messages']],'Select','Demo');
    case 'Phone':
      actionKey(state.digits?'Call':'Recents');
      return center('Phone',state.digits || 'Dial number','Sample call');
    case 'Recents':
      return list(app,state.calls.map(([who,kind])=>[who,'Phone',kind]),'Call','Demo');
    case 'Uber':
      if (v.to) {
        actionKey('Done');
        return center('Uber',v.to,'From Central Station<br>Preview only · No booking');
      }
      return list('Where to?',['Library','City Park','Museum'].map(n=>[n,'Uber','From Central Station']),'Preview','Demo');
    case 'Camera':
      actionKey(v.photo?'Retake':'Capture');
      return intro(v.photo?'Preview':'Camera','Demo')+'<div class="photo"></div><div class="mini inset">Sample image · Unsaved</div>';
    case 'Stopwatch':
      actionKey(state.started!==null?'Pause':state.elapsed?'Resume':'Start');
      return center('Stopwatch',`<span class="meter">${clock(elapsed())}</span>`,'');
    case 'Device info':
      actionKey('');
      return intro('Device info') + [['OpenFlip','Prototype'],['Hardware','TA-1168'],['Display','240 x 320'],['Cover','240 x 240'],['CPU','ARMv7'],['RAM','512 MB'],['Theme',themes[state.theme].name]].map(([a,b])=>`<div class="row"><div class="label">${a}</div><span class="tag">${b}</span></div>`).join('');
  }
}
let wallpaper, interval;
const motion = matchMedia('(prefers-reduced-motion: reduce)');
function paint() {
  clearInterval(interval);
  const canvas = $('#screen canvas');
  canvas.height = state.closed?240:320;
  if (document.hidden || state.call || (!state.closed && view().name!=='Home') || !themes[state.theme].rain) return;
  const context = canvas.getContext('2d');
  let tick = 0;
  wallpaper = new PhoneRain(30,26);
  wallpaper.start(tick);
  const draw = () => {
    wallpaper.move(tick);
    wallpaper.drawHome(context,now(),state.closed);
    tick+=FullRain.frameMs;
  };
  draw();
  if (!motion.matches) interval=setInterval(draw,FullRain.frameMs);
}
function guide(name) {
  let [tip, shortcuts] = guides[name]||[];
  if (name==='First run' && !state.call) {
    [name,tip,shortcuts]=setupKeys[view().stage];
    if (view().symbol!==-1) shortcuts={'← ↑ ↓ →':'Move selection',Enter:'Insert symbol',Q:'Back'};
  } else if (!state.closed && state.call) {
    name = state.call.ringing?'Incoming call':'In call';
    tip = 'End the call to return to the previous screen. The interruption is simulated.';
    shortcuts = state.call.ringing ? {A:'Answer',Esc:'Decline'} : {Esc:'End call'};
  } else if (name==='QR scanner'&&view().qr) {
    const joined=view().qr==='joined';
    tip=joined?'The sample connection stays in this tab.':'Review the network name before joining. Back cancels the scan.';
    shortcuts=joined?{Enter:'Done',Q:'Back'}:{Enter:'Join',Q:'Back',E:'Rescan'};
  } else if (!state.closed && view().page!==undefined) {
    tip='Move focus with the D-pad. Scroll with number keys to keep the selected link. Esc pauses the sample page.';
    shortcuts = {'← ↑ ↓ →':'Move focus','2 8':'Scroll up / down','4 6':'Scroll left / right',Enter:'Open link',Q:'Back',E:'Search'};
  } else if (!state.closed && browserStart(view()) && view().edit) {
    shortcuts = {'↓':'Quick links',Enter:'Open',Backspace:'Delete',F1:'Back',F2:'Search'};
  } else if (!state.closed && view().edit) {
    tip = view().edit==='search'?'Search the local library for Moon, Earth or Sun.':'Type sample text or tap a number repeatedly. Press Right between letters on the same key. Hold a key for its digit.';
    shortcuts = {Enter:'Confirm',Backspace:'Delete',F1:'Back',F2:'Right softkey',Esc:'Home'};
  } else if (!state.closed && name==='Tools' && state.warm?.until>performance.now()) {
    tip = 'Select the same app within 15 seconds to resume the page where you left it.';
  }
  $('#name').textContent = name;
  $('#tip').textContent = tip;
  $('#guide').innerHTML = Object.entries(shortcuts).map(([key,action])=>`<div><span>${action}</span><span>${key.split(' ').map(k=>`<kbd>${k}</kbd>`).join(' ')}</span></div>`).join('');
}
function render() {
  const v = view();
  const name = state.closed ? 'Cover' : v.name;
  const theme = themes[state.theme];
  const screen = $('#screen');
  const setupActive=!!v.stage && !state.call && !state.closed;
  screen.classList.toggle('onboarding',setupActive || (name==='QR scanner'&&!state.call));
  screen.classList.toggle('landing-panel',setupActive && ['start','connected'].includes(v.stage));
  const web=!state.closed&&!state.call&&(browserStart(v)||v.page!==undefined||v.external);
  screen.classList.toggle('web-page',!!web);
  $('#sample').hidden=!(setupActive && ['password','failed'].includes(v.stage));
  $('#panel').hidden=!$('#sample').hidden;
  for (const k of ['ink','bg','accent','muted']) screen.style.setProperty('--'+k,theme[k]);
  screen.dataset.theme = theme.name;
  $('.bench').classList.toggle('closed',state.closed);
  $('#panel').textContent = state.closed?'Cover display':'Main display';
  $('#dimensions').textContent = state.closed?'240 × 240':'240 × 320';
  $('[data-key="flip"]').textContent = state.closed?'Open flip':'Close flip';
  $('#ring').disabled = !!state.call;
  $('.simulation [data-soft="q"]').disabled = state.closed || (!state.call && (v.name==='Home'||['start','connected'].includes(v.stage)));
  screen.setAttribute('aria-label',$('#panel').textContent);
  $('#status').innerHTML = $('h1 svg').outerHTML + (state.connected?icon('Wi-Fi'):'')+'<span>DEMO</span>'+icon('Battery');
  if (setupActive) $('#status').innerHTML='<span>DEMO</span>'+icon('Battery');
  if (web) $('#status').textContent=v.external||(v.page!==undefined?'en.wikipedia.org':'Browser');
  // Keep choices mounted so moving the focus never replays the entrance.
  if (setupActive && v.stage==='start' && $('.landing.first')) {
    document.querySelectorAll('.setup-choice').forEach((b,i)=>b.setAttribute('aria-pressed',i===v.i));
    if (document.activeElement.matches('.setup-choice')) $('.setup-choice[aria-pressed="true"]').focus();
  } else $('#body').innerHTML = renderBody(v);
  $('#jump').value = name;
  document.querySelectorAll('nav button').forEach(b=>{
    if (b.dataset.screen===name) b.setAttribute('aria-current','page');
    else b.removeAttribute('aria-current');
  });
  $('#themes').querySelectorAll('button').forEach((b,i)=>b.setAttribute('aria-pressed',i===state.theme));
  guide(name);
  syncScanner();
  paint();
  const field=$('.search-field');
  if (field) field.scrollLeft=field.scrollWidth;
  const article = $('.reader');
  if (article) {
    article.scrollTo({top:v.scroll || 0,left:v.pan||0,behavior:'instant'});
    const links = article.querySelectorAll('.link');
    if (links[v.link]) links[v.link].classList.add('active');
  }
  const selected = $('.selected,.focused,.setup-choice[aria-pressed="true"]');
  $('#announce').textContent = `${name}. ${selected?.innerText || $('#body').innerText || now()}. ${$('#soft').innerText}`;
}

function phoneCall(who,ringing=false) {
  state.call = {name:who,ringing};
}
function edit(what) {
  const v=view();
  const id = `${v.name}:${v.person}`;
  go(v.name,{edit:what,person:v.person,text:state.drafts[id]||'',id});
}
function type(key, direct) {
  const v = view();
  v.warning='';
  if (key === 'q' || (key==='backspace'&&!v.text)) return back();
  if (key === 'ok' || key === 'e') {
    const text = v.text.trim();
    if (!text) { v.warning='Enter sample text'; return; }
    delete state.drafts[v.id];
    back();
    if (v.edit==='search') {
      const results = pages.map((_,i)=>i).filter(i=>pages[i][0].toLowerCase().includes(text.toLowerCase()));
      go(v.name,{results});
    } else {
      state.threads[v.name][v.person].push(text);
    }
    return;
  }
  if (direct) {
    v.text+=direct;
    v.tap=null;
  } else if (/^\d$/.test(key)) {
    const letters = [' 0','.,!?1','abc2','def3','ghi4','jkl5','mno6','pqrs7','tuv8','wxyz9'][key];
    const repeat = v.tap?.key===key && performance.now()-v.tap.at<750;
    const i = repeat ? (v.tap.i+1)%letters.length : 0;
    if (repeat) v.text=v.text.slice(0,-1);
    v.text+=letters[i];
    v.tap={key,i,at:performance.now()};
  } else {
    v.tap=null;
    if (key==='backspace' || key==='#') v.text=v.text.slice(0,-1);
    if (key==='*') v.text+='.';
  }
  v.text=v.text.slice(0,48);
  state.drafts[v.id]=v.text;
}
function read(index) {
  go(view().name,{page:index,link:-1,scroll:0});
}
function navigatePage(key) {
  const v=view(), article=$('.reader');
  const links=[...article.querySelectorAll('.link')];
  if (/^[2468]$/.test(key)) {
    article.scrollBy({top:key==='2'?-112:key==='8'?112:0,left:key==='4'?-76:key==='6'?76:0});
    return true;
  }
  if (['left','right','up','down'].includes(key)) {
    const vertical=key==='up'||key==='down', sign=key==='up'||key==='left'?-1:1;
    const bounds=article.getBoundingClientRect();
    const origin=links[v.link]?.getBoundingClientRect();
    let best=Infinity, pick=-1;
    links.forEach((link,index)=>{
      const r=link.getBoundingClientRect();
      const dx=r.x+r.width/2-(origin?origin.x+origin.width/2:bounds.left);
      const dy=r.y+r.height/2-(origin?origin.y+origin.height/2:bounds.top);
      const forward=sign*(vertical?dy:dx);
      if (forward<1) return;
      const score=origin?forward+3*Math.abs(vertical?dx:dy):dy*8+dx;
      if (score<best) { best=score; pick=index; }
    });
    if (pick<0) return true;
    links[v.link]?.classList.remove('active');
    v.link=pick;
    const link=links[v.link];
    link.classList.add('active');
    const rect=link.getBoundingClientRect();
    if (rect.top<bounds.top||rect.bottom>bounds.bottom||rect.left<bounds.left||rect.right>bounds.right)
      link.scrollIntoView({block:'nearest',inline:'nearest',container:'nearest'});
    $('#announce').textContent='Link '+link.textContent;
    return true;
  }
  if (key==='ok' && links[v.link]) read(Number(links[v.link].dataset.page));
  if (key==='e') go('Browser');
  else if (key==='escape') {
    const name=v.name;
    const warm = {name, current:v, stack:state.stack, until:performance.now()+15000};
    openScreen('Tools');
    view().i=apps.indexOf(name);
    state.warm=warm;
  } else if (key==='q'||key==='backspace') back();
  return false;
}
function choose() {
  const v=view();
  const i=v.i;
  if (v.results) {
    if (v.results.length) read(v.results[i]);
    else { back(); if(v.name!=='Browser') edit('search'); }
    return;
  }
  switch (v.name) {
    case 'Home':go('Tools');break;
    case 'Tools':
      if (apps[i]===state.warm?.name && performance.now()<state.warm.until) {
        state.stack=state.warm.stack;
        state.current=state.warm.current;
      } else go(apps[i],{i:apps[i]==='Themes'?state.theme:0});
      state.warm=null;
      break;
    case 'Wi-Fi':
      if (v.network) {
        state.connected = state.connected===v.network ? null : v.network;
        back();
      } else if (!i) {
        state.wifi=!state.wifi;
        if (!state.wifi) state.connected=null;
      } else go(v.name,{network:sample[i-1]});
      break;
    case 'Themes':state.theme=i;openScreen('Home');break;
    case 'Wikipedia':if (i===0) edit('search');else read(i-1);break;
    case 'WhatsApp':
    case 'Messages':
      if (v.name==='WhatsApp'&&!state.linked) state.linked=true;
      else if (v.person===undefined) go(v.name,{person:i});
      else edit('reply');
      break;
    case 'Contacts':
      if (v.person===undefined) go(v.name,{person:i});
      else if (i===0) phoneCall(names[v.person]);
      else go('Messages',{person:v.person});
      break;
    case 'Phone':if (state.digits) phoneCall(state.digits);else go('Recents');break;
    case 'Recents':phoneCall(state.calls[i][0]);break;
    case 'Stopwatch':
      state.elapsed=elapsed();
      state.started=state.started===null?Date.now():null;
      break;
    case 'Uber':if (v.to) back();else go(v.name,{to:['Library','City Park','Museum'][i]});break;
    case 'Camera':v.photo=!v.photo;break;
  }
}
function press(key,direct) {
  const v=view(), call=state.call;
  if ($('.reader')) { v.scroll=$('.reader').scrollTop; v.pan=$('.reader').scrollLeft; }
  if (key==='flip') { state.warm=null; state.closed=!state.closed; }
  else if (key==='i'&&!call) { state.warm=null; phoneCall(names[0],true); }
  else if (call) {
    if (key==='escape'||(!state.closed&&(['q','backspace'].includes(key)||key==='e'&&!call.ringing))) {
      state.calls.unshift([call.name,call.ringing?'Declined':'Ended']);
      state.call=null;
      state.digits='';
    } else if (!state.closed&&['ok','a','e'].includes(key)) call.ringing=false;
  } else if (state.closed) return;
  else if (v.page!==undefined) { if (navigatePage(key)) return; }
  else if (key==='escape') { state.digits=''; openScreen('Home'); }
  else if (v.stage) setupPress(key,direct);
  else if (v.name==='QR scanner') { if (!scannerPress(key)) return; }
  else if (browserStart(v)) searchPress(key,direct);
  else if (v.external&&key==='e') go('Browser');
  else if (v.edit) type(key,direct);
  else if (v.name==='Phone' && state.digits && key==='backspace') {
    state.digits=state.digits.slice(0,-1);
  } else if (v.name==='Home' && key==='q') {
    go('Tools');
  } else if (key==='q'||key==='backspace') {
    if (v.name==='Phone') state.digits='';
    back();
  } else if (key==='e'&&v.name==='Home') {
    go('Camera');
  } else if (v.name==='Wikipedia' && !v.results && key==='right') edit('search');
  else if (v.name==='Stopwatch'&&key==='#') { state.elapsed=0; state.started=null; }
  else if (['Phone','Home'].includes(v.name) && /^[\d*#]$/.test(key)) {
    if (v.name==='Home') go('Phone');
    state.digits=(state.digits+key).slice(0,14);
  } else if (key==='a') {
    if (v.name==='Phone'||v.name==='Recents') choose();
    else if (v.name==='Contacts'||v.person!==undefined) phoneCall(names[v.person??v.i]);
    else go('Recents');
  } else if (key==='ok'||key==='e') choose();
  else if (['up','down','left','right'].includes(key)) {
    if (v.name==='Home') {
      const name={up:'Themes',down:'Tools',left:'Messages',right:'Contacts'}[key];
      go(name,{i:name==='Themes'?state.theme:0});
    } else if (v.count) {
      const dir=key==='up'||key==='left'?-1:1;
      v.i=(v.i+v.count+dir)%v.count;
    }
  }
  render();
}
// Resolve a number key exactly once. Until release or the hold threshold,
// leave the pending multi-tap candidate alone.
let heldDigit, suppressClick;
function letterMode() {
  const v=view();
  return !state.closed&&!state.call&&(v.stage?
    (v.stage==='password'||v.stage==='manual')&&v.mode!==2&&v.symbol===-1:v.edit);
}
function beginDigit(key,source) {
  if (heldDigit) return;
  const button=$(`#digits [data-key="${key}"]`);
  const held=heldDigit={key,source,button,screen:view(),at:performance.now()};
  button.classList.add('held');
  held.timer=setTimeout(()=>{
    if (held===heldDigit && held.screen===view() && letterMode()) {
      held.inserted=true;
      press(key,key);
    }
  },500);
}
function releaseDigit(source,cancel=false) {
  const held=heldDigit;
  if (!held || held.source!==source) return;
  heldDigit=null;
  clearTimeout(held.timer);
  held.button.classList.remove('held');
  if (!cancel&&!held.inserted&&held.screen===view()&&letterMode()) {
    press(held.key,performance.now()-held.at>=500?held.key:null);
  }
}
document.addEventListener('pointerdown',event=>{
  if (!event.isPrimary || event.button!==0) return;
  suppressClick=null;
  const b=event.target.closest('#digits button');
  if (!b || !/^\d$/.test(b.dataset.key) || !letterMode()) return;
  b.setPointerCapture(event.pointerId);
  suppressClick=b;
  beginDigit(b.dataset.key,event.pointerId);
});
document.addEventListener('pointerup',event=>releaseDigit(event.pointerId));
document.addEventListener('pointercancel',event=>releaseDigit(event.pointerId,true));
window.addEventListener('blur',()=>releaseDigit(heldDigit?.source,true));
document.addEventListener('click',event=>{
  const b=event.target.closest('button');
  if (!b) return;
  if (event.detail && b===suppressClick) {
    suppressClick=null;
    b.blur();
    return;
  }
  const {key,screen,theme,soft,pick,symbol,address}=b.dataset;
  if (screen) selectRoute(screen);
  else if (address!==undefined) { view().i=Number(address); if (view().i) press('ok'); else render(); }
  else if (pick!==undefined) { view().i=Number(pick); press('ok'); }
  else if (symbol!==undefined) { view().symbol=Number(symbol); press('ok'); }
  else if (key||soft) press(key||soft);
  else if (theme!==undefined) {
    state.theme=Number(theme);
    if (view().name==='Themes') view().i=state.theme;
    render();
  } else if (b.id==='reset') { state=defaults();selectRoute(setupLink?'First run':'Home'); }
  if (!b.matches(':focus-visible')) b.blur();
});
$('#jump').addEventListener('change',event=>selectRoute(event.target.value));
document.addEventListener('keyup',event=>releaseDigit(event.code||event.key));
document.addEventListener('keydown',event=>{
  if (event.altKey||event.metaKey||event.ctrlKey||event.target.matches('select')) return;
  if (event.target.matches('button')&&['Enter',' '].includes(event.key)) return;
  if (/^\d$/.test(event.key)) {
    event.preventDefault();
    if (event.repeat) return;
    if (letterMode()) return beginDigit(event.key,event.code||event.key);
  }
  const direct = view().edit&&!state.closed&&!state.call&&/^[ -~]$/.test(event.key)
    && !(['address','ssid'].includes(view().edit)&&/^[#*]$/.test(event.key));
  const k=event.key.toLowerCase();
  const key=direct?'type':({enter:'ok',f1:'q',f2:'e',f:'flip',i:'i',arrowup:'up',arrowdown:'down',arrowleft:'left',arrowright:'right'}[k]||k);
  if (direct||['a','q','e','escape','backspace','ok','flip','i','up','down','left','right'].includes(key)||/^[0-9*#]$/.test(key)) {
    event.preventDefault();
    if (event.repeat && ['flip','i','ok','a','q','e','escape'].includes(key)) return;
    const b=document.querySelector(`[data-key="${key}"]`);
    b?.classList.add('held');
    setTimeout(()=>b?.classList.remove('held'),115);
    press(key,direct?event.key:null);
  }
});
motion.addEventListener('change',render);
document.addEventListener('visibilitychange',paint);
document.addEventListener('visibilitychange',syncScanner);
setInterval(()=>{
  if ($('.meter')) $('.meter').textContent=clock(elapsed());
  if ($('time')) $('time').textContent=now();
},500);
setup();
const initialName=location.hash.slice(1).replaceAll('%20',' ');
selectRoute(setupLink?'First run':screens.includes(initialName)?initialName:'Home');
