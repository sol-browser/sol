#include "site/boost_store.h"
#include "web_url.h"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <random>
#include <cstdio>

namespace red {
namespace {
bool ValidKey(const std::string& key);
}  // namespace
bool ValidBoostKey(const std::string& key) { return ValidKey(key); }
namespace {
bool ValidKey(const std::string& key) {
  if (key.empty() || key.size() > 253 || key.front() == '.' || key.back() == '.' || key.find("..") != std::string::npos) return false;
  const bool dotted = key.find('.') != std::string::npos;
  if (!dotted && key != "localhost") return false;
  bool letter = false;
  for (const char c : key) {
    if (std::isalpha(static_cast<unsigned char>(c))) letter = true;
    else if (!std::isdigit(static_cast<unsigned char>(c)) && c != '.' && c != '-') return false;
  }
  return letter;  // Rejects IPv4 literals such as 127.0.0.1.
}
// The editor's font grid, four rows of five (slots after Zen's Boosts editor): the font a slot is meant
// for first, then look-alikes other systems ship, a generic family last so the slot keeps its style.
constexpr const char* kFonts[kBoostFontCount] = {
  "",
  "system-ui",
  "'Helvetica Neue', 'Segoe UI', 'Noto Sans', 'Liberation Sans', sans-serif",
  "Avenir, Nunito, 'Century Gothic', 'URW Gothic', sans-serif",
  "Futura, Jost, 'Century Gothic', 'Trebuchet MS', sans-serif",
  "'DIN Alternate', Bahnschrift, 'Roboto Condensed', 'Arial Narrow', sans-serif",
  "'Arial Rounded MT Bold', 'Varela Round', Nunito, Verdana, sans-serif",
  "'PT Mono', Consolas, 'DejaVu Sans Mono', 'Liberation Mono', monospace",
  "Courier, 'Courier New', 'Liberation Mono', monospace",
  "'Times New Roman', 'Liberation Serif', Tinos, serif",
  "Charter, 'Bitstream Charter', 'Charis SIL', Georgia, serif",
  "Baskerville, 'Libre Baskerville', 'Book Antiqua', Georgia, serif",
  "'Hoefler Text', 'EB Garamond', Garamond, Cambria, serif",
  "Palatino, 'Palatino Linotype', 'Book Antiqua', P052, serif",
  "Chalkboard, 'Comic Neue', 'Comic Sans MS', 'Segoe Print', cursive",
  "SignPainter, 'Segoe Script', 'Brush Script MT', 'URW Chancery L', cursive",
  "'Snell Roundhand', 'Edwardian Script ITC', 'Monotype Corsiva', Z003, cursive",
  "Papyrus, 'Segoe Script', cursive",
  "'Apple Chancery', 'Monotype Corsiva', 'URW Chancery L', Z003, cursive",
  "Luminari, Algerian, 'Old English Text MT', Cinzel, fantasy",
  "Wingdings, Dingbats, Symbola, fantasy"};
}  // namespace

std::string BoostFontStack(int slot) { return slot > 0 && slot < kBoostFontCount ? kFonts[slot] : ""; }

const BoostEntry* BoostSite::Find(const std::string& id) const {
  for (const auto& entry : boosts) if (entry.id == id) return &entry;
  return nullptr;
}

bool BoostLook::Valid() const {
  auto in = [](int value, int low, int high) { return value >= low && value <= high; };
  return in(hue, 0, 359) && in(tint, 0, 100) && in(hue2, 0, 359) && in(tint2, 0, 100) && in(brightness, -50, 50) && in(contrast, -50, 50) && in(saturation, -50, 50) &&
         in(dark, 0, 1) && in(font, 0, kBoostFontCount - 1) && in(size, -30, 50) && in(caps, 0, 3);
}

bool ValidBoostSelector(const std::string& selector) {
  if (selector.empty() || selector.size() > kMaxBoostSelector || selector.find("/*") != std::string::npos) return false;
  for (const char c : selector)
    if (static_cast<unsigned char>(c) < 0x20 || c == '{' || c == '}' || c == ';' || c == '"' || c == '\'' || c == '<' || c == '@') return false;
  return true;
}

std::string CleanBoostLabel(const std::string& label) {
  std::string out;
  for (const char c : label) {
    if (static_cast<unsigned char>(c) < 0x20 || c == 0x7f || c == ' ') {
      if (!out.empty() && out.back() != ' ') out += ' ';
    } else out += c;
  }
  while (!out.empty() && out.back() == ' ') out.pop_back();
  if (out.size() > kMaxBoostLabel) {
    size_t cut = kMaxBoostLabel;
    while (cut > 0 && (static_cast<unsigned char>(out[cut]) & 0xC0) == 0x80) --cut;  // Not inside a UTF-8 sequence.
    out.resize(cut);
    while (!out.empty() && out.back() == ' ') out.pop_back();
  }
  return out;
}

std::string BoostCss(const Boost& boost) {
  const auto& l = boost.look;
  std::string css;
  const bool color = boost.color;
  // Dark mode and the tint are not CSS: the engine recolours text, backgrounds and borders as it paints
  // them and leaves photos and video alone (BoostStore::ColorsFor, windows/boosts.cpp).
  if (color && (l.brightness || l.contrast || l.saturation)) {
    css += "html{filter:";
    if (l.brightness) css += " brightness(" + std::to_string(100 + l.brightness) + "%)";
    if (l.contrast) css += " contrast(" + std::to_string(100 + l.contrast) + "%)";
    if (l.saturation) css += " saturate(" + std::to_string(100 + l.saturation) + "%)";
    css += " !important}\n";
  }
  if (color && l.tint2) {
    const auto accent = [&](int light, const char* alpha = "") {
      return "hsl(" + std::to_string(l.hue2) + " " + std::to_string(45 + l.tint2 / 2) + "% " + std::to_string(light) + "%" + alpha + ")";
    };
    css += "a,a *{color:" + accent(62) + " !important}\n::selection{background-color:" + accent(55, " / .45") + " !important}\n"
           ":root{accent-color:" + accent(60) + " !important;caret-color:" + accent(60) + " !important}\n";
  }
  if (l.font > 0 && l.font < kBoostFontCount)
    css += std::string("body :not(i):not(code):not(pre):not(kbd):not(samp):not([class*=icon i]):not([class*=fa-]):not([class*=material i]){font-family:") + kFonts[l.font] + " !important}\n";
  if (l.size) css += "html{zoom:" + std::to_string(100 + l.size) + "%}\n";
  if (l.caps) css += std::string("body *{text-transform:") + (l.caps == 1 ? "uppercase" : l.caps == 2 ? "lowercase" : "capitalize") + " !important}\n";
  // Each selector in its own rule: one that no longer parses drops only itself.
  for (const auto& zap : boost.zaps) css += zap + "{display:none !important}\n";
  if (!boost.focus.empty()) {
    // Everything that is not a kept part, inside one or holding one is hidden.
    std::string kept;
    for (const auto& part : boost.focus) kept += (kept.empty() ? "" : ",") + part;
    css += "body :not(:is(" + kept + ")):not(:is(" + kept + ") *):not(:has(:is(" + kept + ")))"
           ":not(script):not(style):not(red-boost-picker):not(red-boost-dust):not(red-boost-scatter){display:none !important}\n";
  }
  return css + boost.css;
}

std::string BoostPicker(const std::string& mode, const BoostPickerBar& bar) {
  // The page shares the DOM but not this world's globals or the binding; the overlay is a closed
  // shadow root built without innerHTML, so page CSP and Trusted Types do not apply to it.
  // Only the top frame picks: a frame is taken whole, through the element that holds it (frames stop
  // taking the pointer while picking), because a selector from inside a frame would be stored for
  // the page's host and never match there. The bar at the bottom follows Zen's zap bar.
  std::string picks;
  for (size_t i = 0; i < bar.picks.size(); ++i)
    picks += (i ? "," : "") + std::string("[") + JsString(bar.picks[i]) + "," + JsString(i < bar.labels.size() ? bar.labels[i] : "") + "]";
  const std::string data = "{add:" + JsString(bar.add) + ",remove:" + JsString(bar.remove) + ",done:" + JsString(bar.done) +
      ",unpick:" + JsString(bar.unpick) + ",picks:[" + picks + "]}";
  return "(()=>{const g=globalThis,M=" + JsString(mode) + ",B=" + data + R"JS(;if(g.__redPick)g.__redPick();
if(!M){g.__redPickAt=null;return}if(window!==top)return;
const send=o=>{try{redBoostPick(JSON.stringify(o))}catch(e){}};
const zap=M==='zap',code=M==='css',C=zap?'#f43f5e':code?'#a78bfa':'#60a5fa',P=code?[]:(B.picks||[]);
const host=document.createElement('red-boost-picker'),root=host.attachShadow({mode:'closed'});
const sheet=new CSSStyleSheet();sheet.replaceSync(`:host{all:initial}
.box,.peek{position:fixed;z-index:2147483646;pointer-events:none;box-sizing:border-box;border:2px solid ${C};background:${C}24;border-radius:5px;display:none;transition:left .07s,top .07s,width .07s,height .07s}
.peek{border-style:dashed;transition:none}
.tag{position:fixed;z-index:2147483646;pointer-events:none;display:none;max-width:min(360px,80vw);overflow:hidden;text-overflow:ellipsis;white-space:nowrap;font:600 11.5px/1.6 "Segoe UI",system-ui,sans-serif;color:#fff;background:${C};padding:1px 8px;border-radius:6px;box-shadow:0 4px 14px #0005}
.tag b{font-weight:400;opacity:.8;margin-left:6px}
.bar{position:fixed;left:0;right:0;bottom:0;z-index:2147483647;display:flex;align-items:center;gap:8px;box-sizing:border-box;min-height:50px;padding:10px 12px;font:600 13px/1.3 "Segoe UI",system-ui,sans-serif;color:#f4f4f5;background:#18181bf5;border-top:1px solid #ffffff1f;box-shadow:0 -10px 30px #0004;pointer-events:auto;user-select:none}
.bar.top{top:0;bottom:auto;border-top:0;border-bottom:1px solid #ffffff1f;box-shadow:0 10px 30px #0004}
.list{display:flex;flex:1;align-items:center;gap:6px;min-width:0;overflow-x:auto;white-space:nowrap;scrollbar-width:none}
button{all:unset;box-sizing:border-box;flex:none;height:30px;min-width:30px;padding:0 12px;border-radius:8px;text-align:center;line-height:30px;font-weight:700;cursor:pointer;color:#18181b;background:linear-gradient(0deg,#afafaf,#e5e5e5);transition:filter .1s,scale .35s cubic-bezier(.11,1.6,.63,1)}
button:hover{filter:brightness(.9)}button:active{filter:brightness(.8);scale:.95}
button:focus-visible{outline:2px solid ${C};outline-offset:1px}
.num{width:30px;padding:0}
.help{padding-left:6px;opacity:.8;overflow:hidden;text-overflow:ellipsis}
.bar.empty .help{flex:1;padding:0;text-align:center}
@media (prefers-reduced-motion:reduce){.box{transition:none}button{transition:none}}`);
root.adoptedStyleSheets=[sheet];
const box=document.createElement('div'),tag=document.createElement('div'),pk=document.createElement('div');
box.className='box';tag.className='tag';pk.className='peek';
// Zen's zap bar: the picks numbered (a number shows its element and takes it back), what to do, Done.
const bar=document.createElement('div'),list=document.createElement('div'),help=document.createElement('span'),done=document.createElement('button');
bar.className='bar';list.className='list';help.className='help';done.textContent=B.done||'Done';
let peeked=[];
const unpeek=()=>{peeked.forEach(e=>e.style.removeProperty('display'));peeked=[];pk.style.display='none'};
const peek=s=>{unpeek();let els=[];try{els=[...document.querySelectorAll(s)]}catch(x){}
if(zap)els.forEach(e=>{e.style.setProperty('display','revert','important');peeked.push(e)});
const e=els[0];if(!e)return;const r=e.getBoundingClientRect();
Object.assign(pk.style,{display:'block',left:r.left+'px',top:r.top+'px',width:r.width+'px',height:r.height+'px'})};
P.forEach(([s,l],i)=>{const b=document.createElement('button');b.className='num';b.textContent=String(i+1);
b.title=(B.unpick||'Remove')+(l?' \u00b7 '+l:'');b.setAttribute('aria-label',b.title);
b.onmouseenter=b.onfocus=()=>{b.textContent='\u00d7';peek(s)};b.onmouseleave=b.onblur=()=>{b.textContent=String(i+1);unpeek()};
b.onclick=()=>{unpeek();send({mode:M,selector:s,unpick:true})};list.append(b)});
help.textContent=P.length?(B.remove||''):(B.add||'');bar.classList.toggle('empty',!P.length);list.append(help);
done.onclick=()=>{unpeek();send({cancel:true});stop()};bar.append(list,done);
root.append(box,pk,tag,bar);(document.body||document.documentElement).append(host);
const mine=ev=>ev.composedPath&&ev.composedPath().includes(host);
const frames=new CSSStyleSheet();frames.replaceSync('iframe,frame,embed,object{pointer-events:none !important}');
document.adoptedStyleSheets=[...document.adoptedStyleSheets,frames];
// Selectors meant to find the same element on the next visit: names a framework generates
// (hashes, counters) and states that come and go (hover, open...) are left out.
const ident=/^-?[A-Za-z_][\w-]*$/;
const shaky=s=>!ident.test(s)||s.length>40||/\d{2,}/.test(s)||(s.length>=5&&/[a-z]\d|\d[a-z]/i.test(s))||
/^(css|sc|jsx|emotion|svelte|styled|tw|chakra|mui)-/i.test(s)||/__[\w-]{4,}$/.test(s)||
/^(is-|has-)?(active|hover|hovered|focus|focused|focus-visible|selected|open|opened|visible|show|shown|expanded|collapsed|current|checked|disabled|loading|loaded|animating|animated)$/i.test(s);
const ATTRS=['data-testid','data-test-id','data-test','data-qa','data-cy','data-component','role'];
const one=s=>{try{return document.querySelectorAll(s).length===1}catch(e){return false}};
const segment=n=>{let s=n.localName;
for(const a of ATTRS){const v=n.getAttribute(a);if(v&&v.length<=48&&!shaky(v)){s+='['+a+'='+v+']';break}}
const c=[...n.classList].filter(x=>!shaky(x)).slice(0,2);if(c.length)s+='.'+c.join('.');
const p=n.parentElement;if(p){let same=0;try{for(const x of p.children)if(x.matches(s))same++}catch(e){}
if(same>1)s+=':nth-of-type('+([...p.children].filter(x=>x.localName===n.localName).indexOf(n)+1)+')'}
return s};
const selector=e=>{const parts=[];for(let n=e;n&&n.nodeType===1;n=n.parentElement){
if(n.id&&!shaky(n.id)&&one('#'+n.id)){parts.unshift('#'+n.id);break}
if(n===document.body||n===document.documentElement){parts.unshift(n.localName);break}
parts.unshift(segment(n));if(parts.length>=12||one(parts.join(' > ')))break}
const s=parts.join(' > ');try{return s.length<=400&&[...document.querySelectorAll(s)].includes(e)?s:''}catch(x){return ''}};
const words=(s,n)=>{s=(s||'').replace(/\s+/g,' ').trim();return s.length>n?s.slice(0,n-1).trimEnd()+'\u2026':s};
// A name for the editor's list: the element's own label, else its heading, else its text.
const label=e=>{const h=e.matches('h1,h2,h3,h4,h5,h6')?null:e.querySelector('h1,h2,h3,h4,h5,h6,[role=heading]');
return words(e.getAttribute('aria-label')||e.getAttribute('title')||e.getAttribute('alt')||(h&&h.innerText)||(e.localName==='img'?'':e.innerText),60)};
const describe=e=>{const c=[...e.classList].filter(x=>!shaky(x))[0];return e.localName+(e.id&&!shaky(e.id)?'#'+e.id:c?'.'+c:'')};
const at=(x,y)=>{const e=document.elementFromPoint(x,y);return e&&e!==host&&e!==document.documentElement&&e!==document.body?e:null};
// |base| is under the pointer; |target| is it or a parent picked with the arrow keys (|trail| leads back down).
let base=null,target=null,trail=[],px=-1,py=-1;
const draw=()=>{
if(!target||!target.isConnected){box.style.display=tag.style.display='none';return}
const r=target.getBoundingClientRect();
Object.assign(box.style,{display:'block',left:r.left+'px',top:r.top+'px',width:r.width+'px',height:r.height+'px'});
tag.textContent=describe(target);const b=document.createElement('b');b.textContent=Math.round(r.width)+'\u00d7'+Math.round(r.height);tag.append(b);
tag.style.display='block';
tag.style.left=Math.max(4,Math.min(r.left,innerWidth-tag.offsetWidth-4))+'px';
tag.style.top=Math.max(4,r.top>=28?r.top-24:r.bottom+28<innerHeight?r.bottom+4:r.top+4)+'px'};
const hover=()=>{const e=px<0?null:at(px,py);if(e!==base){base=target=e;trail=[]}draw()};
const move=ev=>{if(mine(ev)){base=target=null;box.style.display=tag.style.display='none';return}px=ev.clientX;py=ev.clientY;g.__redPickAt=[px,py];hover()};
const scroll=()=>hover();
const wider=()=>{const p=target&&target.parentElement;if(p&&p!==document.body&&p!==document.documentElement){trail.push(target);target=p;draw()}};
const narrower=()=>{if(trail.length){target=trail.pop();draw()}};
const block=ev=>{if(ev.isTrusted&&!mine(ev)){ev.preventDefault();ev.stopImmediatePropagation()}};
const calm=matchMedia('(prefers-reduced-motion: reduce)').matches;
const clear=c=>c&&c!=='transparent'&&!/rgba\(.*,\s*0\)$/.test(c);
// Zap: the element blurs away while dust in its own colours flies off its area.
const dust=(e,r)=>{const cs=getComputedStyle(e);const colors=[cs.color,cs.backgroundColor,cs.borderTopColor].filter(clear);
if(colors.length<2)colors.push('#f43f5e','#fb923c','#fde68a');
// Its own host: the picker overlay is rebuilt when the saved Zap renews the loader.
const holder=document.createElement('red-boost-dust'),layer=holder.attachShadow({mode:'closed'});
(document.body||document.documentElement).append(holder);setTimeout(()=>holder.remove(),1400);
const n=Math.min(56,Math.max(18,Math.round(Math.sqrt(r.width*r.height)/5)));
for(let i=0;i<n;i++){const d=document.createElement('i'),z=2+Math.random()*5;
Object.assign(d.style,{position:'fixed',left:r.left+Math.random()*r.width+'px',top:r.top+Math.random()*r.height+'px',width:z+'px',height:z+'px',
borderRadius:Math.random()<.5?'50%':'1px',background:colors[i%colors.length],zIndex:'2147483647',pointerEvents:'none'});
layer.append(d);const a=Math.random()*Math.PI*2,v=24+Math.random()*96;
d.animate([{transform:'translate(0,0) rotate(0) scale(1)',opacity:1},
{transform:'translate('+Math.cos(a)*v+'px,'+(Math.sin(a)*v-30-Math.random()*40)+'px) rotate('+Math.random()*540+'deg) scale(.15)',opacity:0}],
{duration:520+Math.random()*420,delay:Math.random()*120,easing:'cubic-bezier(.15,.7,.3,1)',fill:'both'}).onfinish=()=>d.remove()}};
let busy=false,wait=0;
const choose=e=>{if(!e||busy)return;const s=selector(e);if(!s)return;const l=label(e);
if(!zap){send({mode:M,selector:s,label:l});if(code)stop();return}
busy=true;box.style.display=tag.style.display='none';bar.style.visibility='hidden';base=target=null;trail=[];
// Sol takes a picture of the element for its scatter, so the outline and the bar leave the screen first.
// The saved Zap rebuilds this picker and plays the scatter; without an answer the element blurs away here.
const r=e.getBoundingClientRect();
wait=setTimeout(()=>{bar.style.visibility='';busy=false;const gone=()=>e.style.setProperty('display','none','important');
if(calm||!e.animate){gone();return}
dust(e,e.getBoundingClientRect());
const an=e.animate([{opacity:1,filter:'blur(0)',transform:'scale(1)'},{opacity:0,filter:'blur(6px)',transform:'scale(.94)'}],
{duration:300,easing:'cubic-bezier(.4,0,1,1)',fill:'forwards'});
an.onfinish=()=>{gone();an.cancel()}},2500);
if(calm){send({mode:M,selector:s,label:l});return}
requestAnimationFrame(()=>requestAnimationFrame(()=>send({mode:M,selector:s,label:l,rect:[r.left,r.top,r.width,r.height],view:[innerWidth,innerHeight]})))};
const click=ev=>{if(!ev.isTrusted||mine(ev))return;block(ev);const e=at(ev.clientX,ev.clientY);choose(target&&e&&target.contains(e)?target:e)};
const key=ev=>{if(!ev.isTrusted||mine(ev))return;
if(ev.key==='Escape'){block(ev);send({cancel:true});stop()}
else if(ev.key==='ArrowUp'){block(ev);wider()}else if(ev.key==='ArrowDown'){block(ev);narrower()}
else if(ev.key==='Enter'&&target){block(ev);choose(target)}};
const types=['pointerdown','pointerup','mousedown','mouseup','auxclick','dblclick','contextmenu'];
const stop=()=>{clearTimeout(wait);unpeek();removeEventListener('pointermove',move,true);removeEventListener('click',click,true);removeEventListener('keydown',key,true);
removeEventListener('scroll',scroll,true);types.forEach(t=>removeEventListener(t,block,true));host.remove();
document.adoptedStyleSheets=document.adoptedStyleSheets.filter(s=>s!==frames);if(g.__redPick===stop)g.__redPick=null};
addEventListener('pointermove',move,true);addEventListener('click',click,true);addEventListener('keydown',key,true);
addEventListener('scroll',scroll,{capture:true,passive:true});types.forEach(t=>addEventListener(t,block,true));g.__redPick=stop;
// Rebuilt after each save: the element under the pointer is outlined again at once.
if(g.__redPickAt){px=g.__redPickAt[0];py=g.__redPickAt[1];hover()}})())JS";
}

bool BoostScatterCrop(const double box[4], double width, double height, double crop[4]) {
  for (int i = 0; i < 4; ++i) if (!std::isfinite(box[i]) || std::abs(box[i]) > 1e6) return false;
  if (!std::isfinite(width) || !std::isfinite(height) || width < 1 || height < 1 || width > 20000 || height > 20000) return false;
  const double left = std::max(0.0, box[0]), top = std::max(0.0, box[1]);
  const double right = std::min(width, box[0] + box[2]), bottom = std::min(height, box[1] + box[3]);
  if (right - left < 4 || bottom - top < 4) return false;
  crop[0] = left; crop[1] = top; crop[2] = right - left; crop[3] = bottom - top;
  return true;
}

std::string BoostInverseFilter(const BoostLook& l) {
  // BoostCss applies brightness, contrast, saturate in that order; each has an exact inverse (the
  // reciprocal), applied in the reverse order. Dark mode is painted by Chromium, not filtered: the
  // picture already shows it and nothing has to be undone.
  std::string filter;
  const auto reciprocal = [](int change) { char text[32]; std::snprintf(text, sizeof text, "%.4f", 100.0 / (100 + change)); return std::string(text); };
  if (l.saturation) filter += " saturate(" + reciprocal(l.saturation) + ")";
  if (l.contrast) filter += " contrast(" + reciprocal(l.contrast) + ")";
  if (l.brightness) filter += " brightness(" + reciprocal(l.brightness) + ")";
  return filter.empty() ? filter : filter.substr(1);
}

std::string BoostScatterScript(const BoostScatter& scatter) {
  if (scatter.image.empty() || scatter.image.size() > kMaxBoostScatterImage || !scatter.image.starts_with("data:image/png;base64,")) return "";
  const auto number = [](double value) {
    char text[32]; std::snprintf(text, sizeof text, "%.2f", std::isfinite(value) ? value : 0.0); return std::string(text);
  };
  const auto list = [&](const double v[4]) { return "[" + number(v[0]) + "," + number(v[1]) + "," + number(v[2]) + "," + number(v[3]) + "]"; };
  const std::string data = "{u:" + JsString(scatter.url) + ",s:" + std::to_string(scatter.stamp) + ",q:" + JsString(scatter.selector) +
      ",i:" + JsString(scatter.image) + ",r:" + list(scatter.box) + ",c:" + list(scatter.crop) + ",f:" + JsString(scatter.filter) +
      ",z:" + number(scatter.zoom > 0.1 && scatter.zoom < 10 ? scatter.zoom : 1) + ",d:" + (scatter.dark ? "1" : "0") + "}";
  // Motion after the "scatter" look of public particle-removal demos: cells of the picture fly out
  // (+-125 px across, 105 up to 36 down), released left to right over 90 ms with 22% randomness, an
  // ease-out over ~1.1 s, a slight wave, shrinking to 40% and fading from 12% of their life.
  return "(()=>{const E=" + data + R"JS(;const g=globalThis;
if(window!==top||location.href!==E.u||Math.abs(Date.now()-E.s)>5000||g.__redScatter===E.s)return;g.__redScatter=E.s;
if(matchMedia('(prefers-reduced-motion: reduce)').matches)return;
let el=null;try{el=document.querySelector(E.q)}catch(x){}
if(!el||!el.isConnected)return;
const cs=getComputedStyle(el),disp=cs.display;if(disp==='none')return;
// The element stays on screen (over the Zap's CSS) until the first frame of particles covers it.
const before=[el.style.getPropertyValue('display'),el.style.getPropertyPriority('display')];
el.style.setProperty('display',disp,'important');
let released=false;
const release=()=>{if(released)return;released=true;el.style.removeProperty('display');if(before[0])el.style.setProperty('display',before[0],before[1])};
const safety=setTimeout(release,700);
const host=document.createElement('red-boost-scatter'),root=host.attachShadow({mode:'closed'});
const hs=host.style;hs.setProperty('position','fixed','important');hs.setProperty('inset','0','important');hs.setProperty('pointer-events','none','important');
hs.setProperty('z-index','2147483647','important');hs.setProperty('display','block','important');
// The captured pixels already carry the Boost's page filter and size: undo both for the overlay.
const F=((E.f||'')+(g.__redBoost&&g.__redBoost.on?' hue-rotate(180deg) invert(1)':'')).trim();if(F)hs.setProperty('filter',F,'important');if(E.z!==1)hs.setProperty('zoom',String(1/E.z),'important');
const end=()=>{clearTimeout(safety);release();host.remove()};
const img=new Image();img.src=E.i;
img.decode().then(()=>{try{start()}catch(x){end()}},end);
const start=()=>{
const n=el.getBoundingClientRect(),dpr=devicePixelRatio||1;
const ox=n.left+E.c[0]-E.r[0],oy=n.top+E.c[1]-E.r[1],w=E.c[2],h=E.c[3];
// The place the element held: kept for a moment, then closed, so the page does not jump at once.
let gap=null;
if(cs.position!=='absolute'&&cs.position!=='fixed'){
const p=el.parentElement,pc=p?getComputedStyle(p):null;
const row=disp.startsWith('inline')||(pc&&/flex/.test(pc.display)&&pc.flexDirection.startsWith('row'));
gap=document.createElement('red-boost-gap');const st=gap.style,imp=(k,v)=>st.setProperty(k,v,'important');
imp('display',disp.startsWith('inline')?'inline-block':'block');imp('box-sizing','border-box');imp('padding','0');imp('border','0');
imp('visibility','hidden');imp('pointer-events','none');imp('flex',cs.flex);imp('align-self',cs.alignSelf);imp('grid-area',cs.gridArea);
imp('float',cs.float);imp('vertical-align',cs.verticalAlign);imp('min-width','0');imp('min-height','0');
st.width=n.width+'px';st.height=n.height+'px';st.margin=cs.margin;gap.__row=row}
const holder=document.createElement('canvas');
holder.width=Math.max(1,Math.round(innerWidth*dpr));holder.height=Math.max(1,Math.round(innerHeight*dpr));
holder.style.cssText='position:absolute;left:0;top:0;width:100%;height:100%';
root.append(holder);(document.body||document.documentElement).append(host);
const collapse=()=>{if(!gap)return;const a=gap.__row?{width:'0px',marginLeft:'0px',marginRight:'0px'}:{height:'0px',marginTop:'0px',marginBottom:'0px'};
const from=gap.__row?{width:gap.style.width,marginLeft:cs.marginLeft,marginRight:cs.marginRight}:{height:gap.style.height,marginTop:cs.marginTop,marginBottom:cs.marginBottom};
const an=gap.animate([from,a],{duration:420,delay:180,easing:'cubic-bezier(.4,0,.2,1)',fill:'forwards'});an.onfinish=()=>gap.remove()};
const gl=holder.getContext('webgl2',{alpha:true,premultipliedAlpha:true,antialias:false,depth:false,stencil:false});
const swap=()=>{clearTimeout(safety);if(gap)el.before(gap);release();collapse()};
if(!gl){
// No WebGL: the picture blurs away in place.
const pic=document.createElement('img');pic.src=E.i;pic.style.cssText='position:absolute;left:'+ox+'px;top:'+oy+'px;width:'+w+'px;height:'+h+'px';
holder.remove();root.append(pic);swap();
pic.animate([{opacity:1,filter:'blur(0)'},{opacity:0,filter:'blur(8px)',transform:'scale(1.04)'}],{duration:450,easing:'ease-in',fill:'forwards'}).onfinish=()=>host.remove();return}
// Cells of the picture; those of the colour behind the element stay put (they are the page, not the element).
const K=Math.max(2,Math.ceil(Math.sqrt(w*h/26000))),cols=Math.ceil(w/K),rows=Math.ceil(h/K);
const small=document.createElement('canvas');small.width=cols;small.height=rows;
const sx=small.getContext('2d',{willReadFrequently:true});sx.drawImage(img,0,0,cols,rows);
const px=sx.getImageData(0,0,cols,rows).data;
const rgb=c=>{const m=(c||'').match(/[\d.]+/g);return m&&(m.length<4||+m[3]>.5)?m.slice(0,3).map(Number):null};
const own=!!rgb(cs.backgroundColor);
let bg=null;for(let p=el.parentElement;p&&!bg;p=p.parentElement)bg=rgb(getComputedStyle(p).backgroundColor);
bg=bg||[255,255,255];if(E.d)bg=bg.map(v=>255-v);
const data=[];
for(let y=0;y<rows;y++)for(let x=0;x<cols;x++){const i=(y*cols+x)*4;
if(px[i+3]<8)continue;
if(!own&&Math.abs(px[i]-bg[0])+Math.abs(px[i+1]-bg[1])+Math.abs(px[i+2]-bg[2])<20)continue;
data.push(x*K,y*K,Math.random(),Math.random(),Math.random(),Math.random())}
if(!data.length){swap();end();return}
const sh=(t,s)=>{const o=gl.createShader(t);gl.shaderSource(o,s);gl.compileShader(o);return o};
const prog=gl.createProgram();
gl.attachShader(prog,sh(gl.VERTEX_SHADER,`#version 300 es
in vec2 aCell;in vec4 aRnd;uniform vec2 uView,uOrigin,uImg;uniform float uK,uT,uDpr;
out vec2 vUv;out float vA;
void main(){
float delay=mix(aCell.x/uImg.x,aRnd.x,.22)*90.;
float life=1100.*(.75+.5*aRnd.y);
float p=clamp((uT-delay)/life,0.,1.);
float e=1.-pow(1.-p,3.);
vec2 d=vec2(mix(-125.,125.,aRnd.z)+(aRnd.w-.5)*42.,mix(-105.,36.,fract(aRnd.z*7.13+aRnd.w*3.71)));
float wave=8.*sin(6.2831*(p+aRnd.y))*p;
vec2 pos=uOrigin+aCell+vec2(uK*.5)+d*e+vec2(0.,wave);
gl_PointSize=p>0.?uK*mix(1.,.4,p)*uDpr:uK*uDpr+1.;
vec2 c=pos/uView*2.-1.;gl_Position=vec4(c.x,-c.y,0.,1.);
vUv=aCell/uImg;vA=p<.12?1.:1.-smoothstep(.12,1.,p);}`));
gl.attachShader(prog,sh(gl.FRAGMENT_SHADER,`#version 300 es
precision mediump float;in vec2 vUv;in float vA;uniform sampler2D uTex;uniform vec2 uCellUv;out vec4 o;
void main(){o=texture(uTex,vUv+gl_PointCoord*uCellUv)*vA;}`));
gl.linkProgram(prog);
if(!gl.getProgramParameter(prog,gl.LINK_STATUS)){swap();end();return}
gl.useProgram(prog);
const buf=gl.createBuffer();gl.bindBuffer(gl.ARRAY_BUFFER,buf);gl.bufferData(gl.ARRAY_BUFFER,new Float32Array(data),gl.STATIC_DRAW);
const at=(name,size,offset)=>{const l=gl.getAttribLocation(prog,name);gl.enableVertexAttribArray(l);gl.vertexAttribPointer(l,size,gl.FLOAT,false,24,offset)};
at('aCell',2,0);at('aRnd',4,8);
const tex=gl.createTexture();gl.bindTexture(gl.TEXTURE_2D,tex);gl.pixelStorei(gl.UNPACK_PREMULTIPLY_ALPHA_WEBGL,true);
gl.texImage2D(gl.TEXTURE_2D,0,gl.RGBA,gl.RGBA,gl.UNSIGNED_BYTE,img);
gl.texParameteri(gl.TEXTURE_2D,gl.TEXTURE_MIN_FILTER,gl.LINEAR);gl.texParameteri(gl.TEXTURE_2D,gl.TEXTURE_MAG_FILTER,gl.LINEAR);
gl.texParameteri(gl.TEXTURE_2D,gl.TEXTURE_WRAP_S,gl.CLAMP_TO_EDGE);gl.texParameteri(gl.TEXTURE_2D,gl.TEXTURE_WRAP_T,gl.CLAMP_TO_EDGE);
const u=name=>gl.getUniformLocation(prog,name);
gl.uniform2f(u('uView'),innerWidth,innerHeight);gl.uniform2f(u('uOrigin'),ox,oy);gl.uniform2f(u('uImg'),w,h);
gl.uniform1f(u('uK'),K);gl.uniform1f(u('uDpr'),dpr);gl.uniform2f(u('uCellUv'),K/w,K/h);gl.uniform1i(u('uTex'),0);
gl.enable(gl.BLEND);gl.blendFunc(gl.ONE,gl.ONE_MINUS_SRC_ALPHA);gl.viewport(0,0,holder.width,holder.height);
const count=data.length/6,T=u('uT');let t0=0;
const frame=now=>{if(!host.isConnected)return;if(!t0)t0=now;const t=now-t0;
gl.clearColor(0,0,0,0);gl.clear(gl.COLOR_BUFFER_BIT);gl.uniform1f(T,t);gl.drawArrays(gl.POINTS,0,count);
if(t===0)swap();
if(t<1560)requestAnimationFrame(frame);else{const lose=gl.getExtension('WEBGL_lose_context');end();if(lose)lose.loseContext()}};
requestAnimationFrame(frame)}})())JS";
}

std::string BoostKeyFromOrigin(const std::string& origin) {
  const size_t start = WebSchemeLength(origin);
  if (!start) return "";
  auto end = origin.find_first_of("/:?#", start);
  std::string host = origin.substr(start, end == std::string::npos ? std::string::npos : end - start);
  std::transform(host.begin(), host.end(), host.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  if (host.starts_with("www.")) host.erase(0, 4);
  return ValidKey(host) ? host : "";
}

std::string JsString(const std::string& text) {
  static constexpr char kHex[] = "0123456789abcdef";
  std::string out = "\"";
  for (size_t i = 0; i < text.size(); ++i) {
    const unsigned char c = static_cast<unsigned char>(text[i]);
    if (c == '"' || c == '\\') { out += '\\'; out += static_cast<char>(c); }
    else if (c == '\n') out += "\\n";
    else if (c == '\r') out += "\\r";
    else if (c == '\t') out += "\\t";
    else if (c < 0x20 || c == '<' || c == '>' || c == '&') { out += "\\u00"; out += kHex[c >> 4]; out += kHex[c & 15]; }
    else if (c == 0xE2 && i + 2 < text.size() && static_cast<unsigned char>(text[i + 1]) == 0x80 &&
             (static_cast<unsigned char>(text[i + 2]) == 0xA8 || static_cast<unsigned char>(text[i + 2]) == 0xA9)) {
      out += text[i + 2] == static_cast<char>(0xA8) ? "\\u2028" : "\\u2029"; i += 2;  // Line separators end JS strings.
    } else out += static_cast<char>(c);
  }
  return out + "\"";
}

std::string CleanBoostName(const std::string& name) {
  auto clean = CleanBoostLabel(name);
  if (clean.size() > kMaxBoostName) {
    size_t cut = kMaxBoostName;
    while (cut > 0 && (static_cast<unsigned char>(clean[cut]) & 0xC0) == 0x80) --cut;
    clean.resize(cut);
    while (!clean.empty() && clean.back() == ' ') clean.pop_back();
  }
  return clean.empty() ? kDefaultBoostName : clean;
}

std::string SanitizeImportedCss(const std::string& css) {
  std::string out;
  for (const char c : css) if (c != '\\' && c != '\0') out += c;  // u\72l() spells url() to the CSS parser.
  // Case-insensitive search for each resource-loading function or at-rule; each is neutralised in place.
  const auto lower = [](std::string text) {
    std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return text;
  };
  for (const char* word : {"@import", "url(", "src(", "image-set(", "image(", "-webkit-image-set(", "cross-fade(", "element("}) {
    for (size_t at = lower(out).find(word); at != std::string::npos; at = lower(out).find(word, at + 1)) {
      if (word[0] == '@') {
        const auto end = out.find_first_of(";{", at);
        out.replace(at, (end == std::string::npos ? out.size() : end + (out[end] == ';' ? 1 : 0)) - at, " ");
      } else {
        const auto close = out.find(')', at);
        out.replace(at, (close == std::string::npos ? out.size() : close + 1) - at, "none");
      }
    }
  }
  return out;
}

const BoostSite* BoostStore::Site(const std::string& key) const {
  const auto at = sites_.find(key);
  return at == sites_.end() ? nullptr : &at->second;
}

const BoostEntry* BoostStore::Find(const std::string& key, const std::string& id) const {
  const auto* site = Site(key);
  return site ? site->Find(id) : nullptr;
}

BoostColors BoostStore::ColorsFor(const std::string& host) const {
  BoostColors colors;
  size_t closest = 0;
  if (host.empty()) return colors;
  for (const auto& [key, site] : sites_) {
    if (host != key && !(host.size() > key.size() && host.ends_with("." + key))) continue;
    const auto* active = site.Active();
    if (!active || !active->boost.color) continue;
    const auto& look = active->boost.look;
    if (look.dark) colors.dark = true;
    if (!look.tint || key.size() <= closest) continue;
    closest = key.size();
    // hsl(hue 75% 50%), the pad's colour: channels between 12.5% and 87.5%.
    const auto channel = [&](double turn) {
      const double k = std::fmod(turn + look.hue / 30.0, 12.0);
      return static_cast<int>(std::lround(255 * (0.5 - 0.375 * std::max(-1.0, std::min({k - 3.0, 9.0 - k, 1.0})))));
    };
    colors.accent = channel(0) << 16 | channel(8) << 8 | channel(4);
    colors.strength = look.tint * 0.0075;  // Zen's default strength at the pad's edge; at 1 text sinks into the page.
  }
  return colors;
}

size_t BoostStore::Count() const {
  size_t count = 0;
  for (const auto& [key, site] : sites_) count += site.boosts.size();
  return count;
}

std::string BoostStore::NewId() const {
  static constexpr char kHex[] = "0123456789abcdef";
  for (;;) {
    std::random_device random;
    std::string id;
    for (int i = 0; i < 16; ++i) id += kHex[random() & 15];
    bool used = false;
    for (const auto& [key, site] : sites_) used = used || site.Find(id);
    if (!used) return id;
  }
}

int BoostStore::Put(const std::string& key, BoostEntry entry, bool activate, std::string& error) {
  auto& boost = entry.boost;
  if (!ValidKey(key)) { error = "Boosts work on websites with a regular address"; return 400; }
  if (entry.id.size() != 16 || entry.id.find_first_not_of("0123456789abcdef") != std::string::npos) { error = "Invalid Boost"; return 400; }
  if (boost.css.size() > kMaxBoostCss) { error = "This Boost is too long"; return 413; }
  if (boost.css.find('\0') != std::string::npos) { error = "Unsupported character in the Boost"; return 400; }
  if (!boost.look.Valid()) { error = "Unsupported Boost settings"; return 400; }
  if (boost.zaps.size() > kMaxBoostZaps || boost.focus.size() > kMaxBoostZaps) { error = "Too many picked elements"; return 413; }
  for (const auto& zap : boost.zaps) if (!ValidBoostSelector(zap)) { error = "Unsupported element selector"; return 400; }
  for (const auto& part : boost.focus) if (!ValidBoostSelector(part)) { error = "Unsupported element selector"; return 400; }
  // Labels only describe the picks: one per pick, cleaned; a missing one is empty.
  boost.zap_labels.resize(boost.zaps.size());
  for (auto& label : boost.zap_labels) label = CleanBoostLabel(label);
  boost.focus_labels.resize(boost.focus.size());
  for (auto& label : boost.focus_labels) label = CleanBoostLabel(label);
  entry.name = CleanBoostName(entry.name);
  if (boost.Empty()) { Remove(key, entry.id); return 0; }
  auto& site = sites_[key];
  bool replaced = false;
  for (auto& existing : site.boosts) if (existing.id == entry.id) { existing = entry; replaced = true; }
  if (!replaced) {
    if (site.boosts.size() >= kMaxSiteBoosts || Count() >= kMaxBoosts) {
      if (site.boosts.empty()) sites_.erase(key);
      error = "Too many Boosts"; return 409;
    }
    site.boosts.push_back(entry);
  }
  if (activate) site.active = entry.id;
  return 0;
}

void BoostStore::Remove(const std::string& key, const std::string& id) {
  const auto at = sites_.find(key);
  if (at == sites_.end()) return;
  auto& site = at->second;
  std::erase_if(site.boosts, [&](const BoostEntry& entry) { return entry.id == id; });
  if (site.active == id) site.active.clear();
  if (site.boosts.empty()) sites_.erase(at);
}

void BoostStore::SetActive(const std::string& key, const std::string& id) {
  const auto at = sites_.find(key);
  if (at != sites_.end()) at->second.active = at->second.Find(id) ? id : "";
}

void BoostStore::ToggleActive(const std::string& key, const std::string& id) {
  const auto* site = Site(key);
  if (site) SetActive(key, site->active == id ? "" : id);
}

std::string BoostInvertCss(const Boost& boost) {
  const auto& l = boost.look;
  if (!boost.color || !l.dark) return "";
  // The page's colours turned over (hues kept), with the Boost's other filters; photos and video turned
  // back. Used only on a page that is dark already (Loader), where Chromium's Auto Dark Mode does nothing.
  std::string css = "html{filter:invert(1) hue-rotate(180deg)";
  if (l.brightness) css += " brightness(" + std::to_string(100 + l.brightness) + "%)";
  if (l.contrast) css += " contrast(" + std::to_string(100 + l.contrast) + "%)";
  if (l.saturation) css += " saturate(" + std::to_string(100 + l.saturation) + "%)";
  return css + " !important}\nimg,video,picture,canvas,iframe,embed,object,svg image,[style*=\"background-image\"]{filter:invert(1) hue-rotate(180deg) !important}\n";
}

std::string BoostStore::Loader() const {
  std::string rules;
  for (const auto& [key, site] : sites_) {
    const auto* active = site.Active();
    const auto css = active ? BoostCss(active->boost) : std::string();
    const auto invert = active ? BoostInvertCss(active->boost) : std::string();
    if (css.empty() && invert.empty()) continue;
    if (!rules.empty()) rules += ',';
    rules += '[' + JsString(key) + ',' + JsString(css) + ',' + JsString(invert) + ']';
  }
  return "(()=>{const R=[" + rules + R"JS(];const k='__redBoost',g=globalThis,d=document;
const http=/^https?:$/.test(location.protocol),h=location.hostname.toLowerCase().replace(/^www\./,'');
const M=http?R.filter(r=>h===r[0]||h.endsWith('.'+r[0])):[];
const css=M.map(r=>r[1]).filter(Boolean).join('\n'),inv=M.map(r=>r[2]).filter(Boolean).join('\n');
const take=s=>{if(s)d.adoptedStyleSheets=d.adoptedStyleSheets.filter(x=>x!==s)};
const put=t=>{const s=new CSSStyleSheet();s.replaceSync(t);d.adoptedStyleSheets=[...d.adoptedStyleSheets,s];return s};
const o=g[k]||{};g[k]=o;
// A renewal with the same CSS leaves the live sheet alone: swapping it would restyle the whole page.
if(!(o.css===css&&o.sheet&&d.adoptedStyleSheets.includes(o.sheet))){take(o.sheet);o.sheet=css?put(css):null;o.css=css}
// The engine's dark mode only darkens light pages. A page that is dark already
// is turned light here instead (Zen's invert), judged by its own colours: the page's background, else
// the one behind its centre, else its colour scheme.
if(o.inv!==inv){take(o.invSheet);o.invSheet=null;o.on=false;o.inv=inv}
const lum=c=>{const m=(c||'').match(/[\d.]+/g);if(!m||(m.length>3&&+m[3]<.5))return -1;
const f=v=>{v/=255;return v<=.04045?v/12.92:((v+.055)/1.055)**2.4};return .2126*f(+m[0])+.7152*f(+m[1])+.0722*f(+m[2])};
const dark=()=>{for(const e of [d.body,d.documentElement]){if(!e)continue;const l=lum(getComputedStyle(e).backgroundColor);if(l>=0)return l<.2}
for(let e=d.body&&d.elementFromPoint(innerWidth/2,innerHeight/2);e;e=e.parentElement){const l=lum(getComputedStyle(e).backgroundColor);if(l>=0)return l<.2}
const s=d.documentElement?getComputedStyle(d.documentElement).colorScheme||'':'';
return /dark/.test(s)&&(!/light/.test(s)||matchMedia('(prefers-color-scheme: dark)').matches)};
o.check=()=>{if(o.engine)return;const on=!!o.inv&&dark();if(on!==!!o.on){o.on=on;take(o.invSheet);o.invSheet=on?put(o.inv):null}};
o.check();
// The page's own styles arrive while it loads: judged again then.
if(inv&&!o.watch){o.watch=1;const again=()=>g[k].check();d.addEventListener('DOMContentLoaded',again);addEventListener('load',again);setTimeout(again,1500)}})())JS";
}
}  // namespace red
