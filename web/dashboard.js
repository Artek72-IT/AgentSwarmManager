'use strict';
const el = id => document.getElementById(id);
const api = '/api/v1';
let bearer = '', project = '', folder = '', selected = '', epoch = 0, pending = null, timer;
const labels = {
  queued:'In coda', running:'In esecuzione', paused:'In pausa', completed:'Completato',
  canceled:'Annullato', cancelled:'Annullato', failed:'Fallito', blocked:'Bloccato', interrupted:'Interrotto',
  passed:'Superata', unverified:'Non verificato', starting:'Avvio', model_response:'In attesa del modello',
  processing_response:'Elaborazione risposta', handoff:'Delega', tool_execution:'Esecuzione strumento',
  processing_result:'Elaborazione risultato', review:'Revisione', building:'Compilazione',
  fetching_document:'Lettura documento', local_decision:'Scelta del modello locale',
  awaiting_approval:'In attesa di approvazione', canceling:'Annullamento'
};
const label = value => labels[value] || value || '—';
const eventNames = {
  'task.queued':'Task in coda','task.started':'Avvio del task','task.resumed':'Ripresa del task',
  'api.started':'Richiesta al modello','api.finished':'Risposta del modello','tool.started':'Operazione avviata',
  'tool.finished':'Operazione conclusa','tool.batch_queued':'Letture raggruppate','tool.nonzero_exit':'Uscita con codice ≠ 0',
  'tool.duplicate_read':'Rilettura dello stesso file','calls.deferred':'Comandi non eseguiti','task.delegated':'Delega',
  'assignment.failed':'Delega fallita','message.routed':'Risultato inoltrato','master.attempt':'Tentativo del Master',
  'review.requested':'Revisione richiesta','review.approved':'Revisione approvata','review.revision_requested':'Correzioni richieste',
  'review.skipped':'Revisione saltata','build.started':'Compilazione avviata','build.finished':'Compilazione conclusa',
  'file.created':'File creato','file.revision_read':'Documento letto','task.completion_requested':'Chiusura richiesta dal Master',
  'task.cancel_requested':'Annullamento richiesto','task.blocked':'Task bloccato','task.finished':'Task terminato',
  'manager.request_paused':'In attesa di approvazione','manager.request_continued':'Approvato','decision.route':'Scelta di d1-3B',
  'decision.prefetch':'Consultazione anticipata','web.started':'Lettura pagina web','web.finished':'Pagina web letta'
};
function describe(event) {
  const d=event.detail || {}, parts=[];
  if (d.action) parts.push(d.action);
  if (d.file) parts.push(d.file);
  if (d.recipient) parts.push('→ '+d.recipient);
  if (d.model && event.type==='api.started') parts.push(d.model);
  if (d.attempt) parts.push('tentativo '+d.attempt);
  if (d.executed) parts.push('eseguito '+d.executed+', non eseguiti: '+d.deferred);
  if (d.total_tokens) parts.push(d.total_tokens.toLocaleString('it-IT')+' token');
  if (d.duration_ms && event.type!=='task.finished') parts.push((d.duration_ms/1000).toLocaleString('it-IT',{maximumFractionDigits:1})+' s');
  if (d.ok===false) parts.push('esito negativo');
  if (d.stage) parts.push(d.stage);
  if (d.fallback) parts.push('fallback '+d.fallback);
  if (d.summary) parts.push(d.summary);
  if (d.reason) parts.push(d.reason);
  return parts.join(' · ');
}
function showEvents(events=[]) {
  el('eventCount').textContent=events.length?events.length+' eventi':'';
  const items=events.map(event=>{
    const item=document.createElement('li'), time=document.createElement('time'), who=document.createElement('b'), text=document.createElement('span');
    time.textContent=(event.elapsed_ms/1000).toLocaleString('it-IT',{minimumFractionDigits:1,maximumFractionDigits:1})+' s';
    who.textContent=event.actor || '';
    text.textContent=(eventNames[event.type] || event.type)+(describe(event)?' — '+describe(event):'');
    const d=event.detail || {};
    if (d.ok===false || ['task.blocked','assignment.failed','tool.nonzero_exit','calls.deferred'].includes(event.type)) item.className='bad';
    else if (event.type==='task.completion_requested' || (event.type==='build.finished' && d.ok)) item.className='good';
    item.append(time,who,text);
    return item;
  });
  const list=el('events'), atBottom=list.scrollTop+list.clientHeight>=list.scrollHeight-4;
  list.replaceChildren(...items);
  if (atBottom) list.scrollTop=list.scrollHeight;
}
function message(value) {
  el('error').textContent = value;
  el('error').hidden = !value;
}
async function request(path, method='GET', body) {
  const headers = {Authorization:'Bearer '+bearer};
  if (body !== undefined) headers['Content-Type']='application/json';
  const response = await fetch(api+path,{method,headers,body:JSON.stringify(body),cache:'no-store',redirect:'error'});
  const data = await response.json();
  if (!response.ok) throw Error(data.error || 'Errore HTTP '+response.status);
  return data;
}
function detail(task={}) {
  const progress=task.progress || {}, event=progress.last_event || {};
  const elapsed=task.elapsed_ms ?? progress.elapsed_ms;
  const decision=task.decisions?.at(-1);
  const values={
    taskId:task.id?.slice(0,8), state:label(task.state),
    verdict:task.verdict==='failed'?'Fallita':task.verdict?label(task.verdict):task.id?'In attesa':'—',
    duration:elapsed==null?'—':(elapsed/1000).toLocaleString('it-IT',{maximumFractionDigits:1})+' s',
    tokens:task.tokens_used?.toLocaleString('it-IT'), agent:progress.active_agent,
    phase:label(progress.phase), event:[event.type,event.action || event.model].filter(Boolean).join(' · '),
    decision:decision?[decision.action || decision.fallback,decision.duration_ms+' ms'].join(' · '):'—',
    result:task.summary || task.reason || (task.id?'Nessun risultato disponibile.':'Seleziona o avvia un task.'),
    checks:[task.verification_reason,...(task.checks || []).map(c=>[c.type,c.passed?'Superata':'Fallita',c.reason].filter(Boolean).join(' · '))].filter(Boolean).join('\n')
  };
  for (const [id,value] of Object.entries(values)) el(id).textContent=value ?? '—';
  el('verdict').className=task.verdict==='passed'?'good':task.verdict==='failed'?'bad':'';
  el('cancel').hidden=!task.id || task.terminal;
  el('resume').hidden=task.state!=='paused';
  showEvents(task.events);
}
function showTasks(tasks) {
  el('count').textContent=tasks.length;
  el('tasks').replaceChildren();
  for (const task of tasks) {
    const button=document.createElement('button'), state=document.createElement('span');
    const origin=document.createElement('small');
    origin.textContent=(task.origin==='api'?'browser/API':'finestra Manager')+
      (task.started_utc?' · '+new Date(task.started_utc).toLocaleString('it-IT',{day:'2-digit',month:'2-digit',hour:'2-digit',minute:'2-digit'}):'');
    button.textContent=task.id.slice(0,8); button.append(origin); state.textContent=label(task.state); button.append(state);
    button.setAttribute('aria-current',String(task.id===selected));
    button.onclick=()=>{selected=task.id; detail(); refresh();};
    el('tasks').append(button);
  }
  if (!tasks.length) el('tasks').textContent='Nessun task nel progetto.';
}
async function refresh() {
  clearTimeout(timer);
  const generation=++epoch;
  if (!bearer) return;
  try {
    const status=await request('/status');
    if (generation!==epoch) return;
    if (folder!==status.project) {selected=''; pending=null; detail(); el('settings').open=false; el('fields').disabled=true; el('progressPanel').open=false; el('key').value=''; el('pState').textContent=''; el('pHistory').textContent='';}
    folder=status.project; project=status.project_name;
    el('projectTitle').textContent=project || 'Nessun progetto aperto';
    el('run').disabled=!project;
    const tasks=project?(await request('/web/tasks')).tasks:[];
    if (generation!==epoch) return;
    if (!tasks.some(t=>t.id===selected)) selected=tasks[0]?.id || '';
    const task=selected?await request('/web/tasks/'+selected):{};
    if (generation!==epoch) return;
    showTasks(tasks); detail(task); el('connection').textContent='Connesso'; if(project && el('progressPanel').open)await updateProgress();
  } catch (e) {
    if (generation===epoch) el('connection').textContent='Aggiornamento sospeso · '+e.message;
  } finally {
    if (generation===epoch && bearer) timer=setTimeout(refresh,2000);
  }
}
async function projects() {
  const {projects}=await request('/projects');
  el('projects').replaceChildren(...projects.map(p=>new Option((p.experiment?'McpExperiments / ':'')+p.name,JSON.stringify(p))));
  const current=[...el('projects').options].find(o=>folder.replaceAll('\\','/').endsWith('/'+o.text.replace(' / ','/')));
  if(current) current.selected=true;
  el('open').disabled=!projects.length;
}
async function act(button,work) {
  if(button.disabled)return;
  button.disabled=true; message('');
  try {await work();} catch(e){message(e.message);}
  finally {button.disabled=false;}
}
el('login').onsubmit=e=>{
  e.preventDefault();
  act(e.submitter,async()=>{
    bearer=el('token').value.trim();
    try {await request('/status'); await refresh(); await projects();}
    catch(e){bearer=''; ++epoch; clearTimeout(timer); throw e;}
    el('token').value=''; el('login').hidden=true; el('workspace').hidden=false; el('logout').hidden=false;
  });
};
el('logout').onclick=()=>location.reload();
el('new').onclick=()=>{el('create').hidden=false;el('name').focus();};
el('dismiss').onclick=()=>{el('create').hidden=true;};
el('create').onsubmit=e=>{
  e.preventDefault();
  act(e.submitter,async()=>{
    await request('/projects','POST',{name:el('name').value.trim()});
    el('create').reset();el('create').hidden=true;await refresh();await projects();
  });
};
el('open').onclick=e=>act(e.currentTarget,async()=>{
  const choice=JSON.parse(el('projects').value);
  await request(choice.experiment?'/mcp/projects':'/projects/open','POST',{name:choice.name});
  await refresh();
});
let submitting=false;
el('assignment').onsubmit=async e=>{
  e.preventDefault();
  if(submitting || !project)return;
  submitting=true;
  await act(el('run'),async()=>{
    const body={project,markdown:el('markdown').value};
    if(!body.markdown.trim())throw Error('Inserisci un incarico.');
    if(el('expected').value)body.checks=[{type:'summary_equals',expected:el('expected').value}];
    if(el('routing').value)body.routing_mode=el('routing').value;
    const signature=JSON.stringify(body);
    if(pending?.signature!==signature)pending={signature,id:crypto.randomUUID()};
    const result=await request('/tasks','POST',{...body,request_id:pending.id,save_assignment:el('saveAssignment').checked});
    selected=result.id;pending=null;
    if(result.assignment_saved===false)message('Task avviato, ma l\'incarico non è stato salvato nel Markdown di AgentMaster: '+result.assignment_error);
    await refresh();
  });
  submitting=false;
};
for (const [button,action] of [['resume','continue'],['cancel','cancel']]) {
  el(button).onclick=e=>act(e.currentTarget,async()=>{
    const id=selected;
    if(action==='cancel' && !confirm('Annullare il task '+id.slice(0,8)+'?'))return;
    await request('/tasks/'+id+'/'+action,'POST');await refresh();
  });
}

let agentData, keys={}, settingsFolder='';
function choices(id,values,value){
  el(id).replaceChildren(...values.map(v=>new Option(v || 'Predefinito',v)));
  if(values.includes(value))el(id).value=value;
}
function showEffort(value){
  const group=agentData.catalog[el('provider').value]?.[el('model').value];
  const values=['',...Object.keys(agentData.levels[group] || {})];
  if(value && !values.includes(value))values.push(value);
  choices('effort',values,value);
}
function showModels(model,effort){
  const models=Object.keys(agentData.catalog[el('provider').value] || {});
  if(model!==undefined && !models.includes(model))models.push(model);
  choices('model',models.length?models:[''],model);
  showEffort(effort);
}
function showAgent(){
  const p=agentData.agents.find(a=>a.id===el('aid').value);
  if(!p)return;
  const providers=Object.keys(agentData.catalog);
  if(['AgentWiki','ToolAgent','CondenserAgent'].includes(p.id))providers.push('Come Master');
  choices('provider',providers,p.provider);el('outputLimit').value=p.max_output_tokens;
  showModels(p.model,p.reasoning);
}
function keyStatus(){
  el('keyStatus').textContent=el('service').value+' · '+(keys[el('service').value]?'Chiave salvata':'Nessuna chiave salvata');
}
el('service').onchange=()=>{el('key').value='';keyStatus();};
el('aid').onchange=showAgent;
el('model').onchange=()=>showEffort();
el('provider').onchange=()=>showModels();
el('settings').ontoggle=async()=>{
  if(!el('settings').open)return;
  el('fields').disabled=true;
  const target=folder;
  if(!project){el('saved').textContent='Apri un progetto.';return;}
  try{
    const [agents,data]=await Promise.all([request('/agents'),request('/web/settings')]);
    if(target!==folder || !el('settings').open)return;
    agentData=agents;settingsFolder=target;keys=data.credentials;keyStatus();
    choices('aid',agents.agents.map(a=>a.id),'AgentMaster');showAgent();
    el('ceiling').value=data.ceiling;el('spent').textContent='Token cloud registrati: '+data.used.toLocaleString('it-IT');
    el('fields').disabled=false;el('saved').textContent='';
  }catch(e){el('saved').textContent=e.message;}
};
function bindSave(id,save){
  el(id).onsubmit=e=>{
    e.preventDefault();
    act(e.submitter,async()=>{
      if(folder!==settingsFolder || !project)throw Error('Riapri le impostazioni del progetto.');
      await save();el('saved').textContent='Salvataggio completato.';
    });
  };
}
bindSave('agentsForm',async()=>{
  const profile={id:el('aid').value,provider:el('provider').value,model:el('model').value,reasoning:el('effort').value,max_output_tokens:Number(el('outputLimit').value)};
  agentData=await request('/agents','PUT',{project,agents:[profile]});
});
bindSave('credentialsForm',async()=>{
  const provider=el('service').value;
  await request('/web/credential','PUT',{project,provider,key:el('key').value});
  el('key').value='';keys[provider]=true;keyStatus();
});
bindSave('budgetForm',()=>request('/web/budget','PUT',{project,ceiling:Number(el('ceiling').value)}));
async function updateProgress(){
  const target=folder;
  try{
    const data=await request('/web/progress');
    if(folder!==target)return;
    el('pState').textContent=data.state.trim() || 'Nessuno stato registrato.';
    el('pHistory').textContent=data.history.trim() || 'Nessun aggiornamento registrato.';
  }catch(e){if(folder===target)el('pState').textContent=e.message;}
}
el('progressPanel').ontoggle=()=>{if(project && el('progressPanel').open)updateProgress();};
