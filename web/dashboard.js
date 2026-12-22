'use strict';
// AgentSwarm Manager dashboard. Talks only to the local Manager (/api/v1) with the bearer token typed by the user.
// Served under a strict CSP: no inline code, no external assets; charts are hand-built SVG.

const $ = id => document.getElementById(id);
const API = '/api/v1';
const SVG = 'http://www.w3.org/2000/svg';
const reduceMotion = matchMedia('(prefers-reduced-motion: reduce)').matches;

const S = {
  bearer:'', folder:'', project:'', tab:'overview', selected:'', tasks:[], task:null,
  seenSeq:0, seenTask:'', eventFilter:'', taskFilter:'', pending:null, timer:0, epoch:0,
  lastOverview:0, lastProgress:0, lastFlow:0, spans:new Set(), drawnTokens:'', history:[],
  flow:null, flowNode:'', flowSignature:'',
  addons:[], addonSignature:'', addonShown:'', lastAddons:0, lastAddon:0, addonAsked:0, wantedTab:'',
  pinned:false, knownLive:new Set()
};

/* ---------- formatting ---------- */
const int = v => v == null ? '—' : new Intl.NumberFormat(locale()).format(v);
function compact(v) {
  if (v == null) return '—';
  if (v >= 999500) return (v / 1e6).toLocaleString(locale(), {maximumFractionDigits:1}) + ' M';
  if (v >= 1e4) return Math.round(v / 1e3).toLocaleString(locale()) + ' k';
  return int(v);
}
function seconds(ms) {
  if (ms == null) return '—';
  const s = ms / 1000;
  if (s < 60) return s.toLocaleString(locale(), {maximumFractionDigits: s < 10 ? 1 : 0}) + ' s';
  const m = Math.floor(s / 60), r = Math.round(s % 60);
  return m < 60 ? `${m} min ${String(r).padStart(2,'0')} s` : `${Math.floor(m/60)} h ${String(m%60).padStart(2,'0')} min`;
}
const when = utc => utc ? new Date(utc).toLocaleString(locale(), {day:'2-digit', month:'2-digit', hour:'2-digit', minute:'2-digit'}) : '';
function make(tag, cls, text) {
  const node = document.createElement(tag);
  if (cls) node.className = cls;
  if (text != null) node.textContent = text;
  return node;
}
function svg(tag, attrs = {}, parent) {
  const node = document.createElementNS(SVG, tag);
  // Theme colors go through CSS variables (set via CSSOM, allowed by the CSP), so a theme switch repaints every chart.
  for (const [k, v] of Object.entries(attrs)) {
    if (typeof v === 'string' && v.startsWith('var(')) node.style.setProperty(k, v); else node.setAttribute(k, v);
  }
  if (parent) parent.append(node);
  return node;
}

/* ---------- agents and states ---------- */
const ROLES = [
  ['master', 'AgentMaster', 'Master'], ['coder', 'AgentCoder', 'Coder'], ['inspector', 'AgentInspector', 'Inspector'],
  ['worker', 'AgentWorker', 'Worker'], ['wiki', 'AgentWiki', 'Wiki'], ['flowchart', 'FlowChartAgent', 'FlowChart'],
  ['condenser', 'CondenserAgent', 'Condenser'], ['manager', 'Manager', 'Manager']
];
function role(agent = '') {
  for (const [key, prefix] of ROLES) if (agent.startsWith(prefix)) return key;
  return 'manager';
}
function agentName(agent = '') {
  const found = ROLES.find(([, prefix]) => agent.startsWith(prefix));
  if (!found) return agent || 'Manager';
  const suffix = agent.slice(found[1].length);
  return found[2] + (suffix ? ' ' + suffix : '');
}
const colorOf = key => `var(--a-${key})`;

const STATES = {
  queued:['neutral','○','In coda'], running:['live','●','In esecuzione'], paused:['warning','⏸','In attesa di approvazione'],
  completed:['good','✓','Completato'], canceled:['neutral','⊘','Annullato'], cancelled:['neutral','⊘','Annullato'],
  failed:['critical','✕','Fallito'], blocked:['serious','▲','Bloccato'], interrupted:['serious','↻','Interrotto']
};
function statusBadge(node, state) {
  const [cls, icon, text] = STATES[state] || ['neutral', '•', state || '—'];
  node.className = 'status ' + cls;
  node.dataset.icon = icon;
  node.textContent = t(text);
  return node;
}
const PHASES = {
  starting:'Avvio', model_response:'In attesa del modello', processing_response:'Elaborazione della risposta',
  handoff:'Delega', tool_execution:'Esecuzione di uno strumento', processing_result:'Elaborazione del risultato',
  review:'Revisione', building:'Compilazione', fetching_document:'Lettura di un documento',
  local_decision:'Scelta del modello locale', awaiting_approval:'In attesa di approvazione', canceling:'Annullamento',
  completed:'Completato', failed:'Fallito', blocked:'Bloccato', canceled:'Annullato'
};
const EVENT_NAMES = {
  'task.queued':'Task in coda', 'task.started':'Avvio del task', 'task.resumed':'Ripresa del task',
  'api.started':'Richiesta al modello', 'api.finished':'Risposta del modello', 'tool.started':'Operazione avviata',
  'tool.finished':'Operazione conclusa', 'tool.batch_queued':'Letture raggruppate', 'tool.nonzero_exit':'Uscita con codice diverso da 0',
  'tool.duplicate_read':'Rilettura dello stesso file', 'tool.inputs':'Input del tool',
  'tool.revision_used':'Versione del tool usata', 'tool.execution_input':'Input dell\'esecuzione', 'task.queued_wiki':'Wiki in coda', 'calls.deferred':'Comandi non eseguiti',
  'task.delegated':'Delega', 'assignment.failed':'Delega fallita', 'message.routed':'Risultato inoltrato',
  'master.attempt':'Tentativo del Master', 'review.requested':'Revisione richiesta', 'review.approved':'Revisione approvata',
  'review.revision_requested':'Correzioni richieste', 'review.skipped':'Revisione saltata', 'build.started':'Compilazione avviata',
  'build.finished':'Compilazione conclusa', 'build.revision_requested':'Errori di compilazione al Coder','file.created':'File creato', 'file.replaced':'File sostituito', 'review.syntax_error':'Errore di sintassi Python', 'step.plan_accepted':'Piano accettato', 'step.plan_revised':'Piano rivisto', 'step.completed':'Passo completato', 'step.check_failed':'Controllo del passo non superato', 'step.refused':'Operazione rinviata (modalità Step)', 'review.attempts_exhausted':'Revisioni esaurite, il task continua', 'file.patch_refused':'Modifica rifiutata: file di un task precedente', 'call.retry':'Chiamata respinta, il Master la corregge', 'assignment.consultation_limit':'Troppe sole letture, incarico restituito al Master', 'flow.requested':'Flusso richiesto a FlowChartAgent', 'flow.invalid':'Flusso respinto, FlowChartAgent lo corregge', 'flow.created':'Flusso creato', 'flow.loaded':'Flusso caricato', 'flow.started':'Esecuzione del flusso', 'flow.completed':'Flusso completato', 'node.started':'Nodo aperto', 'node.closed':'Nodo chiuso', 'node.check_failed':'Clausole del nodo non superate', 'node.blocked':'Nodo bloccato', 'node.reopened':'Nodo riaperto dalla revisione', 'node.refused':'Operazione rinviata (modalità Flusso)', 'flow.revision_requested':'Revisione del flusso richiesta', 'flow.revised':'Flusso rivisto', 'flow.waiting_user':'Il flusso attende l\'approvazione', 'flow.approved':'Flusso approvato dall\'utente', 'node.waiting_user':'Il nodo attende l\'utente','file.revision_read':'Documento letto',
  'task.completion_requested':'Chiusura richiesta dal Master', 'task.cancel_requested':'Annullamento richiesto',
  'task.blocked':'Task bloccato', 'task.finished':'Task terminato', 'manager.request_paused':'In attesa di approvazione',
  'manager.request_continued':'Approvato', 'decision.route':'Scelta di d1-3B', 'decision.prefetch':'Consultazione anticipata',
  'decision.wiki':'Nota Wiki scelta da d1-3B', 'web.started':'Lettura pagina web', 'web.finished':'Pagina web letta',
  'progress.closed':'Avanzamento aggiornato', 'context.too_small':'Contesto dell\'agente troppo piccolo'
};
const eventName = type => EVENT_NAMES[type] ? t(EVENT_NAMES[type]) : type;
const BAD = new Set(['task.blocked', 'assignment.failed', 'tool.nonzero_exit', 'calls.deferred', 'review.revision_requested', 'build.revision_requested', 'review.syntax_error', 'step.check_failed', 'step.refused', 'review.attempts_exhausted', 'file.patch_refused', 'call.retry', 'assignment.consultation_limit', 'flow.invalid', 'node.check_failed', 'node.blocked', 'node.refused', 'node.reopened', 'context.too_small']);
const eventGroup = type => type.startsWith('api.') || type.startsWith('decision.') ? 'model'
  : type.startsWith('tool.') || type.startsWith('build.') || type.startsWith('file.') || type.startsWith('web.') ? 'tool'
  : type.startsWith('task.delegated') || type.startsWith('message.') || type.startsWith('review.') || type === 'assignment.failed' ? 'flow' : 'other';
function describe(e) {
  const d = e.detail || {}, parts = [];
  if (d.action) parts.push(d.action);
  if (d.file || d.toolName) parts.push(d.file || d.toolName);
  if (d.recipient) parts.push('→ ' + agentName(d.recipient));
  if (d.model && e.type === 'api.started') parts.push(d.model);
  if (d.attempt) parts.push(t('tentativo {n}', {n: d.attempt}));
  if (d.executed) parts.push(t('eseguito {a}, non eseguiti: {b}', {a: d.executed, b: d.deferred}));
  if (d.total_tokens) parts.push(t('{n} token', {n: int(d.total_tokens)}));
  if (d.duration_ms && e.type !== 'task.finished') parts.push(seconds(d.duration_ms));
  if (d.ok === false) parts.push(t('esito negativo'));
  if (d.stage) parts.push(d.stage);
  if (d.fallback) parts.push('fallback ' + d.fallback);
  if (d.summary) parts.push(d.summary);
  if (d.reason) parts.push(d.reason);
  if (e.type === 'context.too_small') parts.push(d.local ? t('{n} richiami di risultati tagliati: alza il contesto del modello locale', {n: d.recalls})
    : t('{n} richiami di risultati tagliati: alza il contesto dell\'agente (ora {c} token) nelle impostazioni degli agenti', {n: d.recalls, c: int(d.context_tokens)}));
  return parts.join(' · ');
}

/* ---------- network ---------- */
async function request(path, method = 'GET', body) {
  const headers = {Authorization: 'Bearer ' + S.bearer};
  if (body !== undefined) headers['Content-Type'] = 'application/json';
  const response = await fetch(API + path, {method, headers, body: body === undefined ? undefined : JSON.stringify(body), cache: 'no-store', redirect: 'error'});
  const data = await response.json().catch(() => ({}));
  if (!response.ok) { const error = Error(data.error || t('Errore HTTP {n}', {n: response.status})); error.data = data; throw error; }
  return data;
}
function message(text) { $('error').textContent = text; $('error').hidden = !text; }
function notice(text) { $('saved').textContent = text; $('saved').hidden = !text; }
async function act(button, work) {
  if (button?.disabled) return;
  if (button) button.disabled = true;
  message('');
  try { await work(); } catch (e) { message(e.message); } finally { if (button) button.disabled = false; }
}

/* ---------- tooltip (hover and keyboard focus) ---------- */
const tip = $('tooltip');
function showTip(target, x, y) {
  const text = target?.dataset?.tip;
  if (!text) { tip.hidden = true; return; }
  tip.textContent = text;
  tip.hidden = false;
  const r = tip.getBoundingClientRect();
  tip.style.left = Math.min(innerWidth - r.width - 8, x + 14) + 'px';
  tip.style.top = Math.max(8, y - r.height - 12) + 'px';
}
document.addEventListener('mousemove', e => {
  const target = e.target.closest?.('[data-tip]');
  if (target && !target.classList.contains('hit')) showTip(target, e.clientX, e.clientY);
  else if (!e.target.closest?.('.hit')) tip.hidden = true;
});
document.addEventListener('focusin', e => {
  const target = e.target.closest?.('[data-tip]');
  if (target) { const r = target.getBoundingClientRect(); showTip(target, r.left + r.width / 2, r.top); }
});
document.addEventListener('focusout', () => { tip.hidden = true; });

/* ---------- tabs ---------- */
// A tab is a section name, or addon:<name> for a web add-on of the project (all add-ons share the addon section).
const tabKey = button => button.dataset.addon ? 'addon:' + button.dataset.addon : button.dataset.tab;
function setTab(name) {
  const addon = name.startsWith('addon:') && S.addons.some(a => 'addon:' + a.name === name);
  if (name.startsWith('addon:') && !addon) S.wantedTab = name;  // add-ons not loaded yet: shown when they are
  if (!addon && !['overview', 'tasks', 'flusso', 'decisioni', 'progress', 'settings'].includes(name)) name = 'overview';
  S.tab = name;
  for (const button of document.querySelectorAll('.tabs [role=tab]')) {
    const on = tabKey(button) === name;
    button.setAttribute('aria-selected', String(on));
    button.tabIndex = on ? 0 : -1;
  }
  for (const id of ['overview', 'tasks', 'flusso', 'decisioni', 'progress', 'settings', 'addon']) $(id).hidden = id !== (addon ? 'addon' : name);
  if (location.hash !== '#' + name) history.replaceState(null, '', '#' + name);
  S.lastOverview = S.lastProgress = S.lastFlow = 0; S.flowSignature = '';
  if (name === 'decisioni') loadDecisions();
  if (name === 'settings') loadSettings();
  if (addon) showAddon(name.slice(6));
  refresh();
}
function bindTab(button) {
  button.onclick = () => setTab(tabKey(button));
  button.onkeydown = e => {
    const tabs = [...document.querySelectorAll('.tabs [role=tab]')], i = tabs.indexOf(button);
    const next = e.key === 'ArrowRight' ? tabs[(i + 1) % tabs.length] : e.key === 'ArrowLeft' ? tabs[(i + tabs.length - 1) % tabs.length] : null;
    if (next) { next.focus(); setTab(tabKey(next)); }
  };
}
for (const button of document.querySelectorAll('.tabs [role=tab]')) bindTab(button);

/* ---------- web add-ons ---------- */
// Pages the project installs in WebAddons/<name>/ (WebAddons.h). Each runs in a sandboxed frame with an opaque origin,
// so it can neither read the token nor call the API: the dashboard reads the files the add-on declares in addon.json
// and posts them to the frame, with the project's tasks, the language and the theme.
function renderAddonTabs(addons) {
  const signature = JSON.stringify(addons.map(a => [a.name, a.title]));
  if (signature === S.addonSignature) return;
  S.addonSignature = signature; S.addons = addons;
  for (const button of document.querySelectorAll('.tabs [data-addon]')) button.remove();
  const nav = document.querySelector('.tabs');
  for (const addon of addons) {
    const button = make('button', 'addon-tab', addon.title);
    button.setAttribute('role', 'tab'); button.setAttribute('aria-controls', 'addon');
    button.dataset.tab = 'addon'; button.dataset.addon = addon.name; button.tabIndex = -1;
    button.setAttribute('aria-selected', 'false');
    bindTab(button);
    nav.append(button);
  }
  const wanted = S.wantedTab || S.tab;
  if (wanted.startsWith('addon:')) { S.wantedTab = ''; setTab(addons.some(a => 'addon:' + a.name === wanted) ? wanted : 'overview'); }
}
function showAddon(name) {
  if (S.addonShown === name) return;
  S.addonShown = name; S.lastAddon = 0;
  const frame = $('addonFrame');
  frame.title = S.addons.find(a => a.name === name)?.title || name;
  frame.src = '/addons/' + encodeURIComponent(name) + '/';
}
function addonTheme() {
  const chosen = localStorage.getItem('asm-theme') || '';
  return chosen || (matchMedia('(prefers-color-scheme: dark)').matches ? 'dark' : 'light');
}
async function postAddonData() {
  const name = S.addonShown, frame = $('addonFrame');
  if (!name || !S.tab.startsWith('addon:')) return;
  S.lastAddon = Date.now();
  const [data, runs] = await Promise.all([request('/web/addons/data?name=' + encodeURIComponent(name)),
    request('/web/addons/runs?name=' + encodeURIComponent(name))]);
  if (S.addonShown !== name || !frame.contentWindow) return;
  // The frame's origin is opaque, so no target origin can name it: the data are only what the add-on declared.
  frame.contentWindow.postMessage({type: 'asm-addon-data', addon: name, project: S.project, lang: LANG, theme: addonTheme(),
    files: data.files || [], truncated: !!data.truncated, tasks: S.tasks, runs: runs.runs || []}, '*');
}
// An add-on asks for one of the long runs it declares in addon.json ({type: 'asm-addon-action', action, options}) or to
// stop its run ({type: 'asm-addon-stop'}). Nothing starts without the user's confirmation in this dialog, which shows
// what the Manager itself would run (POST /web/addons/preview), never text written by the add-on's page.
async function askAddonRun(name, action, options) {
  const dialog = $('addonDialog');
  if (dialog.open) return;
  const plan = await request('/web/addons/preview', 'POST', {project: S.project, name, action, options});
  $('addonDialogTitle').textContent = t('Avviare questa esecuzione?');
  $('addonDialogFrom').textContent = t('Richiesta dalla pagina {addon}: {title}.', {addon: S.addons.find(a => a.name === name)?.title || name, title: plan.title});
  const facts = [[t('Tool privato'), `${plan.tool} (${plan.program})`],
    [t('Limiti'), t('{p} processi, {m} MB, al massimo {h} ore', {p: plan.processes, m: plan.memory_mb, h: plan.hours})]];
  $('addonDialogFacts').replaceChildren(...facts.flatMap(([k, v]) => [make('dt', '', k), make('dd', '', v)]));
  $('addonDialogInput').textContent = JSON.stringify(plan.input, null, 2);
  $('addonDialogInput').hidden = false; $('addonDialogNote').hidden = false;
  $('addonDialogConfirm').textContent = t('Avvia');
  dialog.returnValue = '';
  dialog.showModal();
  dialog.onclose = () => {
    if (dialog.returnValue !== 'confirm') return;
    act(null, async () => {
      await request('/web/addons/run', 'POST', {project: S.project, name, action, options});
      notice(t('Esecuzione avviata: {title}.', {title: plan.title}));
      S.lastAddon = 0; await postAddonData();
    });
  };
}
function askAddonStop(name) {
  const dialog = $('addonDialog');
  if (dialog.open) return;
  $('addonDialogTitle').textContent = t('Fermare l\'esecuzione in corso?');
  $('addonDialogFrom').textContent = t('Richiesta dalla pagina {addon}.', {addon: S.addons.find(a => a.name === name)?.title || name});
  $('addonDialogFacts').replaceChildren();
  $('addonDialogInput').hidden = true; $('addonDialogNote').hidden = true;
  $('addonDialogConfirm').textContent = t('Ferma');
  dialog.returnValue = '';
  dialog.showModal();
  dialog.onclose = () => {
    if (dialog.returnValue !== 'confirm') return;
    act(null, async () => { await request('/web/addons/stop', 'POST', {project: S.project, name}); S.lastAddon = 0; await postAddonData(); });
  };
}
// An add-on asks to open a link of an external site ({type: 'asm-addon-open', url}): the frame itself cannot. The
// dashboard opens it in a new tab, without referrer or opener, only if it is https and starts with one of the links
// the add-on declares in addon.json ("links").
function openAddonLink(name, url) {
  const declared = S.addons.find(a => a.name === name)?.links || [];
  let target = null;
  try { target = typeof url === 'string' && url.length <= 8192 ? new URL(url) : null; } catch { target = null; }
  const text = target ? target.href : '';
  if (!target || target.protocol !== 'https:' || target.username || target.password ||
      !declared.some(prefix => text.startsWith(prefix))) {
    message(t('La pagina {addon} ha chiesto di aprire un link che non dichiara.', {addon: S.addons.find(a => a.name === name)?.title || name}));
    return;
  }
  window.open(text, '_blank', 'noopener,noreferrer');
}
$('addonFrame').addEventListener('load', () => { S.lastAddon = 0; postAddonData().catch(e => message(e.message)); });
addEventListener('message', e => {
  if (e.source !== $('addonFrame').contentWindow || !S.addonShown) return;
  const type = e.data?.type;
  if (type === 'asm-addon-action' && typeof e.data.action === 'string') {
    const options = e.data.options && typeof e.data.options === 'object' && !Array.isArray(e.data.options) ? e.data.options : {};
    askAddonRun(S.addonShown, e.data.action, options).catch(err => message(err.message));
    return;
  }
  if (type === 'asm-addon-stop') { askAddonStop(S.addonShown); return; }
  if (type === 'asm-addon-open') { openAddonLink(S.addonShown, e.data.url); return; }
  if (!['asm-addon-ready', 'asm-addon-refresh'].includes(type)) return;
  if (Date.now() - S.addonAsked < 2000) return;  // at most one read every 2 s on the add-on's request
  S.addonAsked = Date.now();
  postAddonData().catch(err => message(err.message));
});
for (const link of document.querySelectorAll('[data-goto]')) link.onclick = () => setTab(link.dataset.goto);
for (const link of document.querySelectorAll('[data-table]')) link.onclick = () => { const t = $(link.dataset.table); t.hidden = !t.hidden; link.textContent = t.hidden ? window.t('Tabella') : window.t('Nascondi tabella'); };

/* ---------- theme ---------- */
function applyTheme(value) {
  if (value) document.documentElement.dataset.theme = value; else delete document.documentElement.dataset.theme;
  $('theme').title = t(value === 'dark' ? 'Tema scuro' : value === 'light' ? 'Tema chiaro' : 'Tema del sistema');
}
applyTheme(localStorage.getItem('asm-theme') || '');
$('theme').onclick = () => {
  const order = ['', 'dark', 'light'], next = order[(order.indexOf(localStorage.getItem('asm-theme') || '') + 1) % 3];
  localStorage.setItem('asm-theme', next);
  applyTheme(next);
  S.lastAddon = 0;
};

/* ---------- refresh loop ---------- */
async function refresh() {
  clearTimeout(S.timer);
  const generation = ++S.epoch;
  if (!S.bearer) return;
  try {
    const status = await request('/status');
    if (generation !== S.epoch) return;
    const changed = S.folder !== status.project;
    if (changed) resetProject();
    S.folder = status.project; S.project = status.project_name;
    if (changed) syncProjectChoice();
    $('projectTitle').textContent = S.project || t('Nessun progetto aperto');
    $('run').disabled = !S.project;
    if (S.project) {
      const {tasks} = await request('/web/tasks');
      if (generation !== S.epoch) return;
      S.tasks = tasks;
      // The monitor follows the newest running task: a task that starts is shown at once, and while the user has not
      // opened a task by hand the most recent running one stays selected. Tasks come newest first.
      const live = tasks.filter(t => LIVE.has(t.state));
      const started = live.find(t => !S.knownLive.has(t.id));
      S.knownLive = new Set(live.map(t => t.id));
      if (started && started.id !== S.selected) { S.selected = started.id; S.pinned = false; }
      else if (!S.pinned && live.length && !live.some(t => t.id === S.selected)) S.selected = live[0].id;
      if (!tasks.some(t => t.id === S.selected)) { S.selected = tasks[0]?.id || ''; S.pinned = false; }
      renderTaskLists();
      const now = Date.now();
      if (S.tab === 'overview' && now - S.lastOverview > 4000) {
        S.lastOverview = now;
        const overview = await request('/web/overview');
        if (generation === S.epoch) renderOverview(overview);
      }
      if (S.tab === 'tasks' && now - S.lastSchedules > 10000) {
        S.lastSchedules = now;
        const {schedules} = await request('/web/schedules');
        if (generation === S.epoch) { S.schedules = schedules; renderSchedules(); }
      }
      if (S.tab === 'tasks' && S.selected) {
        const task = await request('/web/tasks/' + S.selected);
        if (generation === S.epoch) renderTask(task, true);
      }
      // The flow badge shows what waits for the user from every tab; the Flow tab refreshes at every round.
      if (S.tab === 'flusso' || now - S.lastFlow > 8000) {
        S.lastFlow = now;
        const flow = await request('/web/flow');
        if (generation === S.epoch) renderFlow(flow);
      }
      if (now - S.lastAddons > 10000) {
        S.lastAddons = now;
        const {addons} = await request('/web/addons');
        if (generation === S.epoch) renderAddonTabs(addons);
      }
      // The profiles are read once per project; the page keeps the edits until they are saved.
      if (S.tab === 'decisioni' && !S.decisions && !S.decLoading) {
        S.decLoading = true;
        try { await loadDecisions(); } finally { S.decLoading = false; }
      }
      if (S.tab.startsWith('addon:') && now - S.lastAddon > 15000) await postAddonData();
      if (S.tab === 'progress' && now - S.lastProgress > 8000) {
        S.lastProgress = now;
        renderProgress(await request('/web/progress'));
      }
    }
    $('connection').textContent = t('Connesso · aggiornato {t}', {t: new Date().toLocaleTimeString(locale())});
    $('connection').className = 'pill ok';
  } catch (e) {
    if (generation === S.epoch) { $('connection').textContent = t('Aggiornamento sospeso · {error}', {error: e.message}); $('connection').className = 'pill warn'; }
  } finally {
    if (generation === S.epoch && S.bearer) S.timer = setTimeout(refresh, 2000);
  }
}
function resetProject() {
  S.selected = ''; S.task = null; S.pending = null; S.seenSeq = 0; S.seenTask = ''; S.spans.clear(); S.drawnTokens = '';
  S.pinned = false; S.knownLive = new Set();
  S.lastOverview = S.lastProgress = S.lastFlow = S.lastSchedules = S.lastAddons = 0; settingsLoaded = '';
  // The add-on tabs of the new project come with the next refresh; an add-on tab still selected is chosen again then.
  for (const button of document.querySelectorAll('.tabs [data-addon]')) button.remove();
  S.addons = []; S.addonSignature = ''; S.addonShown = ''; $('addonFrame').removeAttribute('src');
  S.schedules = []; $('scheduleList').replaceChildren(); $('scheduleCount').textContent = ''; scheduleForm(null);
  S.decisions = null; S.decCurrent = -1; $('decList').replaceChildren(); $('decAgents').replaceChildren(); decisionForm(null);
  S.flow = null; S.flowNode = ''; S.flowSignature = ''; $('flowBadge').hidden = true;
  $('flowEditForm').hidden = $('flowReviseForm').hidden = true;
  $('events').replaceChildren(); $('pState').textContent = ''; $('pHistory').replaceChildren();
  // The assignment form belongs to the open project: never carry text over from another project.
  $('markdown').value = ''; $('expected').value = ''; $('routing').value = '';
  form.dirty = false; form.loadedFor = ''; $('assignmentSource').hidden = true;
}

/* ---------- overview ---------- */
function renderOverview(o) {
  const by = o.tasks.by_state || {}, n = k => by[k] || 0;
  const done = n('completed'), bad = n('failed') + n('blocked') + n('interrupted'), finished = done + bad + n('canceled');
  $('kActive').textContent = int(o.tasks.active);
  $('kSlots').textContent = t('su {n} slot disponibili', {n: int(o.tasks.slots)});
  $('kQueued').textContent = int(n('queued'));
  $('kPaused').textContent = o.tasks.paused ? t('{n} in attesa di approvazione', {n: o.tasks.paused}) : t('nessuno in attesa di approvazione');
  $('kDone').textContent = int(done);
  $('kDoneRate').textContent = finished ? t('{n} % dei task terminati', {n: Math.round(done / finished * 100)}) : t('nessun task terminato');
  $('kBad').textContent = int(bad);
  $('kCanceled').textContent = t('{n} annullati', {n: int(n('canceled'))});
  const badge = $('activeBadge');
  badge.hidden = !o.tasks.active; badge.textContent = o.tasks.active;

  const b = o.budget, meter = $('ceilingMeter'), fill = meter.firstElementChild;
  if (b.ceiling > 0) {
    const pct = Math.min(100, b.cloud_used / b.ceiling * 100);
    $('ceilingText').textContent = t('{a} di {b}', {a: compact(b.cloud_used), b: compact(b.ceiling)});
    $('ceilingHint').textContent = t('Restano {n} token prima del limite del progetto.', {n: int(Math.max(0, b.ceiling - b.cloud_used))});
    fill.style.width = pct + '%';
    meter.className = 'meter' + (pct >= 100 ? ' over' : pct >= 80 ? ' warn' : '');
    meter.setAttribute('aria-valuenow', String(Math.round(pct)));
  } else {
    $('ceilingText').textContent = t('{n} · nessun limite', {n: compact(b.cloud_used)});
    $('ceilingHint').textContent = t('Il progetto non ha un limite cumulativo: impostalo nella sezione Impostazioni.');
    fill.style.width = '0'; meter.className = 'meter';
  }
  const facts = [[t('Budget per nuovo task'), t('{n} token', {n: int(b.task_budget)})]];
  // The Manager labels provider data in English.
  for (const c of o.credit || []) facts.push([LANG === 'it' ? c.label.replace('balance', 'saldo').replace('usage', 'consumi').replace('costs', 'costi').replace('rate limit', 'limite di velocità') : c.label, c.value]);
  if (!(o.credit || []).length) facts.push(['Provider', t('nessun dato ancora disponibile')]);
  $('credit').replaceChildren(...facts.flatMap(([k, v]) => [make('dt', '', k), make('dd', '', v)]));

  const sv = o.services, modes = {off:'disattivato', observe:'solo osservazione', prefetch:'consultazione anticipata', route:'instradamento attivo'};
  const decision = sv.decision_model;
  const items = [
    [t('Modello locale'), sv.local_model.running, sv.local_model.running ? t('in ascolto sulla porta {n}', {n: sv.local_model.port}) :
      sv.local_model.loading ? t('caricamento del modello in corso') :
      [t('server non avviato'), ...String(sv.local_model.status || '').split(' · ').slice(1)].join(' · ')],
    [t('d1-3B decisionale'), decision.mode !== 'off', [modes[decision.mode] ? t(modes[decision.mode]) : decision.mode, t('porta {n}', {n: decision.port}),
      ...(decision.mode === 'off' ? [] : [t(decision.running ? 'avviato dal Manager' : 'server esterno')])].join(' · ')],
    [t('Import documenti e OCR'), sv.document_import, sv.document_import ? t('in corso') : (sv.documents_status || t('fermo'))],
    [t('Solo modelli locali'), sv.local_only, sv.local_only ? t('attivo: nessuna richiesta cloud') : t('disattivato')],
    [t('Dashboard e API'), true, t('collegate a questo Manager')]
  ];
  $('services').replaceChildren(...items.map(([name, on, detail]) => {
    const li = make('li'), icon = make('span', 'status ' + (on ? 'good' : 'neutral'));
    icon.dataset.icon = on ? '●' : '○'; icon.setAttribute('aria-label', t(on ? 'attivo' : 'non attivo'));
    li.append(icon, make('b', '', name), make('span', 'detail', detail));
    return li;
  }));

  const agents = o.usage.agents || [], max = Math.max(1, ...agents.map(a => a.tokens));
  renderBars($('agentBars'), agents.map(a => ({name: agentName(a.agent), cls: 'ag-' + role(a.agent), value: a.tokens, sub: t('{n} richieste', {n: int(a.requests)}), max})));
  fillTable('agentTable', agents.map(a => [agentName(a.agent), int(a.requests), int(a.tokens), int(a.cloud_tokens)]));
  const providers = o.usage.providers || [], pmax = Math.max(1, ...providers.map(p => p.tokens));
  renderBars($('providerBars'), providers.map(p => ({name: p.provider, cls: 'ag-master', value: p.tokens, sub: p.without_usage ? t('{n} senza dati', {n: int(p.without_usage)}) : t('{n} richieste', {n: int(p.requests)}), max: pmax})));
  fillTable('providerTable', providers.map(p => [p.provider, int(p.requests), int(p.tokens), int(p.without_usage)]));
}
function renderBars(host, rows) {
  if (!rows.length) { host.replaceChildren(make('p', 'empty', t('Nessuna richiesta registrata.'))); return; }
  const old = new Map([...host.querySelectorAll('.bar-row')].map(r => [r.dataset.key, r]));
  host.replaceChildren(...rows.map(r => {
    const row = old.get(r.name) || (() => {
      const el = make('div', 'bar-row ' + r.cls); el.dataset.key = r.name;
      const name = make('span', 'bar-name'); name.append(make('i', 'swatch'), make('span', '', r.name));
      const track = make('div', 'bar-track'); track.append(make('div', 'bar-fill'));
      el.append(name, track, make('span', 'bar-value'));
      return el;
    })();
    row.querySelector('.bar-value').replaceChildren(document.createTextNode(compact(r.value)), make('small', '', r.sub));
    row.dataset.tip = `${r.name}\n${t('{n} token', {n: int(r.value)})} · ${r.sub}`;
    const fill = row.querySelector('.bar-fill');
    requestAnimationFrame(() => { fill.style.width = Math.max(r.value > 0 ? 1.5 : 0, r.value / r.max * 100) + '%'; });
    return row;
  }));
}
function fillTable(id, rows) {
  $(id).tBodies[0].replaceChildren(...rows.map(cells => { const tr = make('tr'); tr.append(...cells.map(c => make('td', '', c))); return tr; }));
}

/* ---------- task lists ---------- */
const LIVE = new Set(['queued', 'running', 'paused']), PROBLEM = new Set(['failed', 'blocked', 'interrupted']);
function taskItem(task) {
  const button = make('button', 'task-item');
  button.type = 'button';
  // A task is known by its title (recurring task name or first line of the assignment); the id stays in the details.
  const title = make('span', task.title ? 'title' : 'id', task.title || task.id.slice(0, 8));
  title.title = task.title ? task.id : '';
  title.append(make('small', '', '  ' + (task.role === 'AgentWiki' ? 'Wiki' : 'Master')));
  const meta = [t(task.origin === 'api' ? 'browser/API' : 'finestra Manager'), when(task.started_utc), task.title ? task.id.slice(0, 8) : ''];
  if (task.elapsed_ms) meta.push(seconds(task.elapsed_ms));
  if (task.tokens) meta.push(t('{n} token', {n: compact(task.tokens)}));
  button.append(title, statusBadge(make('span'), task.state), make('span', 'meta', meta.filter(Boolean).join(' · ')));
  button.setAttribute('aria-current', String(task.id === S.selected));
  button.onclick = () => { S.pinned = true; openTask(task.id); };
  return button;
}
function renderTaskLists() {
  const f = S.taskFilter;
  const shown = S.tasks.filter(t => !f || (f === 'live' ? LIVE.has(t.state) : f === 'problem' ? PROBLEM.has(t.state) : t.state === f));
  $('count').textContent = shown.length === S.tasks.length ? `(${S.tasks.length})` : t('({a} di {b})', {a: shown.length, b: S.tasks.length});
  $('taskList').replaceChildren(...(shown.length ? shown.map(taskItem) : [make('p', 'empty', t('Nessun task.'))]));
  $('recent').replaceChildren(...(S.tasks.length ? S.tasks.slice(0, 6).map(taskItem) : [make('p', 'empty', t('Nessun task nel progetto.'))]));
  const active = S.tasks.filter(t => LIVE.has(t.state)).length;
  $('activeBadge').hidden = !active; $('activeBadge').textContent = active;
}
$('taskFilter').onchange = e => { S.taskFilter = e.target.value; renderTaskLists(); };

/* ---------- task monitor ---------- */
function openTask(id) {
  S.selected = id;
  setTab('tasks');
  fillFromTask(id, true);
}

// The assignment form shows the assignment of the task you open, read from the task itself, so it always belongs to
// the open project and to that task. Text typed by the user is never replaced without asking.
const form = {dirty: false, loadedFor: ''};
$('markdown').oninput = $('expected').oninput = () => { form.dirty = true; };
$('clearAssignment').onclick = () => {
  $('markdown').value = ''; $('expected').value = ''; $('routing').value = '';
  form.dirty = false; $('assignmentSource').hidden = true; $('markdown').focus();
};
async function fillFromTask(id, explicit) {
  if (!id || form.loadedFor === id) return;
  if (form.dirty && $('markdown').value.trim() &&
      (!explicit || !confirm(t('Sostituire il testo che hai scritto con l\'incarico del task {id}?', {id: id.slice(0, 8)})))) return;
  form.loadedFor = id;
  const folder = S.folder, note = $('assignmentSource');
  try {
    const a = await request('/web/tasks/' + id + '/assignment');
    if (S.selected !== id || S.folder !== folder) return;
    note.hidden = false;
    if (!a.markdown) {
      note.firstElementChild.textContent = t(a.role === 'AgentWiki' ? 'Il task {id} è un aggiornamento della Wiki: non ha un incarico in Markdown.'
        : 'Il task {id} non ha un incarico in Markdown.', {id: id.slice(0, 8)});
      return;
    }
    $('markdown').value = a.markdown;
    $('expected').value = a.expected || '';
    $('routing').value = a.routing_mode || '';
    form.dirty = false;
    note.firstElementChild.textContent = t('Incarico del task {id}{source}. Modificalo se serve e premi Esegui per avviare un nuovo task.',
      {id: id.slice(0, 8), source: a.source === 'master' ? t(' (dal Markdown di AgentMaster)') : ''});
  } catch (e) {
    if (S.selected === id) { note.hidden = false; note.firstElementChild.textContent = t('Incarico del task {id} non disponibile: {error}', {id: id.slice(0, 8), error: e.message}); }
  }
}

// Final outcome of the task, with the actions that make sense from there.
const OUTCOMES = {
  completed: ['good', '✓', 'Task completato'], failed: ['critical', '✕', 'Task fallito'], blocked: ['serious', '▲', 'Task bloccato'],
  interrupted: ['serious', '↻', 'Task interrotto'], canceled: ['neutral', '⊘', 'Task annullato'], cancelled: ['neutral', '⊘', 'Task annullato'],
  paused: ['warning', '⏸', 'In attesa della tua approvazione']
};
function renderOutcome(task, state, elapsed, used, finishedNow) {
  const box = $('outcome'), o = OUTCOMES[state];
  box.hidden = !o;
  if (!o) { box.classList.remove('pop'); return; }
  const [tone, icon, title] = o;
  box.className = 'outcome ' + tone + (finishedNow && !reduceMotion ? ' pop' : '');
  box.querySelector('.outcome-icon').textContent = icon;
  box.querySelector('strong').textContent = t(title);
  let text = task.summary || task.reason || '';
  if (state === 'interrupted') text = t('Il Manager si è fermato prima della fine. Puoi riprenderlo dall\'ultimo passo salvato oppure riavviarlo da capo.');
  if (state === 'paused') text = t('Il Manager attende la tua approvazione prima di eseguire la prossima operazione. Usa "Approva e continua".');
  box.querySelector('p').textContent = text;
  const verdict = task.verdict === 'passed' ? t('verifica superata') : task.verdict === 'failed' ? t('verifica fallita') : '';
  box.querySelector('.outcome-meta').textContent = [seconds(elapsed), t('{n} token', {n: int(used)}), verdict].filter(v => v && v !== '—').join(' · ');
  $('resumeTask').hidden = !task.resumable;
  $('restartTask').hidden = !task.terminal || task.role === 'AgentWiki';
}
let titleTimer = 0;
function announce(state) {
  const o = OUTCOMES[state];
  if (!o) return;
  clearTimeout(titleTimer);
  document.title = `${o[1]} ${t(o[2])} · AgentSwarm Manager`;
  titleTimer = setTimeout(() => { document.title = 'AgentSwarm Manager'; }, 15000);
}

function renderTask(task, live) {
  const changed = task.id !== S.seenTask;
  const finishedNow = live && !changed && S.task && !S.task.terminal && task.terminal;
  if (changed) { S.seenTask = task.id; S.seenSeq = 0; S.spans.clear(); S.drawnTokens = ''; $('events').replaceChildren(); buildFlow(); fillFromTask(task.id, false); }
  S.task = task;
  const progress = task.progress || {}, events = task.events || [];
  // An interrupted task has no task.finished event: fall back to the last recorded event.
  const elapsed = task.elapsed_ms || progress.elapsed_ms || events.at(-1)?.elapsed_ms || 0;
  const shown = S.tasks.find(t => t.id === task.id);
  const state = shown?.state || task.state;
  $('taskId').textContent = task.id;
  $('taskTitle').textContent = (shown?.title || t(shown?.role === 'AgentWiki' ? 'Aggiornamento Wiki' : 'Task del Master')) +
    (progress.phase && !task.terminal ? ' · ' + (PHASES[progress.phase] ? t(PHASES[progress.phase]) : progress.phase) : '');
  statusBadge($('stateBadge'), state);
  $('cancel').hidden = !!task.terminal && state !== 'interrupted';
  $('resume').hidden = state !== 'paused';
  $('duration').textContent = seconds(elapsed);
  const used = task.tokens_used ?? (task.usage || []).reduce((s, u) => s + u.tokens, 0);
  $('tokens').textContent = int(used);
  const budget = task.token_budget, bm = $('budgetMeter');
  bm.hidden = !(budget > 0);
  if (budget > 0) {
    const pct = Math.min(100, used / budget * 100);
    bm.firstElementChild.style.width = pct + '%';
    bm.className = 'meter thin' + (pct >= 100 ? ' over' : pct >= 80 ? ' warn' : '');
    $('budgetText').textContent = t('budget {b} · restano {r}', {b: compact(budget), r: compact(Math.max(0, budget - used))});
  } else $('budgetText').textContent = '';
  $('requests').textContent = int((task.usage || []).reduce((s, u) => s + u.requests, 0));
  $('verdict').textContent = t(task.verdict === 'passed' ? '✓ Superata' : task.verdict === 'failed' ? '✕ Fallita' : task.terminal ? 'Non verificato' : 'In attesa');
  renderOutcome(task, state, elapsed, used, finishedNow);
  if (finishedNow) announce(state);

  updateFlow(task, events, live && !changed);
  renderStepper(task, events);
  renderTimeline(task, events, elapsed);
  renderTokens(task, events, elapsed);
  fillTable('usageTable', (task.usage || []).map(u => [agentName(u.agent), `${u.provider} · ${u.model || '—'}`, int(u.requests), int(u.tokens)]));
  if (!(task.usage || []).length) fillTable('usageTable', [[t('Nessuna richiesta'), '', '', '']]);
  $('result').textContent = task.summary || task.reason || t(task.terminal ? 'Nessun risultato disponibile.' : 'Il task è in corso.');
  const checks = [];
  if (task.verification_reason) checks.push(['', task.verification_reason]);
  for (const c of task.checks || []) checks.push([c.passed ? '✓' : '✕', [c.type, t(c.passed ? 'superata' : 'fallita'), c.reason].filter(Boolean).join(' · ')]);
  $('checks').replaceChildren(...checks.map(([icon, text]) => make('li', '', (icon ? icon + ' ' : '') + text)));
  renderEvents(events);
}

/* Flow diagram: Manager in the middle, one node per role around it. */
const NODES = {
  master:{x:360, y:48, label:'right'}, coder:{x:120, y:104, label:'below'}, inspector:{x:600, y:104, label:'below'},
  worker:{x:120, y:244, label:'below'}, wiki:{x:600, y:244, label:'below'}, flowchart:{x:270, y:288, label:'left'},
  condenser:{x:450, y:288, label:'right'}, manager:{x:360, y:168}
};
let flow = {};
function buildFlow() {
  const root = $('flow');
  root.replaceChildren(svg('title', {id: 'flowTitle'}));
  root.firstChild.textContent = t('Agenti del task e scambi con il Manager');
  const edges = svg('g', {}, root), nodes = svg('g', {}, root);
  flow = {root, edges: {}, nodes: {}, packets: svg('g', {}, root)};
  for (const [key, p] of Object.entries(NODES)) {
    if (key === 'manager') continue;
    flow.edges[key] = svg('line', {class: 'flow-edge', x1: NODES.manager.x, y1: NODES.manager.y, x2: p.x, y2: p.y}, edges);
  }
  for (const [key, p] of Object.entries(NODES)) {
    const g = svg('g', {class: 'flow-node idle ' + (key === 'manager' ? 'manager' : 'ag-' + key), transform: `translate(${p.x} ${p.y})`}, nodes);
    let label, sub;
    if (key === 'manager') {
      svg('rect', {x: -82, y: -30, width: 164, height: 60, rx: 14}, g);
      const gear = svg('text', {class: 'gear', x: -58, y: 7, 'text-anchor': 'middle', 'font-size': 20}, g); gear.textContent = '⚙';
      label = svg('text', {x: -38, y: -2}, g); label.textContent = 'Manager';
      sub = svg('text', {class: 'sub', x: -38, y: 15}, g); sub.textContent = t('permessi ed esecuzione');
    } else {
      const color = colorOf(key);
      svg('circle', {class: 'halo', r: 30, fill: color, opacity: 0}, g);
      svg('circle', {class: 'body', r: 26}, g);
      svg('circle', {class: 'ring', r: 26, stroke: color}, g);
      const initial = svg('text', {'text-anchor': 'middle', y: 5, 'font-size': 15}, g); initial.textContent = ROLES.find(r => r[0] === key)[2][0];
      label = svg('text', {}, g); sub = svg('text', {class: 'sub'}, g);
      const pos = p.label === 'right' ? {x: 36, y: -2, a: 'start'} : p.label === 'left' ? {x: -36, y: -2, a: 'end'} : {x: 0, y: 46, a: 'middle'};
      for (const [t, dy] of [[label, 0], [sub, 15]]) { t.setAttribute('x', pos.x); t.setAttribute('y', pos.y + dy); t.setAttribute('text-anchor', pos.a); }
      label.textContent = ROLES.find(r => r[0] === key)[2];
    }
    flow.nodes[key] = {g, sub};
  }
}
function updateFlow(task, events, animate) {
  if (!flow.root) buildFlow();
  const per = {};
  for (const u of task.usage || []) { const k = role(u.agent); per[k] ??= {req: 0, tok: 0, names: new Set()}; per[k].req += u.requests; per[k].tok += u.tokens; per[k].names.add(u.agent); }
  const seen = new Set(events.map(e => role(e.actor || '')));
  const activeRole = task.terminal ? '' : role(task.progress?.active_agent || '');
  for (const [key, node] of Object.entries(flow.nodes)) {
    const used = seen.has(key) || per[key];
    node.g.classList.toggle('idle', !used && key !== 'manager');
    node.g.classList.toggle('active', key === activeRole && key !== 'manager');
    node.g.querySelector('.halo')?.setAttribute('opacity', key === activeRole ? '0.5' : '0');
    if (key !== 'manager') {
      const p = per[key];
      node.sub.textContent = p ? `${p.names.size > 1 ? t('{n} agenti · ', {n: p.names.size}) : ''}${t('{n} rich. · {t} tok', {n: int(p.req), t: compact(p.tok)})}` : (used ? t('coinvolto') : '—');
      node.g.dataset.tip = `${ROLES.find(r => r[0] === key)[2]}\n${p ? t('{n} richieste al modello · {t} token', {n: int(p.req), t: int(p.tok)}) : t('nessuna richiesta al modello')}`;
      flow.edges[key].classList.toggle('used', !!used);
    }
  }
  const phase = task.progress?.phase || '';
  flow.nodes.manager.g.classList.toggle('working', !task.terminal && ['tool_execution', 'processing_result', 'building', 'fetching_document', 'review', 'handoff'].includes(phase));
  flow.nodes.manager.g.classList.remove('idle');
  const end = task.terminal ? OUTCOMES[S.tasks.find(t => t.id === task.id)?.state || task.state] : null;
  flow.nodes.manager.sub.textContent = end ? `${end[1]} ${t(STATES[S.tasks.find(t => t.id === task.id)?.state || task.state]?.[2] || end[2])}` : t('permessi ed esecuzione');
  // Animate what happened since the last refresh: requests and results travel through the Manager.
  const fresh = events.filter(e => e.seq > S.seenSeq);
  if (animate && !reduceMotion) {
    const moves = [];
    for (const e of fresh) {
      const a = role(e.actor || ''), d = e.detail || {}, r = d.recipient ? role(d.recipient) : '';
      if (e.type === 'api.started' && a !== 'manager') moves.push(['manager', a, a]);
      else if (e.type === 'api.finished' && a !== 'manager') moves.push([a, 'manager', a]);
      else if (e.type === 'task.delegated' && r) moves.push([a, 'manager', a], ['manager', r, a]);
      else if ((e.type === 'message.routed' || e.type === 'review.requested') && r) moves.push(['manager', r, a === 'manager' ? r : a]);
    }
    moves.slice(-8).forEach(([from, to, who], i) => setTimeout(() => packet(from, to, who), i * 260));
  }
}
function packet(from, to, who) {
  if (!flow.root || !NODES[from] || !NODES[to] || from === to) return;
  const a = NODES[from], b = NODES[to], dot = svg('circle', {class: 'packet', r: 6, fill: colorOf(who === 'manager' ? 'manager' : who), cx: a.x, cy: a.y}, flow.packets);
  const start = performance.now(), duration = 750;
  const step = now => {
    const t = Math.min(1, (now - start) / duration), k = t < .5 ? 2 * t * t : 1 - (-2 * t + 2) ** 2 / 2;
    dot.setAttribute('cx', a.x + (b.x - a.x) * k); dot.setAttribute('cy', a.y + (b.y - a.y) * k);
    if (t < 1) requestAnimationFrame(step); else dot.remove();
  };
  requestAnimationFrame(step);
}

/* Stepper: the stages this task went through, and the current one. */
const STEPS = [
  ['start', 'Avvio', t => t === 'task.started' || t === 'task.resumed'],
  ['model', 'Modello', t => t === 'api.started'],
  ['delegate', 'Deleghe', t => t === 'task.delegated'],
  ['tools', 'Strumenti', t => t.startsWith('tool.') || t.startsWith('file.') || t.startsWith('web.')],
  ['review', 'Revisione', t => t.startsWith('review.') && t !== 'review.skipped'],
  ['build', 'Compilazione', t => t.startsWith('build.')],
  ['end', 'Esito', t => t === 'task.finished']
];
const PHASE_STEP = {starting:'start', model_response:'model', processing_response:'model', local_decision:'model', handoff:'delegate',
  tool_execution:'tools', processing_result:'tools', fetching_document:'tools', review:'review', building:'build'};
function renderStepper(task, events) {
  const types = events.map(e => e.type), current = task.terminal ? 'end' : PHASE_STEP[task.progress?.phase] || '';
  const ok = ['completed'].includes(S.tasks.find(t => t.id === task.id)?.state || task.state);
  $('stepper').replaceChildren(...STEPS.map(([key, label, match]) => {
    const li = make('li', '', t(label));
    const done = types.some(match);
    if (key === 'end' && task.terminal) {
      li.className = ok ? 'ended' : 'failed';
      const end = OUTCOMES[S.tasks.find(t => t.id === task.id)?.state || task.state];
      const state = STATES[S.tasks.find(t => t.id === task.id)?.state || task.state];
      if (end) li.textContent = t(state?.[2] || end[2]);
    }
    else if (key === current) li.className = 'current';
    else if (done) li.className = 'done';
    if (key === current && !task.terminal) li.setAttribute('aria-current', 'step');
    return li;
  }));
}

/* Timeline: one lane per agent, a bar per model request, Manager operations on their own lane. */
function spansOf(events, end, terminal) {
  const open = new Map(), spans = [], marks = [];
  const lane = e => e.type.startsWith('api.') ? (e.actor || 'Manager') : 'Manager';
  for (const e of events) {
    const kind = e.type.split('.')[0], d = e.detail || {};
    if (e.type.endsWith('.started') && ['api', 'tool', 'build', 'web'].includes(kind)) {
      open.set(lane(e) + '|' + kind, e);
    } else if (e.type.endsWith('.finished') && ['api', 'tool', 'build', 'web'].includes(kind)) {
      const key = lane(e) + '|' + kind, s = open.get(key);
      if (s) { spans.push({lane: lane(e), kind, start: s.elapsed_ms, end: e.elapsed_ms, from: s, to: e, ok: d.ok !== false}); open.delete(key); }
    } else if (BAD.has(e.type) || e.type === 'task.completion_requested') {
      marks.push({lane: e.actor || 'Manager', at: e.elapsed_ms, e, good: e.type === 'task.completion_requested'});
    }
  }
  for (const [key, s] of open) spans.push({lane: key.split('|')[0], kind: key.split('|')[1], start: s.elapsed_ms, end: Math.max(s.elapsed_ms, end), from: s, running: !terminal, ok: true});
  return {spans, marks};
}
const KIND = {api: 'Richiesta al modello', tool: 'Operazione del Manager', build: 'Compilazione', web: 'Lettura pagina web'};
function niceStep(range, target) {
  const raw = range / target, mag = 10 ** Math.floor(Math.log10(raw)), n = raw / mag;
  return (n < 1.5 ? 1 : n < 3 ? 2 : n < 7 ? 5 : 10) * mag;
}
function renderTimeline(task, events, elapsed) {
  const host = $('timeline');
  const end = Math.max(elapsed || 0, events.at(-1)?.elapsed_ms || 0, 1);
  const {spans, marks} = spansOf(events, end, task.terminal);
  if (!spans.length && !marks.length) { host.replaceChildren(make('p', 'empty', t('Nessuna attività registrata.'))); return; }
  const order = a => { const i = ROLES.findIndex(r => r[0] === role(a)); return (a === 'Manager' ? 99 : i) * 100 + (parseInt(a.replace(/\D/g, '')) || 0); };
  const lanes = [...new Set([...spans.map(s => s.lane), ...marks.map(m => m.lane)])].sort((a, b) => order(a) - order(b));
  const W = 900, L = 128, R = 16, top = 8, row = 30, H = top + lanes.length * row + 26;
  const x = ms => L + (ms / end) * (W - L - R);
  const root = svg('svg', {viewBox: `0 0 ${W} ${H}`, role: 'img', 'aria-label': t('Attività degli agenti nel tempo')});
  const step = niceStep(end / 1000, 6) * 1000;
  for (let t = 0; t <= end + 1; t += step) {
    svg('line', {class: 'gridline', x1: x(t), x2: x(t), y1: top, y2: H - 22}, root);
    const label = svg('text', {x: x(t), y: H - 6, 'text-anchor': t === 0 ? 'start' : x(t) > W - R - 30 ? 'end' : 'middle'}, root); label.textContent = seconds(t);
  }
  svg('line', {class: 'axis', x1: L, x2: W - R, y1: H - 22, y2: H - 22}, root);
  lanes.forEach((name, i) => {
    const y = top + i * row;
    const sw = svg('rect', {x: 0, y: y + 9, width: 9, height: 9, rx: 2, fill: colorOf(role(name))}, root);
    sw.setAttribute('aria-hidden', 'true');
    const t = svg('text', {class: 'lane', x: 15, y: y + 18}, root); t.textContent = agentName(name);
  });
  for (const s of spans) {
    const i = lanes.indexOf(s.lane), y = top + i * row + 5, key = `${s.lane}|${s.kind}|${s.start}`;
    const w = Math.max(3, x(s.end) - x(s.start));
    const color = s.kind === 'api' ? colorOf(role(s.lane)) : colorOf('manager');
    const rect = svg('rect', {class: 'span' + (s.running ? ' running' : '') + (S.spans.has(key) || reduceMotion ? '' : ' grow'),
      x: x(s.start), y, width: w, height: row - 10, rx: 4, fill: color, tabindex: 0}, root);
    if (!s.ok) rect.setAttribute('fill-opacity', '.45');
    S.spans.add(key);
    const d = s.to?.detail || {}, f = s.from.detail || {};
    rect.dataset.tip = [`${agentName(s.lane)} · ${t(KIND[s.kind])}`, f.model || f.action || f.file || d.action || '',
      t('da {start} per {length}', {start: seconds(s.start), length: seconds(s.end - s.start)}) + (s.running ? t(' (in corso)') : ''),
      d.total_tokens ? t('{n} token', {n: int(d.total_tokens)}) : '', s.ok ? '' : t('✕ esito negativo')].filter(Boolean).join('\n');
  }
  for (const m of marks) {
    const i = lanes.indexOf(m.lane), y = top + i * row + row / 2;
    const c = svg('circle', {cx: x(m.at), cy: y, r: 6, fill: m.good ? 'var(--good)' : 'var(--critical)', stroke: 'var(--surface)', 'stroke-width': 2, tabindex: 0}, root);
    c.dataset.tip = `${m.good ? '✓' : '✕'} ${eventName(m.e.type)}\n${describe(m.e)}\n${t('a {t}', {t: seconds(m.at)})}`;
  }
  host.replaceChildren(root);
}

/* Cumulative tokens over the task, one series, crosshair tooltip. */
function renderTokens(task, events, elapsed) {
  const host = $('tokenChart');
  const points = [{t: 0, v: 0}];
  let total = 0;
  for (const e of events) if (e.type === 'api.finished' && e.detail?.total_tokens) { total += e.detail.total_tokens; points.push({t: e.elapsed_ms, v: total, e}); }
  if (points.length < 2) { host.replaceChildren(make('p', 'empty', t('Nessuna risposta del modello con dati di consumo.'))); return; }
  const end = Math.max(elapsed || 0, points.at(-1).t, 1);
  if (!task.terminal) points.push({t: end, v: total, tail: true});
  const W = 440, H = 190, L = 52, R = 12, T = 10, B = 24;
  const ymax = niceStep(total, 1) * Math.ceil(total / niceStep(total, 1));
  const x = t => L + t / end * (W - L - R), y = v => T + (1 - v / ymax) * (H - T - B);
  const root = svg('svg', {viewBox: `0 0 ${W} ${H}`, role: 'img', 'aria-label': t('Token cumulati: {n}', {n: int(total)})});
  for (let i = 0; i <= 4; i++) {
    const v = ymax * i / 4;
    svg('line', {class: i ? 'gridline' : 'axis', x1: L, x2: W - R, y1: y(v), y2: y(v)}, root);
    const t = svg('text', {x: L - 6, y: y(v) + 4, 'text-anchor': 'end'}, root); t.textContent = compact(v);
  }
  for (const t of [0, end]) { const lab = svg('text', {x: x(t), y: H - 6, 'text-anchor': t ? 'end' : 'start'}, root); lab.textContent = seconds(t); }
  let d = `M${x(0)} ${y(0)}`;
  for (const p of points.slice(1)) d += ` H${x(p.t)} V${y(p.v)}`;
  svg('path', {class: 'area', d: d + ` H${x(end)} V${y(0)} Z`}, root);
  const line = svg('path', {class: 'line', d: d + ` H${x(end)}`}, root);
  const last = points.filter(p => !p.tail).at(-1);
  svg('circle', {class: 'dot', cx: x(last.t), cy: y(last.v), r: 4}, root);
  const label = svg('text', {x: Math.min(W - R, x(last.t)), y: y(last.v) - 9, 'text-anchor': 'end'}, root); label.textContent = int(total);
  const cross = svg('line', {class: 'cross', y1: T, y2: H - B, visibility: 'hidden'}, root);
  const hover = svg('circle', {class: 'dot', r: 5, visibility: 'hidden'}, root);
  const hit = svg('rect', {class: 'hit', x: L, y: T, width: W - L - R, height: H - T - B}, root);
  hit.addEventListener('mousemove', ev => {
    const box = root.getBoundingClientRect(), t = ((ev.clientX - box.left) / box.width * W - L) / (W - L - R) * end;
    const p = points.filter(q => !q.tail && q.t <= t).at(-1) || points[0];
    cross.setAttribute('x1', x(p.t)); cross.setAttribute('x2', x(p.t)); cross.setAttribute('visibility', 'visible');
    hover.setAttribute('cx', x(p.t)); hover.setAttribute('cy', y(p.v)); hover.setAttribute('visibility', 'visible');
    hit.dataset.tip = p.e ? `${seconds(p.t)} · ${agentName(p.e.actor)}\n${window.t('+{n} token · totale {t}', {n: int(p.e.detail.total_tokens), t: int(p.v)})}` : t('Inizio del task');
    showTip(hit, ev.clientX, ev.clientY);
  });
  hit.addEventListener('mouseleave', () => { cross.setAttribute('visibility', 'hidden'); hover.setAttribute('visibility', 'hidden'); tip.hidden = true; });
  host.replaceChildren(root);
  if (S.drawnTokens !== task.id && !reduceMotion) {
    const len = line.getTotalLength();
    line.style.setProperty('--len', len);
    line.classList.add('draw');
  }
  S.drawnTokens = task.id;
}

/* Event log: appended as events arrive, filterable. */
function eventItem(e) {
  const li = make('li'), who = make('span', 'who ag-' + role(e.actor || ''));
  who.append(make('i', 'swatch'), document.createTextNode(agentName(e.actor || 'Manager')));
  const text = describe(e);
  li.append(make('time', '', seconds(e.elapsed_ms)), who, make('span', 'what', eventName(e.type) + (text ? ' — ' + text : '')));
  const d = e.detail || {};
  if (d.ok === false || BAD.has(e.type)) li.classList.add('bad');
  else if (e.type === 'task.completion_requested' || (e.type === 'build.finished' && d.ok) || e.type === 'review.approved') li.classList.add('good');
  li.dataset.group = li.classList.contains('bad') ? 'bad ' + eventGroup(e.type) : eventGroup(e.type);
  li.hidden = !!S.eventFilter && !li.dataset.group.split(' ').includes(S.eventFilter);
  return li;
}
function renderEvents(events) {
  const list = $('events'), atBottom = list.scrollTop + list.clientHeight >= list.scrollHeight - 4;
  const fresh = events.filter(e => e.seq > S.seenSeq), first = !list.childElementCount;
  for (const e of fresh) { const li = eventItem(e); if (!first) li.classList.add('new'); list.append(li); }
  if (fresh.length) S.seenSeq = fresh.at(-1).seq;
  $('eventCount').textContent = events.length ? t('({n} eventi)', {n: events.length}) : '';
  if (atBottom || first) list.scrollTop = list.scrollHeight;
}
for (const chip of document.querySelectorAll('.chip')) chip.onclick = () => {
  S.eventFilter = chip.dataset.filter;
  for (const c of document.querySelectorAll('.chip')) c.setAttribute('aria-pressed', String(c === chip));
  for (const li of $('events').children) li.hidden = !!S.eventFilter && !li.dataset.group.split(' ').includes(S.eventFilter);
};

for (const [button, action] of [['resume', 'continue'], ['cancel', 'cancel']]) {
  $(button).onclick = e => act(e.currentTarget, async () => {
    const id = S.selected;
    if (action === 'cancel' && !confirm(t('Annullare il task {id}?', {id: id.slice(0, 8)}))) return;
    await request('/tasks/' + id + '/' + action, 'POST');
    await refresh();
  });
}

$('resumeTask').onclick = e => act(e.currentTarget, async () => {
  const id = S.selected;
  if (!confirm(t('Riprendere il task {id} dall\'ultimo passo salvato?\nIl passo interrotto viene ripetuto: una richiesta al modello potrebbe essere già stata addebitata.', {id: id.slice(0, 8)}))) return;
  await request('/web/tasks/' + id + '/resume', 'POST');
  await refresh();
});
$('restartTask').onclick = e => act(e.currentTarget, async () => {
  const id = S.selected;
  const a = await request('/web/tasks/' + id + '/assignment');
  if (!a.markdown) throw Error(t('Questo task non ha un incarico da riavviare.'));
  if (!confirm(t('Avviare un nuovo task con lo stesso incarico del task {id}?', {id: id.slice(0, 8)}))) return;
  const body = {project: S.project, markdown: a.markdown, request_id: crypto.randomUUID(), save_assignment: false};
  if (a.expected) body.checks = [{type: 'summary_equals', expected: a.expected}];
  if (a.routing_mode) body.routing_mode = a.routing_mode;
  const result = await request('/tasks', 'POST', body);
  S.selected = result.id;
  form.loadedFor = result.id; form.dirty = false;
  await refresh();
});

/* ---------- new assignment ---------- */
let submitting = false;
$('assignment').onsubmit = async e => {
  e.preventDefault();
  if (submitting || !S.project) return;
  submitting = true;
  await act($('run'), async () => {
    const body = {project: S.project, markdown: $('markdown').value};
    if (!body.markdown.trim()) throw Error(t('Scrivi l\'incarico.'));
    if ($('expected').value) body.checks = [{type: 'summary_equals', expected: $('expected').value}];
    if ($('routing').value) body.routing_mode = $('routing').value;
    const signature = JSON.stringify(body);
    if (S.pending?.signature !== signature) S.pending = {signature, id: crypto.randomUUID()};
    const result = await request('/tasks', 'POST', {...body, request_id: S.pending.id, save_assignment: $('saveAssignment').checked});
    S.selected = result.id; S.pending = null;
    form.loadedFor = result.id; form.dirty = false;
    $('assignmentSource').hidden = false;
    $('assignmentSource').firstElementChild.textContent = t('Incarico del task {id}, appena avviato.', {id: result.id.slice(0, 8)});
    if (result.assignment_saved === false) message(t('Task avviato, ma l\'incarico non è stato salvato nel Markdown di AgentMaster: {error}', {error: result.assignment_error}));
    await refresh();
  });
  submitting = false;
};

/* ---------- recurring tasks ---------- */
S.schedules = []; S.lastSchedules = 0;
function scheduleForm(s) {
  $('scheduleId').value = s?.id || '';
  $('scheduleName').value = s?.name || '';
  const every = s?.every_minutes || 1440, unit = every % 1440 === 0 ? 1440 : every % 60 === 0 ? 60 : 1;
  $('scheduleUnit').value = String(unit); $('scheduleEvery').value = every / unit;
  // The next run is shown in local time; left unchanged on save, the schedule keeps its own.
  const next = s?.next_run ? new Date(s.next_run) : null;
  $('scheduleStart').value = next ? new Date(next - next.getTimezoneOffset() * 60000).toISOString().slice(0, 16) : '';
  $('scheduleStart').dataset.loaded = $('scheduleStart').value;
  $('scheduleBudget').value = s?.token_budget || 0;
  $('scheduleMarkdown').value = s?.markdown || '';
  $('scheduleAgent').value = s?.agent === 'AgentWiki' ? 'AgentWiki' : 'AgentMaster';
  $('scheduleEnabled').checked = s ? s.enabled : true;
  $('scheduleSave').textContent = t(s ? 'Salva modifiche' : 'Salva task ciclico');
}
function interval(minutes) {
  if (minutes % 1440 === 0) return minutes === 1440 ? t('giorno') : t('{n} giorni', {n: minutes / 1440});
  if (minutes % 60 === 0) return minutes === 60 ? t('ora') : t('{n} ore', {n: minutes / 60});
  return t('{n} min', {n: minutes});
}
function renderSchedules() {
  const list = $('scheduleList');
  list.replaceChildren();
  $('scheduleCount').textContent = S.schedules.length ? '(' + S.schedules.length + ')' : '';
  for (const s of S.schedules) {
    const item = make('div', 'schedule-item' + (s.enabled ? '' : ' off'));
    const head = make('div', 'row wrap');
    head.append(make('strong', '', s.name), make('small', 'hint', t(s.enabled ? 'attivo' : 'sospeso')));
    if (s.agent === 'AgentWiki') head.append(make('small', 'hint', t('ricerca web per la Wiki')));
    const info = make('p', 'hint', [t('ogni {n}', {n: interval(s.every_minutes)}),
      s.enabled ? t('prossimo {t}', {t: when(s.next_run)}) : '', s.last_run ? t('ultimo {t}', {t: when(s.last_run)}) : '',
      s.last_outcome || ''].filter(Boolean).join(' · '));
    const actions = make('div', 'row');
    const run = make('button', 'link', t('Esegui ora')), edit = make('button', 'link', t('Modifica')), remove = make('button', 'link', t('Elimina'));
    run.type = edit.type = remove.type = 'button';
    run.onclick = () => act(run, async () => {
      const result = await request('/web/schedules/run', 'POST', {project: S.project, id: s.id});
      S.selected = result.task_id; S.lastSchedules = 0; await refresh();
    });
    edit.onclick = () => { scheduleForm(s); $('scheduleName').focus(); };
    remove.onclick = () => act(remove, async () => {
      if (!confirm(t('Eliminare il task ciclico "{name}"? I task già avviati restano.', {name: s.name}))) return;
      await request('/web/schedules/delete', 'POST', {project: S.project, id: s.id});
      if ($('scheduleId').value === s.id) scheduleForm(null);
      S.lastSchedules = 0; await refresh();
    });
    actions.append(run, edit, remove);
    item.append(head, info, actions);
    list.append(item);
  }
}
$('scheduleNew').onclick = () => scheduleForm(null);
$('scheduleForm').onsubmit = e => {
  e.preventDefault();
  act($('scheduleSave'), async () => {
    const body = {project: S.project, name: $('scheduleName').value, markdown: $('scheduleMarkdown').value,
      every_minutes: Number($('scheduleEvery').value) * Number($('scheduleUnit').value),
      enabled: $('scheduleEnabled').checked, token_budget: Number($('scheduleBudget').value) || 0,
      agent: $('scheduleAgent').value};
    if ($('scheduleId').value) body.id = $('scheduleId').value;
    const start = $('scheduleStart').value;
    if (!body.id || start !== $('scheduleStart').dataset.loaded) body.start = start;
    await request('/web/schedules', 'PUT', body);
    scheduleForm(null);
    notice(t('Task ciclico salvato.'));
    S.lastSchedules = 0; await refresh();
  });
};

/* ---------- decision profiles ---------- */
// The profiles of DECISIONI.json (DecisionProfilesPage.cpp has the same page in the Manager): list, form, decide per agent, test.
S.decisions = null; S.decCurrent = -1;
function linesToObject(text) {
  const out = {}; let last = '';
  for (const line of text.split('\n')) {
    const m = /^\s*([A-Za-z][A-Za-z0-9_]*)\s*:\s?(.*)$/.exec(line);
    if (m) { last = m[1]; out[last] = m[2].trim(); }
    else if (last && line.trim()) out[last] += '\n' + line.trim();
  }
  return out;
}
const objectToLines = o => Object.entries(o || {}).map(([k, v]) => k + ': ' + v).join('\n');
function decisionForm(p) {
  $('decFields').disabled = $('decTestFields').disabled = !p;
  p = p || {};
  const out = p.output || {};
  $('decId').value = p.id || ''; $('decDescription').value = p.description || '';
  for (const box of $('decProfileAgents').querySelectorAll('input')) box.checked = (p.agents || []).includes(box.value);
  $('decInputs').value = objectToLines(p.inputs);
  $('decForEach').checked = !!p.for_each; $('decFilter').value = p.for_each?.wiki_notes || '';
  $('decState').value = p.state || ''; $('decQuestion').value = p.question || '';
  $('decOptions').value = objectToLines(p.options);
  $('decShow').checked = out.show !== false; $('decScore').value = (out.score || []).join(', ');
  $('decMin').value = out.min_score || 0; $('decTop').value = out.top || 0; $('decRecord').value = out.record || '';
  $('decSample').value = Object.keys(p.inputs || {}).map(k => k + ': ').join('\n');
  $('decResult').textContent = '';
  decisionPlaceholders();
}
function decisionFromForm() {
  const p = {id: $('decId').value.trim(), state: $('decState').value, question: $('decQuestion').value.trim(),
    options: linesToObject($('decOptions').value),
    agents: [...$('decProfileAgents').querySelectorAll('input:checked')].map(b => b.value)};
  if ($('decDescription').value.trim()) p.description = $('decDescription').value.trim();
  const inputs = linesToObject($('decInputs').value);
  if (Object.keys(inputs).length) p.inputs = inputs;
  if ($('decForEach').checked) p.for_each = {wiki_notes: $('decFilter').value};
  const out = {show: $('decShow').checked};
  const score = $('decScore').value.split(',').map(s => s.trim()).filter(Boolean);
  if (score.length) out.score = score;
  if (Number($('decMin').value) > 0) out.min_score = Number($('decMin').value);
  if (Number($('decTop').value) > 0) out.top = Number($('decTop').value);
  if ($('decRecord').value.trim()) out.record = $('decRecord').value.trim();
  p.output = out;
  return p;
}
function decisionStore() {
  if (S.decisions && S.decCurrent >= 0 && S.decCurrent < S.decisions.profiles.length) S.decisions.profiles[S.decCurrent] = decisionFromForm();
}
function decisionPlaceholders() {
  const box = $('decPlaceholders'); box.replaceChildren();
  const names = [...Object.keys(linesToObject($('decInputs').value)).map(k => '{{' + k + '}}'),
    '{{note.title}}', '{{note.section:Attività}}', '{{note.section:Dipendenze}}', '{{file TaskFiles/nome.md}}'];
  for (const text of names) {
    const b = make('button', 'link', text); b.type = 'button';
    b.onclick = () => { const s = $('decState'), at = s.selectionStart ?? s.value.length; s.setRangeText(text, at, s.selectionEnd ?? at, 'end'); s.focus(); };
    box.append(b);
  }
}
function renderDecisions() {
  const d = S.decisions; if (!d) return;
  $('decFileError').hidden = !d.error; $('decFileError').textContent = d.error ? t('DECISIONI.json non è valido: {error}', {error: d.error}) : '';
  const list = $('decList'); list.replaceChildren();
  d.profiles.forEach((p, i) => {
    const item = make('div', 'schedule-item' + (i === S.decCurrent ? ' selected' : ''));
    item.tabIndex = 0; item.setAttribute('role', 'button');
    item.append(make('strong', '', p.id || t('(senza id)')), make('p', 'hint', [p.description, p.for_each ? t('una domanda per nota') : '',
      (p.agents || []).map(agentName).join(', ')].filter(Boolean).join(' · ')));
    item.onclick = item.onkeydown = e => {
      if (e.type === 'keydown' && e.key !== 'Enter') return;
      decisionStore(); S.decCurrent = i; decisionForm(p); renderDecisions();
    };
    list.append(item);
  });
  if (!d.profiles.length) list.append(make('p', 'hint', t('Nessun profilo: il progetto non ha ancora DECISIONI.json.')));
  const agents = $('decAgents');
  if (!agents.childElementCount || agents.dataset.for !== S.project) {
    agents.replaceChildren(); agents.dataset.for = S.project;
    const profileAgents = $('decProfileAgents'); profileAgents.replaceChildren();
    for (const a of d.agents) {
      const label = make('label', 'switch'), box = make('input'); box.type = 'checkbox'; box.value = a;
      box.onchange = () => act(null, async () => {
        try {
          const r = await request('/web/decisions/agents', 'PUT', {project: S.project, agent: a, enabled: box.checked});
          S.decisions.decide_agents = r.decide_agents;
        } catch (e) { box.checked = !box.checked; throw e; }
      });
      label.append(box, make('span', '', agentName(a))); agents.append(label);
      const own = make('label', 'check'), check = make('input'); check.type = 'checkbox'; check.value = a;
      own.append(check, ' ' + agentName(a)); profileAgents.append(own);
    }
  }
  for (const box of agents.querySelectorAll('input')) box.checked = d.decide_agents.includes(box.value);
}
async function loadDecisions() {
  if (!S.bearer || !S.project) return;
  const project = S.project;
  await act(null, async () => {
    const data = await request('/web/decisions');
    if (project !== S.project) return;
    S.decisions = data;
    S.decCurrent = S.decisions.profiles.length ? 0 : -1;
    renderDecisions();
    decisionForm(S.decisions.profiles[S.decCurrent] || null);
    renderDecisions();
  });
}
$('decInputs').oninput = decisionPlaceholders;
$('decNew').onclick = () => {
  if (!S.decisions) return;
  decisionStore();
  S.decisions.profiles.push({id: 'profilo_' + (S.decisions.profiles.length + 1), agents: ['AgentMaster'], state: '', question: '',
    options: {yes: 'Yes.', no: 'No.'}, output: {show: true}});
  S.decCurrent = S.decisions.profiles.length - 1; decisionForm(S.decisions.profiles[S.decCurrent]); renderDecisions(); $('decId').focus();
};
$('decCopy').onclick = () => {
  if (!S.decisions || S.decCurrent < 0) return;
  decisionStore();
  const copy = structuredClone(S.decisions.profiles[S.decCurrent]); copy.id += '_copia';
  S.decisions.profiles.push(copy); S.decCurrent = S.decisions.profiles.length - 1; decisionForm(copy); renderDecisions();
};
$('decDelete').onclick = () => {
  if (!S.decisions || S.decCurrent < 0) return;
  const p = S.decisions.profiles[S.decCurrent];
  if (!confirm(t('Eliminare il profilo "{id}"? Viene tolto da DECISIONI.json quando salvi.', {id: p.id}))) return;
  S.decisions.profiles.splice(S.decCurrent, 1);
  S.decCurrent = Math.min(S.decCurrent, S.decisions.profiles.length - 1);
  decisionForm(S.decisions.profiles[S.decCurrent] || null); renderDecisions();
};
$('decForm').onsubmit = e => {
  e.preventDefault();
  act($('decSave'), async () => {
    decisionStore();
    const saved = await request('/web/decisions', 'PUT', {project: S.project, profiles: S.decisions.profiles});
    S.decisions = saved; renderDecisions();
    $('decSaved').textContent = t('Profili salvati: valgono per i task avviati da adesso.'); $('decSaved').hidden = false;
    setTimeout(() => { $('decSaved').hidden = true; }, 5000);
  });
};
$('decTestForm').onsubmit = e => {
  e.preventDefault();
  act($('decTest'), async () => {
    $('decResult').textContent = t('Chiedo al modello locale…');
    try {
      const r = await request('/web/decisions/test', 'POST', {project: S.project, profile: decisionFromForm(), input: linesToObject($('decSample').value)});
      $('decResult').textContent = r.report;
    } catch (err) { $('decResult').textContent = t('Prova non riuscita: {error}', {error: err.message}); }
  });
};

/* ---------- flow ---------- */
// The project flow (docs/FlowChartAgent_Progetto.md, section 9): layered graph, node panel, approval and answers.
const FLOW_STATES = {
  pending:['○', 'In attesa', '--ink-3'], in_corso:['▶', 'In corso', '--accent'],
  open:['▶', 'Aperto: riprende con il prossimo task', '--accent'], closed:['✓', 'Chiuso', '--good'],
  retry:['↻', 'Da ritentare', '--serious'], blocked:['⛔', 'Bloccato: il flusso va rivisto', '--critical'],
  waiting_user:['✋', 'Attende la tua risposta', '--warning'], answered:['↪', 'Risposta data: vale con il prossimo task', '--accent']
};
const FLOW_TYPES = {lavoro:'Lavoro', per_ogni:'Per ogni', revisione:'Revisione', fine:'Fine'};
function flowState(data, id) {
  const s = data.states?.[id] || {};
  let key = s.state || 'pending';
  if (key === 'in_corso') key = data.task_running ? 'in_corso' : 'open';
  if (key === 'pending' && s.attempts > 0) key = 'retry';
  if (key === 'waiting_user' && data.questions?.[id] && data.questions[id].answer != null) key = 'answered';
  return {key, attempts: s.attempts || 0, summary: s.summary || '', written: s.written || [], utc: s.utc || '', task: s.task_id || ''};
}
function flowExecutor(node) {
  if (node.type === 'revisione') return node.reviewer === 'utente' ? t('Utente') : agentName(node.reviewer || 'AgentInspector');
  if (node.type === 'fine') return 'Manager';
  return agentName(node.executor || 'AgentMaster');
}
function flowSwatch(node) {
  if (node.type === 'revisione') return node.reviewer === 'utente' ? 'var(--warning)' : colorOf('inspector');
  if (node.type === 'fine') return colorOf('manager');
  return colorOf(role(node.executor || 'AgentMaster'));
}
function clauseText(clause) {
  const [name, v] = Object.entries(clause)[0] || ['', ''];
  const range = r => r.min != null && r.max != null ? `${int(r.min)}–${int(r.max)}` : r.min != null ? t('almeno {n}', {n: int(r.min)}) : t('al massimo {n}', {n: int(r.max)});
  switch (name) {
    case 'exists': return t('{v} esiste', {v});
    case 'chars': return t('{file}: {range} caratteri{title}', {file: v.file, range: range(v), title: v.exclude_title ? t(' senza titolo') : ''});
    case 'contains': return t('{file} contiene «{text}»', v);
    case 'not_contains': return t('{file} non contiene «{text}»', v);
    case 'count': return t('file {glob}: {count}', {glob: v.glob, count: v.equals != null ? t('esattamente {n}', {n: int(v.equals)}) : range(v)});
    case 'tool_exit': return t('{tool} termina con codice {code}', v);
    case 'output_contains': return t('{tool} stampa «{text}»', v);
    case 'summary_equals': return t('risposta finale esattamente «{v}»', {v});
    case 'review': return t('revisione dell\'Inspector: {criteria}{score}', {criteria: v.criteria, score: v.min_score != null ? t(' (almeno {n})', {n: v.min_score}) : ''});
    case 'approval': return t('approvazione dell\'utente: {v}', {v});
    default: return name;
  }
}

function flowWaiting(data) {
  const questions = Object.entries(data.questions || {}).filter(([id, q]) => q.answer == null && data.states?.[id]?.state === 'waiting_user');
  return {approval: data.record?.approval === 'pending', questions};
}

function renderFlow(data) {
  S.flow = data;
  const waiting = data.exists ? flowWaiting(data) : {approval: false, questions: []};
  const count = (waiting.approval ? 1 : 0) + waiting.questions.length;
  $('flowBadge').hidden = !count; $('flowBadge').textContent = count ? '✋ ' + count : '';
  if (S.tab !== 'flusso') return;
  const signature = JSON.stringify([data, S.flowNode]);
  if (signature === S.flowSignature) return;
  S.flowSignature = signature;
  $('flowEmpty').hidden = !!data.exists; $('flowBody').hidden = !data.exists;
  if (!data.exists) {
    $('flowEmptyText').textContent = t(data.flow_mode
      ? 'Il primo task in modalità Flusso chiede a FlowChartAgent di scrivere il flusso dall\'incarico.'
      : 'Attiva la modalità Flusso nelle Impostazioni: il primo task chiederà a FlowChartAgent di scrivere il flusso.');
    return;
  }
  const flow = data.flow || {}, record = data.record || {};
  const nodes = data.nodes || [], byId = Object.fromEntries(nodes.map(n => [n.id, n]));
  const work = nodes.filter(n => n.type !== 'per_ogni');
  const closed = work.filter(n => data.states?.[n.id]?.state === 'closed').length;
  const author = record.author === 'utente' ? t('scritta da te') : record.author ? t('scritta da {who}', {who: agentName(record.author)}) : t('già presente nel progetto');
  $('flowRevision').textContent = t('Revisione {n} · {author}{when}', {n: data.revision, author, when: record.utc ? ' · ' + when(record.utc) : ''});
  $('flowName').textContent = flow.title || t('Flusso del progetto');
  $('flowGoal').textContent = flow.goal || '';
  $('flowClosed').textContent = t('{a} di {b}', {a: closed, b: work.length});
  $('flowBar').style.width = (work.length ? 100 * closed / work.length : 0) + '%';
  $('flowTokens').textContent = compact(data.usage?.tokens || 0);
  $('flowTasks').textContent = data.usage?.tasks ? t(data.usage.tasks === 1 ? '1 task' : '{n} task', {n: int(data.usage.tasks)}) : '';

  const complete = work.length > 0 && closed === work.length;
  const status = $('flowStatus');
  let text = '', cls = 'flow-status';
  if (!data.valid) { text = t('Il flusso non è valido: {issue}. Correggilo con Modifica JSON o chiedi una revisione.', {issue: (data.issues?.[0] || '').replace(/^- /, '')}); cls += ' bad'; }
  else if (waiting.approval) { text = t('Il flusso attende la tua approvazione: controlla i nodi, poi approvalo o chiedi una revisione. Dopo l\'approvazione, continua il flusso.'); cls += ' wait'; }
  else if (waiting.questions.length) { const [id, q] = waiting.questions[0]; text = t('Il nodo «{node}» attende la tua risposta: {question}', {node: byId[id]?.title || id, question: q.question}); cls += ' wait'; }
  else if (!data.task_running && Object.entries(data.questions || {}).some(([id, q]) => q.answer != null && data.states?.[id]?.state === 'waiting_user'))
    text = t('Risposta registrata: il flusso la usa con il prossimo task. Avvialo con «Continua il flusso».');
  else if (!data.task_running && record.approval === 'approved') text = t('Flusso approvato: parte con il prossimo task. Avvialo con «Continua il flusso».');
  else if (data.revision_requested) text = t('Revisione chiesta: «{reason}». FlowChartAgent la scrive all\'avvio del prossimo task.', {reason: data.revision_requested.reason});
  else if (data.task_running) text = t('Un task sta eseguendo il progetto.');
  else if (complete) text = t('Flusso completato.');
  else if (nodes.some(n => data.states?.[n.id]?.state === 'blocked')) { text = t('Un nodo è bloccato: il prossimo task chiede a FlowChartAgent di rivedere il flusso.'); cls += ' bad'; }
  else text = t('Il flusso è fermo: riprende dal primo nodo aperto con il prossimo task.');
  status.textContent = text; status.className = cls;
  $('flowApprove').hidden = !waiting.approval;
  $('flowContinue').hidden = data.task_running || complete || waiting.approval || waiting.questions.length > 0 || !data.valid;
  $('flowEdit').disabled = data.task_running;

  // Default selection: what needs the user, then the open node, then the first node not closed.
  if (!byId[S.flowNode]) {
    const pick = waiting.questions[0]?.[0] || nodes.find(n => n.type !== 'per_ogni' && ['in_corso', 'blocked'].includes(data.states?.[n.id]?.state))?.id
      || work.find(n => data.states?.[n.id]?.state !== 'closed')?.id || work[0]?.id;
    S.flowNode = pick || '';
  }
  drawFlow(data, byId);
  fillTable('flowTable', work.map(n => { const s = flowState(data, n.id); return [n.title || n.id, t(FLOW_STATES[s.key][1]), int(s.attempts), flowExecutor(n)]; }));
  renderFlowPanel(data, byId[S.flowNode]);
  $('flowLegend').replaceChildren(...Object.values(FLOW_STATES).filter((s, i, all) => all.findIndex(o => o[0] === s[0]) === i).map(([icon, label, color]) => {
    const span = make('span', '', t(label).split(':')[0]); span.dataset.icon = icon; span.style.setProperty('--swatch', `var(${color})`); return span;
  }), make('span', '', t('▌ colore della barra: esecutore')), make('span', '', t('⤺ tratteggio: si torna indietro se la revisione non passa')));
}

function drawFlow(data, byId) {
  const W = 200, H = 64, CW = 160, GAP = 18, LAYER = 104, PAD = 20, PER_ROW = 6, SIDE = 80;
  const top = (data.flow?.nodes || []).map(n => ({...n, children: (data.nodes || []).filter(c => c.parent === n.id)}));
  const layer = {};
  for (const n of top) layer[n.id] = Math.max(0, ...(n.after || []).map(a => (layer[a] ?? -1) + 1));
  const rows = [];
  for (const n of top) (rows[layer[n.id]] ??= []).push(n);
  const groupRows = n => Math.ceil(n.children.length / PER_ROW);
  const widthOf = n => n.type === 'per_ogni' ? Math.min(n.children.length, PER_ROW) * (CW + GAP) - GAP + 32 : W;
  const heightOf = n => n.type === 'per_ogni' ? 40 + groupRows(n) * (H + GAP) : H;
  const rowWidth = r => r.reduce((s, n) => s + widthOf(n), 0) + (r.length - 1) * 40;
  const width = Math.max(320, ...rows.map(rowWidth)) + 2 * PAD + SIDE;
  const pos = {};
  let y = PAD;
  for (const r of rows) {
    if (!r) continue;
    let x = PAD + (width - 2 * PAD - SIDE - rowWidth(r)) / 2;
    const tallest = Math.max(...r.map(heightOf));
    for (const n of r) { pos[n.id] = {x, y: y + (tallest - heightOf(n)) / 2, w: widthOf(n), h: heightOf(n)}; x += widthOf(n) + 40; }
    y += tallest + LAYER - H;
  }
  const height = y - (LAYER - H) + PAD;
  const root = svg('svg', {width, height, viewBox: `0 0 ${width} ${height}`, role: 'group', 'aria-label': t('Grafo del flusso')});
  const defs = svg('defs', {}, root);
  for (const [id, color] of [['flowArrow', 'var(--line-strong)'], ['flowArrowFail', 'var(--serious)']]) {
    const marker = svg('marker', {id, viewBox: '0 0 10 10', refX: 9, refY: 5, markerWidth: 7, markerHeight: 7, orient: 'auto'}, defs);
    svg('path', {d: 'M0 0L10 5L0 10z', fill: color}, marker);
  }
  const edges = svg('g', {}, root), layerNodes = svg('g', {}, root);
  for (const n of top) for (const a of n.after || []) {
    const s = pos[a], t = pos[n.id];
    if (!s || !t) continue;
    const x1 = s.x + s.w / 2, y1 = s.y + s.h, x2 = t.x + t.w / 2, y2 = t.y - 2, m = (y1 + y2) / 2;
    svg('path', {class: 'edge', d: `M${x1} ${y1}C${x1} ${m} ${x2} ${m} ${x2} ${y2}`, 'marker-end': 'url(#flowArrow)'}, edges);
  }
  for (const n of top) if (n.on_fail && pos[n.on_fail]) {
    const s = pos[n.id], t = pos[n.on_fail], x1 = s.x + s.w, y1 = s.y + s.h / 2, x2 = t.x + t.w, y2 = t.y + t.h / 2;
    const bx = Math.max(x1, x2) + SIDE - 16;
    svg('path', {class: 'fail', d: `M${x1} ${y1}C${bx} ${y1} ${bx} ${y2} ${x2 + 2} ${y2}`, 'marker-end': 'url(#flowArrowFail)'}, edges);
  }
  const drawNode = (n, x, y, w) => {
    const s = flowState(data, n.id), [icon, label, color] = FLOW_STATES[s.key];
    const g = svg('g', {class: `node ${s.key}${n.id === S.flowNode ? ' sel' : ''}`, tabindex: 0, role: 'button',
      'aria-label': `${n.title || n.id}: ${t(label)}`, 'aria-pressed': String(n.id === S.flowNode)}, layerNodes);
    svg('rect', {class: 'box', x, y, width: w, height: H, rx: 8}, g);
    svg('rect', {x: x + 1.5, y: y + 1.5, width: 5, height: H - 3, rx: 2.5, fill: flowSwatch(n)}, g);
    const title = svg('text', {x: x + 16, y: y + 25}, g);
    const room = Math.floor((w - 52) / 7.2);
    title.textContent = (n.title || n.id).length > room ? (n.title || n.id).slice(0, room - 1) + '…' : (n.title || n.id);
    const sub = svg('text', {x: x + 16, y: y + 45, class: 'sub'}, g);
    sub.textContent = `${FLOW_TYPES[n.type] ? t(FLOW_TYPES[n.type]) : n.type} · ${flowExecutor(n)}`;
    const badge = svg('text', {x: x + w - 10, y: y + 25, 'text-anchor': 'end', class: 'badge-text', fill: `var(${color})`}, g);
    badge.textContent = icon + (s.attempts > 1 || s.key === 'retry' ? ' ' + s.attempts : '');
    const choose = () => { S.flowNode = n.id; S.flowSignature = ''; renderFlow(S.flow); document.querySelector(`.flow-graph [data-node="${CSS.escape(n.id)}"]`)?.focus(); };
    g.dataset.node = n.id;
    g.addEventListener('click', choose);
    g.addEventListener('keydown', e => { if (e.key === 'Enter' || e.key === ' ') { e.preventDefault(); choose(); } });
  };
  for (const n of top) {
    const p = pos[n.id];
    if (n.type !== 'per_ogni') { drawNode(byId[n.id] || n, p.x, p.y, p.w); continue; }
    svg('rect', {class: 'grp', x: p.x, y: p.y, width: p.w, height: p.h, rx: 10}, layerNodes);
    const label = svg('text', {x: p.x + 14, y: p.y + 24, class: 'grplabel'}, layerNodes);
    label.textContent = t('{title} · {n} ripetizioni{seq}', {title: n.title || n.id, n: n.children.length, seq: n.sequential ? t(' in sequenza') : ''});
    n.children.forEach((c, i) => {
      const x = p.x + 16 + (i % PER_ROW) * (CW + GAP), cy = p.y + 36 + Math.floor(i / PER_ROW) * (H + GAP);
      drawNode(c, x, cy, CW);
      if (n.sequential && i % PER_ROW) svg('path', {class: 'edge', d: `M${x - GAP} ${cy + H / 2}L${x - 2} ${cy + H / 2}`, 'marker-end': 'url(#flowArrow)'}, edges);
    });
  }
  $('flowGraph').replaceChildren(root);
}

function renderFlowPanel(data, node) {
  const panel = $('flowPanel');
  if (!node) { panel.replaceChildren(make('p', 'empty', t('Scegli un nodo nel grafo.'))); return; }
  const s = flowState(data, node.id), [icon, label, color] = FLOW_STATES[s.key];
  const head = make('h2', '', node.title || node.id);
  const state = make('p', 'node-state', t(label) + (s.attempts ? t(' · tentativi {a} di {b}', {a: s.attempts, b: node.max_attempts || 3}) : ''));
  state.dataset.icon = icon; state.style.setProperty('--swatch', `var(${color})`);
  const parts = [head, state];
  const q = data.questions?.[node.id];
  if (q && (s.key === 'waiting_user' || s.key === 'answered')) {
    const box = make('div', 'question');
    box.append(make('p', '', t(q.kind === 'review' ? 'Revisione affidata a te' : 'Approvazione richiesta')), make('div', 'small', q.question));
    if (q.answer == null) {
      const area = make('textarea'); area.rows = 3; area.maxLength = 2000; area.placeholder = t('Commento (obbligatorio se non approvi)');
      area.setAttribute('aria-label', t('Commento per il nodo {node}', {node: node.title || node.id}));
      const yes = make('button', 'primary', t('Approva')), no = make('button', 'danger', t('Non approvare'));
      yes.type = no.type = 'button';
      const answer = approved => e => act(e.currentTarget, async () => {
        if (!approved && !area.value.trim()) throw Error(t('Scrivi che cosa va corretto.'));
        renderFlow(await request('/web/flow/nodes/' + encodeURIComponent(node.id) + '/answer', 'POST', {project: S.project, approved, comment: area.value}));
      });
      yes.onclick = answer(true); no.onclick = answer(false);
      const row = make('div', 'row'); row.append(yes, no);
      box.append(area, row);
    } else {
      box.append(make('div', 'small', t('Risposta registrata: {answer}{comment}. Vale con il prossimo task del flusso.',
        {answer: t(q.answer === 'approved' ? 'approvato' : 'non approvato'), comment: q.comment ? ' · ' + q.comment : ''})));
    }
    parts.push(box);
  }
  const dl = make('dl');
  const item = (term, value) => { if (value == null || value === '' || (Array.isArray(value) && !value.length)) return; dl.append(make('dt', '', t(term)));
    const dd = make('dd');
    if (Array.isArray(value)) { const ul = make('ul'); ul.append(...value.map(v => typeof v === 'string' ? make('li', '', v) : v)); dd.append(ul); } else dd.textContent = value;
    dl.append(dd); };
  item('Tipo', (FLOW_TYPES[node.type] ? t(FLOW_TYPES[node.type]) : node.type) + (node.parent ? t(' · ripetizione {n} di {m}', {n: String(node.id).split('.').pop(), m: data.nodes.filter(n => n.parent === node.parent).length}) : ''));
  item('Esecutore', flowExecutor(node));
  item(node.type === 'revisione' ? 'Criteri' : 'Obiettivo', node.type === 'revisione' ? node.criteria : node.goal);
  item('Note', node.notes);
  item('Ingressi', node.inputs || (node.type === 'revisione' ? node.files : null));
  item('Uscite', node.outputs);
  item('Clausole di fine', (node.done || []).map(clauseText));
  if (node.on_fail) item('Se non passa', t('si torna a {node}', {node: node.on_fail}));
  item('Riassunto', s.summary);
  item('File scritti', s.written);
  if (s.utc) item('Ultimo aggiornamento', `${when(s.utc)}${s.task ? ' · task ' + s.task.slice(0, 8) : ''}`);
  parts.push(dl);
  panel.replaceChildren(...parts);
}

async function loadFlow() { renderFlow(await request('/web/flow')); }
$('flowApprove').onclick = e => act(e.currentTarget, async () => {
  if (!confirm(t('Approvare la revisione {n} del flusso? Il prossimo task la esegue.', {n: S.flow.revision}))) return;
  renderFlow(await request('/web/flow/approve', 'POST', {project: S.project, revision: S.flow.revision}));
});
$('flowContinue').onclick = e => act(e.currentTarget, async () => {
  const markdown = S.flow?.record?.assignment || '';
  if (!markdown) throw Error(t('Il flusso non ha un incarico registrato: avvia un task dalla scheda Task con l\'incarico del progetto.'));
  if (!confirm(t('Avviare un nuovo task con l\'incarico del flusso? Riprende dal primo nodo aperto.'))) return;
  const result = await request('/tasks', 'POST', {project: S.project, markdown, request_id: crypto.randomUUID(), save_assignment: false});
  S.selected = result.id;
  notice('');
  await refresh();
});
$('flowRevise').onclick = () => { $('flowReviseForm').hidden = false; $('flowEditForm').hidden = true; $('flowReason').focus(); };
$('flowReviseCancel').onclick = () => { $('flowReviseForm').hidden = true; };
$('flowReviseForm').onsubmit = e => { e.preventDefault(); act(e.submitter, async () => {
  renderFlow(await request('/web/flow/revise', 'POST', {project: S.project, reason: $('flowReason').value}));
  $('flowReviseForm').hidden = true; $('flowReason').value = '';
}); };
$('flowEdit').onclick = () => {
  $('flowJson').value = JSON.stringify(S.flow?.flow || {}, null, 2);
  $('flowIssues').hidden = true; $('flowEditForm').hidden = false; $('flowReviseForm').hidden = true; $('flowJson').focus();
};
$('flowEditCancel').onclick = () => { $('flowEditForm').hidden = true; };
$('flowEditForm').onsubmit = e => { e.preventDefault(); act(e.submitter, async () => {
  let flow;
  try { flow = JSON.parse($('flowJson').value); } catch (error) { throw Error(t('JSON non valido: {error}', {error: error.message})); }
  $('flowIssues').hidden = true;
  try {
    const saved = await request('/web/flow', 'PUT', {project: S.project, flow});
    $('flowEditForm').hidden = true;
    S.flowSignature = '';
    await loadFlow();
    $('flowStatus').textContent = t('Revisione {n} salvata{kept}. Il prossimo task la esegue.',
      {n: saved.revision, kept: saved.kept?.length ? t(', nodi chiusi mantenuti: {nodes}', {nodes: saved.kept.join(', ')}) : ''});
  } catch (error) {
    const issues = error.data?.issues || [];
    $('flowIssues').replaceChildren(...issues.map(i => make('li', '', i.replace(/^- /, ''))));
    $('flowIssues').hidden = !issues.length;
    throw error;
  }
}); };

/* ---------- progress ---------- */
function renderProgress(data) {
  $('pState').textContent = data.state.trim() || t('Nessuno stato registrato.');
  S.history = data.history.split(/^### /m).map(s => s.trim()).filter(Boolean).reverse().map(block => {
    const [head, ...rest] = block.split('\n');
    const [ts, actor, kind] = head.split(' — ');
    let body = rest.join('\n').replace(/<!--[\s\S]*?-->/g, '').replace(/^> ?/gm, '').trim();
    const task = /^Task: ([0-9a-f-]{36})$/m.exec(body)?.[1] || '';
    if (task) body = body.replace(/^Task: .*\n*/m, '').trim();
    return {ts, actor: actor || '', kind: kind || '', body, task};
  });
  showHistory();
}
function showHistory() {
  const q = $('historySearch').value.trim().toLowerCase();
  const items = S.history.filter(h => !q || (h.body + h.kind + h.actor).toLowerCase().includes(q));
  $('historyCount').textContent = `(${items.length})`;
  $('pHistory').replaceChildren(...(items.length ? items.map(h => {
    const li = make('li', 'ag-' + role(h.actor)), head = make('div', 'head');
    head.append(make('b', '', h.kind || 'Nota'), make('span', '', agentName(h.actor)), make('span', '', h.ts ? new Date(h.ts).toLocaleString(locale()) : ''));
    if (h.task) {
      const open = make('button', 'link', 'task ' + h.task.slice(0, 8));
      open.type = 'button';
      open.onclick = () => openTask(h.task);
      head.append(open);
    }
    li.append(head, make('pre', '', h.body));
    return li;
  }) : [make('li', '', t('Nessun aggiornamento.'))]));
}
$('historySearch').oninput = showHistory;

/* ---------- settings ---------- */
let agentData, keys = {}, settingsLoaded = '';
const OPTION_BOXES = {coder:'oCoder', inspector:'oInspector', pause_requests:'oPause', local_only:'oLocal', condenser:'oCondenser', markdown_memory:'oMemory', flow:'oFlow', flow_approval:'oFlowApproval'};
const OPTION_NUMBERS = {task_budget:'oBudget', slots:'oSlots', master_limit:'oMaster', review_limit:'oReviews', review_threshold:'oThreshold'};
function showOptions(o) {
  for (const [k, id] of Object.entries(OPTION_BOXES)) $(id).checked = !!o[k];
  for (const [k, id] of Object.entries(OPTION_NUMBERS)) { const f = $(id); f.min = o[k].min; f.max = o[k].max; f.value = o[k].value; f.required = true; }
}
async function loadSettings() {
  if (!S.project || settingsLoaded === S.folder) return;
  const target = S.folder;
  for (const id of ['optionsFields', 'agentFields', 'credentialFields', 'budgetFields']) $(id).disabled = true;
  try {
    const [options, agents, data, overview] = await Promise.all([request('/web/options'), request('/agents'), request('/web/settings'), request('/web/overview')]);
    if (target !== S.folder) return;
    showOptions(options);
    agentData = agents; keys = data.credentials; keyStatus();
    choices('aid', agents.agents.map(a => a.id), 'AgentMaster'); showAgent();
    $('ceiling').value = data.ceiling; $('spent').textContent = t('Token cloud già usati: {n}', {n: int(data.used)});
    $('documentsStatus').textContent = overview.services.documents_status || '';
    for (const id of ['optionsFields', 'agentFields', 'credentialFields', 'budgetFields']) $(id).disabled = false;
    settingsLoaded = target; notice('');
  } catch (e) { notice(e.message); }
}
function choices(id, values, value) {
  $(id).replaceChildren(...values.map(v => new Option(v ? (v === 'Come Master' ? t(v) : v) : t('Predefinito'), v)));
  if (values.includes(value)) $(id).value = value;
}
function showEffort(value) {
  const group = agentData.catalog[$('provider').value]?.[$('model').value];
  const values = ['', ...Object.keys(agentData.levels[group] || {})];
  if (value && !values.includes(value)) values.push(value);
  choices('effort', values, value);
}
function showModels(model, effort) {
  const models = Object.keys(agentData.catalog[$('provider').value] || {});
  if (model !== undefined && !models.includes(model)) models.push(model);
  choices('model', models.length ? models : [''], model);
  showEffort(effort);
}
function showAgent() {
  const p = agentData.agents.find(a => a.id === $('aid').value);
  if (!p) return;
  const providers = Object.keys(agentData.catalog);
  if (['AgentWiki', 'FlowChartAgent', 'CondenserAgent'].includes(p.id)) providers.push('Come Master');
  choices('provider', providers, p.provider); $('outputLimit').value = p.max_output_tokens; $('contextLimit').value = p.context_tokens;
  showModels(p.model, p.reasoning);
}
function keyStatus() { $('keyStatus').textContent = $('service').value + ' · ' + t(keys[$('service').value] ? 'chiave salvata' : 'nessuna chiave salvata'); }
$('service').onchange = () => { $('key').value = ''; keyStatus(); };
$('aid').onchange = showAgent;
$('model').onchange = () => showEffort();
// Switching an agent to a cloud provider raises its limits, never lowers them (cloud_switch, ProjectPanel.h)
$('provider').onchange = () => {
  const rise = agentData.cloud_switch;
  if (rise && !['Locale', 'Come Master'].includes($('provider').value)) {
    $('outputLimit').value = Math.max(Number($('outputLimit').value) || 0, rise.max_output_tokens);
    $('contextLimit').value = Math.max(Number($('contextLimit').value) || 0, rise.context_tokens);
  }
  showModels();
};
function bindSave(id, save, done) {
  $(id).onsubmit = e => {
    e.preventDefault();
    act(e.submitter, async () => {
      if (settingsLoaded !== S.folder || !S.project) throw Error(t('Il progetto è cambiato: riapri la sezione Impostazioni.'));
      await save(); notice(t(done));
    });
  };
}
bindSave('optionsForm', async () => {
  const options = {};
  for (const [k, id] of Object.entries(OPTION_BOXES)) options[k] = $(id).checked;
  for (const [k, id] of Object.entries(OPTION_NUMBERS)) options[k] = Number($(id).value);
  showOptions(await request('/web/options', 'PUT', {project: S.project, options}));
}, 'Opzioni salvate: valgono per i prossimi task.');
bindSave('agentsForm', async () => {
  const profile = {id: $('aid').value, provider: $('provider').value, model: $('model').value, reasoning: $('effort').value, max_output_tokens: Number($('outputLimit').value), context_tokens: Number($('contextLimit').value)};
  agentData = await request('/agents', 'PUT', {project: S.project, agents: [profile]});
}, 'Profilo agente salvato.');
bindSave('credentialsForm', async () => {
  const provider = $('service').value;
  await request('/web/credential', 'PUT', {project: S.project, provider, key: $('key').value});
  $('key').value = ''; keys[provider] = true; keyStatus();
}, 'Chiave salvata in modo cifrato nel progetto.');
bindSave('budgetForm', () => request('/web/budget', 'PUT', {project: S.project, ceiling: Number($('ceiling').value)}), 'Limite del progetto salvato.');
$('indexDocuments').onclick = e => act(e.currentTarget, async () => {
  const r = await request('/web/documents/index', 'POST');
  $('documentsStatus').textContent = r.status || t('Indice aggiornato.');
});

// Project reset (ProjectReset.cpp): the preview says what goes and what stays; nothing is deleted unless the user
// confirms and types the project name, which the Manager checks.
$('resetProject').onclick = e => act(e.currentTarget, async () => {
  const wiki = $('resetWiki').checked;
  const plan = await request('/web/project/reset/preview', 'POST', {project: S.project, wiki});
  if (plan.blocked) { message(plan.blocked); return; }
  const mb = n => (n / 1048576).toLocaleString(locale(), {maximumFractionDigits: 1}) + ' MB';
  const lines = plan.paths.map(p => `- ${p.path}: ${t('{n} file', {n: p.files})}, ${mb(p.bytes)}`);
  const text = t('Reset del progetto {name}?', {name: plan.project}) + '\n\n' +
    t('Vengono cancellati lo storico di {tasks} task (eventi, messaggi, checkpoint, uso dei token, esecuzioni degli add-on), i log del progetto e questi file:', {tasks: plan.tasks}) +
    '\n' + (lines.join('\n') || '-') + '\n\n' +
    t('Restano: {kept}.', {kept: plan.kept.join(', ')}) + '\n\n' +
    t('Prima viene fatto un backup in {folder}. Il conteggio dei token cloud del progetto riparte da zero.', {folder: plan.backup_folder});
  if (!confirm(text)) return;
  const typed = prompt(t('Per confermare scrivi il nome del progetto: {name}', {name: plan.project}));
  if (typed === null) return;
  if (typed !== plan.project) { message(t('Nome del progetto non corrispondente: reset annullato.')); return; }
  const report = await request('/web/project/reset', 'POST', {project: S.project, wiki, confirm: typed});
  $('resetStatus').textContent = t('Reset eseguito. Backup: {path}', {path: report.backup}) +
    (report.not_deleted?.length ? ' | ' + t('Non cancellati: {list}', {list: report.not_deleted.join(', ')}) : '');
  settingsLoaded = ''; refresh();
});

/* ---------- login and projects ---------- */
async function loadProjects() {
  const {projects} = await request('/projects');
  $('projects').replaceChildren(...projects.map(p => new Option((p.experiment ? 'McpExperiments / ' : '') + p.name, JSON.stringify(p))));
  syncProjectChoice();
  $('open').disabled = !projects.length;
}
/* Show the project open in the Manager. An empty choice means it is not in the list. */
function syncProjectChoice() {
  const folder = (S.folder || '').replaceAll('\\', '/').toLowerCase();
  const current = folder && [...$('projects').options]
    .find(o => folder.endsWith('/' + o.text.replace(' / ', '/').toLowerCase()));
  $('projects').selectedIndex = current ? current.index : -1;
}
$('login').onsubmit = e => {
  e.preventDefault();
  act(e.submitter, async () => {
    S.bearer = $('token').value.trim();
    try { await request('/status'); await loadProjects(); }
    catch (err) { S.bearer = ''; ++S.epoch; clearTimeout(S.timer); throw err; }
    $('token').value = ''; $('login').hidden = true; $('workspace').hidden = false; $('logout').hidden = false; $('projectSwitch').hidden = false;
    setTab(location.hash.slice(1) || 'overview');
  });
};
$('logout').onclick = () => location.reload();
$('new').onclick = () => { $('create').hidden = false; $('name').focus(); };
$('dismiss').onclick = () => { $('create').hidden = true; };
$('create').onsubmit = e => {
  e.preventDefault();
  act(e.submitter, async () => {
    await request('/projects', 'POST', {name: $('name').value.trim()});
    $('create').reset(); $('create').hidden = true; await refresh(); await loadProjects();
  });
};
$('open').onclick = e => act(e.currentTarget, async () => {
  if (!$('projects').value) throw Error(t('Scegli un progetto dal menu.'));
  const choice = JSON.parse($('projects').value);
  await request(choice.experiment ? '/mcp/projects' : '/projects/open', 'POST', {name: choice.name});
  await refresh(); await loadProjects();
  if (S.tab === 'settings') loadSettings();
});
addEventListener('hashchange', () => { if (S.bearer) setTab(location.hash.slice(1)); });

/* ---------- language ---------- */
// Static text switches at once; what the dashboard draws is drawn again in the new language.
$('lang').onclick = () => {
  LANG = LANG === 'it' ? 'en' : 'it';
  localStorage.setItem('asm-lang', LANG);
  translatePage();
  applyTheme(localStorage.getItem('asm-theme') || '');
  for (const link of document.querySelectorAll('[data-table]')) link.textContent = t($(link.dataset.table).hidden ? 'Tabella' : 'Nascondi tabella');
  S.seenTask = ''; S.seenSeq = 0; S.flowSignature = ''; S.lastOverview = S.lastProgress = S.lastFlow = 0; $('events').replaceChildren();
  if (S.history.length) showHistory();
  // The note over the assignment form is written when a task is opened: write it again, unless the user is typing.
  if (S.selected && !form.dirty) { form.loadedFor = ''; fillFromTask(S.selected, false); }
  if (keys && $('keyStatus').textContent) keyStatus();
  if (!S.bearer) $('connection').textContent = t('Disconnesso');
  S.lastAddon = 0;
  refresh();
};
