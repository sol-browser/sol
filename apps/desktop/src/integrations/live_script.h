#pragma once
#include <string_view>
namespace red {
// Undocumented website markup: fail visibly when not recognized. Only fixed
// DOM reads and user-initiated clicks; no message bodies or page bindings.
inline constexpr std::string_view kLiveReadScript = R"JS(
const empty=status=>({status,items:[],composeAvailable:false});
const reject=status=>expected.action?false:empty(status);
if(location.href!==expected.source)return reject('stale');
const visible=e=>!!e&&e.getClientRects().length>0&&getComputedStyle(e).visibility!=='hidden';
const clean=s=>String(s||'').replace(/\s+/gu,' ').trim().slice(0,400);
const text=e=>clean(e?.textContent);
const click=e=>{if(!e||e.disabled||e.getAttribute('aria-disabled')==='true')return false;e.click();return true;};
if(expected.service==='gmail'){
  if(location.origin!=='https://mail.google.com')return reject('stale');
  const compose=[...document.querySelectorAll('[gh="cm"]')].find(visible);
  if(expected.action)return expected.action==='compose'&&click(compose);
  let query='';
  try{if(location.hash.startsWith('#search/'))query=decodeURIComponent(location.hash.slice(8).replace(/\+/gu,' '));}catch{}
  const unreadSearch=query==='in:inbox is:unread newer_than:7d', recentSearch=query==='in:inbox';
  const inboxSearch=unreadSearch||recentSearch;
  if(inboxSearch&&![...document.querySelectorAll('input[name="q"]')].some(e=>e.value.trim()===query))return empty('unsupported');
  const main=[...document.querySelectorAll('[role="main"]')].find(visible);
  if(!main||(!inboxSearch&&!/^#(?:inbox|category\/(?:primary|social|promotions|updates|forums))(?:\/|$)/u.test(location.hash)))return empty('unsupported');
  const rows=[...main.querySelectorAll('tr.zA')].filter(visible);
  if(!rows.length&&!main.querySelector('table[role="grid"],table.F'))return empty('unsupported');
  const seen=new Set(),items=[],recent=[];
  for(const row of rows){
    const holder=row.matches('[data-legacy-thread-id]')?row:row.querySelector('[data-legacy-thread-id]');
    let token=holder?.getAttribute('data-legacy-thread-id')||'';
    if(!/^[a-f0-9]{8,64}$/iu.test(token)){
      const modern=row.matches('[data-thread-id],[data-thread-perm-id]')?row:row.querySelector('[data-thread-id],[data-thread-perm-id]');
      const raw=modern?.getAttribute('data-thread-id')||modern?.getAttribute('data-thread-perm-id')||'';
      const match=/^#?thread-[fa]:([0-9]{1,24})$/u.exec(raw);
      token=match?BigInt(match[1]).toString(16):'';
    }
    if(!/^[a-f0-9]{8,64}$/iu.test(token)||seen.has(token))continue;
    const title=text(row.querySelector('.bog'));
    if(!title)continue;
    const timeNode=row.querySelector('td.xW span[title]');
    const displayTime=visible(timeNode)?text(timeNode):'';
    const item={title,token,detail:text(row.querySelector('.yW .zF,.yW .zG,.yW [email]')),
      ...(displayTime&&displayTime.length<=24?{displayTime}:{})};
    seen.add(token);
    if(recent.length<8)recent.push(item);
    if(unreadSearch||row.classList.contains('zE'))items.push(item);
    if(items.length===8)break;
  }
  // A recognized inbox with read mail is still useful. Label the fallback
  // separately rather than counting any read messages as unread.
  if(!recent.length&&rows.length)return empty('unsupported');
  return {status:'ready',items:!recentSearch&&items.length?items:recent,
    mailView:unreadSearch?'unreadAll':recentSearch?'recentAll':items.length?'unread':'recent',composeAvailable:!!compose};
}
if(expected.service==='googleCalendar'){
  if(location.origin!=='https://calendar.google.com')return reject('stale');
  const main=[...document.querySelectorAll('[role="main"]')].find(visible);
  if(!main)return reject('unsupported');
  const nodes=[...main.querySelectorAll('[data-eventid]')].filter(visible),seen=new Set(),items=[];
  if(expected.action){
    const matches=nodes.filter(e=>e.getAttribute('data-eventid')===expected.token);
    return expected.action==='open'&&matches.length===1&&click(matches[0]);
  }
  const safeJoin=value=>{try{const u=new URL(value);return u.protocol==='https:'&&!u.username&&!u.password&&!u.port&&((u.hostname==='meet.google.com'&&u.pathname.length>1)||(u.hostname==='teams.microsoft.com'&&u.pathname.startsWith('/l/meetup-join/'))||((u.hostname==='zoom.us'||u.hostname.endsWith('.zoom.us'))&&u.pathname.startsWith('/j/')));}catch{return false;}};
  const dayView=/^\/calendar\/u\/\d{1,3}\/r\/day(?:\/|$)/u.test(location.pathname);
  const minute=value=>{
    const clock=clean(value).match(/^(?:\d{4}-\d{2}-\d{2}T)?(\d{1,2})(?::([0-5]\d)(?::[0-5]\d)?)?(?:\s*([ap])\.?m\.?)?$/iu);
    if(!clock||(!clock[2]&&!clock[3]))return null;
    const hour=Number(clock[1]),meridian=clock[3]?.toLowerCase();
    if(meridian?(hour<1||hour>12):hour>23)return null;
    return (meridian?hour%12+(meridian==='p'?12:0):hour)*60+Number(clock[2]||0);
  };
  const labelRange=field=>{
    const bounds=field.trim().replace(/^(?:from|з|із|с)\s+/iu,'').split(/\s*(?:[–—-]|\bto\b|\sдо\s)\s*/iu);
    if(bounds.length!==2)return null;
    let start=minute(bounds[0]);
    const end=minute(bounds[1]);
    const meridian=/([ap])\.?m\.?$/iu.exec(bounds[1]);
    if(start===null&&end!==null&&meridian){
      start=minute(bounds[0]+' '+meridian[1]+'m');
      if(start!==null&&start>end)start=start>=720?start-720:null;
    }
    return start===null||end===null?null:{start,end};
  };
  for(const event of nodes){
    const token=event.getAttribute('data-eventid')||'';
    if(!/^[a-z0-9_=:@.+-]{1,512}$/iu.test(token)||seen.has(token))continue;
    const label=clean(event.getAttribute('aria-label')||text(event));
    let title=label, startMinute=null, endMinute=null;
    if(dayView){
      startMinute=minute(event.getAttribute('data-start-time')||event.querySelector('time[datetime]')?.getAttribute('datetime'));
      endMinute=minute(event.getAttribute('data-end-time'));
      // The accessible range may follow the title in localized labels. A
      // complete isolated field is required; times inside a title stay text.
      const fields=label.split(/\s*[,;]\s*/u);
      if(fields.length>1){
        const ranges=fields.flatMap((field,index)=>{
          const range=labelRange(field);
          return range?[{...range,index}]:[];
        });
        const leading=minute(fields[0]);
        const time=ranges.length===1?ranges[0]:!ranges.length&&leading!==null?{start:leading,end:null,index:0}:null;
        if(time&&(startMinute===null||startMinute===time.start)){
          startMinute=time.start;endMinute??=time.end;
          title=fields.filter((_,index)=>index!==time.index).join(', ');
        }
      }
    }
    if(!title)continue;
    const join=[...event.querySelectorAll('a[href]')].map(a=>a.href).find(safeJoin);
    const timing=startMinute===null?{}:{startMinute,...(endMinute!==null&&endMinute>startMinute?{endMinute}:{})};
    seen.add(token);items.push({title,token,...timing,...(join?{join}:{})});if(items.length===8)break;
  }
  if(!items.length&&(nodes.length||!main.querySelector('[role="grid"]')))return empty('unsupported');
  return {status:'ready',items};
}
return reject('unsupported');
)JS";
}  // namespace red
