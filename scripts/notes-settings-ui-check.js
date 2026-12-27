// DOM-only acceptance against the explicitly simulated settings bridge.
(async () => {
  const pause=()=>new Promise(r=>setTimeout(r,20));
  const until=async test=>{for(let i=0;i<100;i++){if(test())return;await pause();}throw Error('Notes settings timeout');};
  const result=document.createElement('output');result.id='notes-check';
  try {
    await until(()=>document.querySelector('[data-section=integrations]')&&window.__siteFixture.requests.length);
    document.querySelector('[data-section=integrations]').click();
    const fixture=window.__siteFixture,choice=value=>document.querySelector(`#notes-provider input[value=${value}]`);
    await until(()=>choice('googleDocs')&&!choice('googleDocs').disabled);
    if(!choice('googleDocs').checked)throw Error('Missing legacy default');
    choice('word').click();
    await until(()=>fixture.settings.preferences.notesProvider==='word');
    if(!choice('word').checked||!fixture.requests.some(r=>r.method==='settings.set'&&r.key==='notesProvider'&&r.value==='word'))throw Error('Wrong typed save');
    choice('googleDocs').click();
    await until(()=>fixture.settings.preferences.notesProvider==='googleDocs');
    const toggle=name=>document.querySelector(`[role="switch"][aria-label="${name}"]`);
    await until(()=>document.querySelectorAll('[role="switch"]').length===10);
    if(toggle('Gmail').getAttribute('aria-checked')!=='true'||['Linear','Confluence'].some(toggle))throw Error('Wrong integration availability');
    toggle('Gmail').click();
    await until(()=>toggle('Gmail').getAttribute('aria-checked')==='false'&&fixture.settings.preferences.integrations?.gmail===false);
    toggle('Gmail').click();
    await until(()=>toggle('Gmail').getAttribute('aria-checked')==='true'&&fixture.settings.preferences.integrations?.gmail===true);
    const saved=fixture.settings.preferences.integrations;
    if(saved.gmail!==true||!fixture.requests.some(r=>r.method==='settings.setIntegration'&&r.provider==='gmail'&&r.enabled===false))throw Error('Wrong integration save');
    result.textContent=JSON.stringify({passed:true,legacyDefault:true,wordSave:true,googleSave:true,integrationSwitches:10,bridge:'simulated'});
  }catch(e){result.textContent=JSON.stringify({passed:false,error:String(e)});}
  document.body.appendChild(result);
})();
