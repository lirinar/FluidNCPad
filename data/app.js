/* FluidNCPad — app.js */

// ── Modifier labels ───────────────────────────────────────────
const MOD_NAMES = ['LCtrl','LShift','LAlt','LGUI','RCtrl','RShift','RAlt','RGUI'];

function modLabel(mod) {
  return MOD_NAMES.filter((_, i) => mod & (1 << i)).join('+');
}
function kcFullLabel(kc, mod) {
  const ml = modLabel(mod || 0);
  return ml ? ml + '+' + kcLabel(kc) : kcLabel(kc);
}

// ── Keycode labels ────────────────────────────────────────────
const KC = {
  0x53:'NumLock', 0x54:'KP /',  0x55:'KP *',  0x56:'KP -',
  0x57:'KP +',   0x58:'KP ↵',
  0x59:'KP 1',   0x5A:'KP 2',  0x5B:'KP 3',
  0x5C:'KP 4',   0x5D:'KP 5',  0x5E:'KP 6',
  0x5F:'KP 7',   0x60:'KP 8',  0x61:'KP 9',
  0x62:'KP 0',   0x63:'KP .',
  0x04:'A',  0x05:'B',  0x06:'C',
  0x28:'↵ Enter', 0x29:'Esc', 0x2A:'⌫ Backspace',
  0x2B:'Tab',     0x2C:'Space'
};
function kcLabel(kc) {
  return KC[kc] || ('0x' + kc.toString(16).toUpperCase().padStart(2,'0'));
}

// ── Global state ──────────────────────────────────────────────
let editMode     = false;
let fncConnected = false;

// ── Dirty tracking ────────────────────────────────────────────
const NETWORK_FIELDS = new Set(['wifi-ssid', 'wifi-pass', 'fnc-host', 'fnc-port', 'ap-ssid', 'ap-pass', 'hostname', 'led-pin']);

let _dirty       = false;
let _needsReboot = false;

function setDirty(fieldId) {
  _dirty = true;
  if (NETWORK_FIELDS.has(fieldId)) _needsReboot = true;
  document.getElementById('btn-save').classList.add('dirty');
}

function clearDirty() {
  _dirty = false;
  document.getElementById('btn-save').classList.remove('dirty');
}

function setNeedsReboot() {
  _needsReboot = true;
  document.getElementById('reboot-banner').classList.remove('hidden');
  document.getElementById('btn-reboot').classList.add('needs-reboot');
}

function clearNeedsReboot() {
  _needsReboot = false;
  document.getElementById('reboot-banner').classList.add('hidden');
  document.getElementById('btn-reboot').classList.remove('needs-reboot');
}

function attachDirtyListeners() {
  document.querySelectorAll('input[id]').forEach(el => {
    const evt = (el.type === 'checkbox' || el.type === 'range') ? 'change' : 'input';
    el.addEventListener(evt, () => setDirty(el.id));
  });
}

// ── Tabs ──────────────────────────────────────────────────────
document.querySelectorAll('nav .tab').forEach(btn => {
  btn.addEventListener('click', () => {
    document.querySelectorAll('nav .tab').forEach(b => b.classList.remove('active'));
    document.querySelectorAll('.panel').forEach(p => p.classList.remove('active'));
    btn.classList.add('active');
    document.getElementById('tab-' + btn.dataset.tab).classList.add('active');
  });
});

// ── Toast ─────────────────────────────────────────────────────
let _toastTimer = null;
function toast(msg, isOk = true) {
  const el = document.getElementById('toast');
  el.textContent = msg;
  el.className = 'show ' + (isOk ? 'ok' : 'err');
  clearTimeout(_toastTimer);
  _toastTimer = setTimeout(() => el.className = '', 2800);
}

// ── API ───────────────────────────────────────────────────────
async function apiGet(path) {
  const r = await fetch(path, {cache: 'no-store'});
  if (!r.ok) throw new Error(r.status);
  return r.json();
}
async function apiPost(path, body) {
  const r = await fetch(path, {
    method: 'POST',
    headers: { 'Content-Type': 'application/json' },
    body: JSON.stringify(body)
  });
  return r.json();
}

// ── Load config ───────────────────────────────────────────────
async function loadConfig() {
  let c;
  try { c = await apiGet('/api/config'); }
  catch(e) { toast('Failed to load config', false); return; }

  document.getElementById('led-enabled').checked            = c.module.led_enabled;
  document.getElementById('led-brightness').value           = c.module.led_brightness;
  document.getElementById('led-brightness-val').textContent = c.module.led_brightness;
  document.getElementById('led-pin').value                  = c.module.led_pin ?? 48;
  document.getElementById('hostname').value                 = c.module.hostname;
  document.getElementById('ap-ssid').value                  = c.module.ap_ssid;
  document.getElementById('ap-pass').value                  = c.module.ap_pass;
  document.getElementById('wifi-ssid').value                = c.wifi.ssid;
  document.getElementById('wifi-pass').value                = c.wifi.password;
  document.getElementById('fnc-host').value                 = c.fluidnc.host;
  document.getElementById('fnc-port').value                 = c.fluidnc.port;
  document.getElementById('fnc-poll').value                 = c.fluidnc.poll_interval ?? 500;
  document.getElementById('vid-filter').value = (c.controller.vid_filter >>> 0).toString(16).padStart(4,'0');
  document.getElementById('pid-filter').value = (c.controller.pid_filter >>> 0).toString(16).padStart(4,'0');

  renderMapping(c.mapping || []);
  clearDirty();
}

document.getElementById('led-brightness').addEventListener('input', function() {
  document.getElementById('led-brightness-val').textContent = this.value;
});

// ── Save all ──────────────────────────────────────────────────
async function saveAll() {
  collectFromInputs();

  const body = {
    module: {
      led_enabled:    document.getElementById('led-enabled').checked,
      led_brightness: +document.getElementById('led-brightness').value,
      led_pin:        +document.getElementById('led-pin').value,
      hostname:       document.getElementById('hostname').value.trim(),
      ap_ssid:        document.getElementById('ap-ssid').value.trim(),
      ap_pass:        document.getElementById('ap-pass').value
    },
    wifi: {
      ssid:     document.getElementById('wifi-ssid').value.trim(),
      password: document.getElementById('wifi-pass').value
    },
    fluidnc: {
      host:          document.getElementById('fnc-host').value.trim(),
      port:          +document.getElementById('fnc-port').value,
      poll_interval: +document.getElementById('fnc-poll').value
    },
    controller: {
      vid_filter: parseInt(document.getElementById('vid-filter').value || '0', 16),
      pid_filter: parseInt(document.getElementById('pid-filter').value || '0', 16)
    },
    mapping: mappingData
  };

  console.log('[saveAll] mapping:', mappingData.length, 'entries');

  try {
    const r = await apiPost('/api/config', body);
    if (!r.ok) { toast('Server error', false); return; }
    toast('Saved (' + mappingData.length + ' mapping' + (mappingData.length !== 1 ? 's' : '') + ')');
    clearDirty();
    if (_needsReboot) setNeedsReboot();
  } catch(e) { toast('Network error', false); }
}

async function reboot() {
  if (!confirm('Restart FluidNCPad?')) return;
  clearNeedsReboot();
  try {
    await apiPost('/api/reboot', {});
    toast('Restarting…');
  } catch(e) { toast('Restarting…'); }
}

// ── Suggestions ───────────────────────────────────────────────
// Loaded from /suggestions.json served by LittleFS (passthrough, no firmware parsing)
let SUGG_FLAT = [];
let SUGG_HTML = '<option value="">Suggestion…</option>';

async function loadSuggestions() {
  try {
    const groups = await (await fetch('/suggestions.json', {cache: 'no-store'})).json();
    SUGG_FLAT = [];
    let html = '<option value="">Suggestion…</option>';
    groups.forEach(g => {
      html += `<optgroup label="${g.group}">`;
      g.items.forEach(item => {
        const i = SUGG_FLAT.length;
        SUGG_FLAT.push(item);
        html += `<option value="${i}">${item.label}</option>`;
      });
      html += '</optgroup>';
    });
    SUGG_HTML = html;
  } catch(e) {
    console.warn('loadSuggestions failed:', e);
  }
}

// ── Mapping — in-memory data ──────────────────────────────────
let mappingData = [];

function renderMapping(data) {
  mappingData = data.map(e => ({
    kc:   e.kc   || 0,
    mod:  e.mod  || 0,
    mode: e.mode || 'once',
    cmd:  e.cmd  || '',
    axis: e.axis || 'X',
    dir:  (e.dir  !== undefined) ? e.dir  : 1,
    step: (e.step !== undefined) ? e.step : 1.0,
    feed: e.feed || 1000
  }));
  renderMappingTable();
}

function renderMappingTable() {
  const tbody = document.getElementById('mapping-rows');
  tbody.innerHTML = '';
  mappingData.forEach((e, i) => appendMappingRow(e, i));
  applyEditModeToTable();
}

// setRowMode: show/hide the right field group inside a row
function setRowMode(tr, mode) {
  tr.dataset.mode = mode;
  const isOnce = mode === 'once';
  const isStep = mode === 'step';
  tr.querySelector('.f-once').classList.toggle('hidden', !isOnce);
  tr.querySelector('.f-jog').classList.toggle('hidden',  isOnce);
  tr.querySelector('.f-step-only').classList.toggle('hidden', !isStep);
  const modeSel = tr.querySelector('.mode-sel');
  if (modeSel && modeSel.value !== mode) modeSel.value = mode;
}

// applyTemplate: fill row inputs from a suggestion object
function applyTemplate(tr, sugg, idx) {
  setRowMode(tr, sugg.mode);
  if (sugg.mode === 'once') {
    tr.querySelector('.cmd-input').value = sugg.cmd || '';
    if (mappingData[idx]) {
      mappingData[idx].mode = 'once';
      mappingData[idx].cmd  = sugg.cmd || '';
    }
  } else {
    tr.querySelector('.axis-sel').value = sugg.axis || 'X';
    tr.querySelector('.dir-sel').value  = String(sugg.dir || 1);
    tr.querySelector('.feed-inp').value = sugg.feed || 1000;
    if (sugg.mode === 'step') tr.querySelector('.step-inp').value = sugg.step || 1.0;
    if (mappingData[idx]) {
      Object.assign(mappingData[idx], {
        mode: sugg.mode,
        axis: sugg.axis || 'X',
        dir:  sugg.dir  || 1,
        feed: sugg.feed || 1000
      });
      if (sugg.mode === 'step') mappingData[idx].step = sugg.step || 1.0;
    }
  }
}

function appendMappingRow(entry, idx) {
  const kc   = entry.kc   || 0;
  const mod  = entry.mod  || 0;
  const mode = entry.mode || 'once';
  const cmd  = entry.cmd  || '';
  const axis = entry.axis || 'X';
  const dir  = (entry.dir  !== undefined) ? entry.dir  : 1;
  const step = (entry.step !== undefined) ? entry.step : 1.0;
  const feed = entry.feed || 1000;

  const isOnce = mode === 'once';
  const isStep = mode === 'step';

  const tbody = document.getElementById('mapping-rows');
  const tr    = document.createElement('tr');
  tr.dataset.idx  = idx;
  tr.dataset.kc   = kc;
  tr.dataset.mod  = mod;
  tr.dataset.mode = mode;

  const axisOpts = ['X','Y','Z','A']
    .map(a => `<option value="${a}"${a === axis ? ' selected' : ''}>${a}</option>`)
    .join('');
  const modeOpts = [['once','Once'],['step','Step'],['cont','Cont']]
    .map(([v,l]) => `<option value="${v}"${v === mode ? ' selected' : ''}>${l}</option>`)
    .join('');

  tr.innerHTML = `
    <td>
      <input class="kc-input mono" type="text"
             value="${kc ? kc.toString(16).toUpperCase().padStart(2,'0') : ''}"
             placeholder="59" maxlength="2" disabled>
    </td>
    <td class="lbl-cell">${kc ? kcFullLabel(kc, mod) : '—'}</td>
    <td class="cmd-cell">
      <select class="mode-sel edit-only" style="display:none">${modeOpts}</select>
      <div class="f-once${isOnce ? '' : ' hidden'}">
        <input class="cmd-input" type="text"
               value="${cmd.replace(/"/g,'&quot;')}"
               placeholder="$H  or  !  or  \\x85" disabled>
      </div>
      <div class="f-jog${isOnce ? ' hidden' : ''}">
        <select class="axis-sel" disabled>${axisOpts}</select>
        <select class="dir-sel" disabled>
          <option value="1"${dir >= 0 ? ' selected' : ''}>+</option>
          <option value="-1"${dir < 0 ? ' selected' : ''}>−</option>
        </select>
        <span class="f-step-only${isStep ? '' : ' hidden'}">
          <input class="step-inp" type="number" step="0.01" min="0.001"
                 value="${step}" placeholder="1.0" disabled>
          <span class="unit">mm</span>
        </span>
        <input class="feed-inp" type="number" min="1" value="${feed}" placeholder="1000" disabled>
        <span class="unit">mm/m</span>
      </div>
      <select class="sugg-sel edit-only" style="display:none">${SUGG_HTML}</select>
    </td>
    <td class="edit-only" style="display:none">
      <button class="del" onclick="deleteMappingRow(${idx})">✕</button>
    </td>
  `;

  // kc hex input
  tr.querySelector('.kc-input').addEventListener('input', function() {
    const v = parseInt(this.value, 16);
    const curMod = parseInt(tr.dataset.mod || '0');
    tr.querySelector('.lbl-cell').textContent = v ? kcFullLabel(v, curMod) : '—';
    tr.dataset.kc = v || 0;
    if (mappingData[idx]) mappingData[idx].kc = v || 0;
  });

  // ONCE: cmd text
  tr.querySelector('.cmd-input').addEventListener('input', function() {
    if (mappingData[idx]) mappingData[idx].cmd = this.value;
  });

  // JOG: axis / dir / step / feed
  tr.querySelector('.axis-sel').addEventListener('change', function() {
    if (mappingData[idx]) mappingData[idx].axis = this.value;
  });
  tr.querySelector('.dir-sel').addEventListener('change', function() {
    if (mappingData[idx]) mappingData[idx].dir = parseInt(this.value);
  });
  tr.querySelector('.step-inp').addEventListener('input', function() {
    if (mappingData[idx]) mappingData[idx].step = parseFloat(this.value) || 1.0;
  });
  tr.querySelector('.feed-inp').addEventListener('input', function() {
    if (mappingData[idx]) mappingData[idx].feed = parseInt(this.value) || 1000;
  });

  // Mode selector
  tr.querySelector('.mode-sel').addEventListener('change', function() {
    const newMode = this.value;
    setRowMode(tr, newMode);
    if (mappingData[idx]) mappingData[idx].mode = newMode;
  });

  // Suggestion combo: pre-fill row from template
  tr.querySelector('.sugg-sel').addEventListener('change', function() {
    const i = parseInt(this.value);
    if (!isNaN(i) && SUGG_FLAT[i]) applyTemplate(tr, SUGG_FLAT[i], idx);
    this.value = '';  // reset to placeholder
  });

  tbody.appendChild(tr);
  return tr;
}

function applyEditModeToRow(tr) {
  const ena = editMode;
  tr.querySelector('.kc-input').disabled  = !ena;
  tr.querySelector('.cmd-input').disabled = !ena;
  tr.querySelector('.axis-sel').disabled  = !ena;
  tr.querySelector('.dir-sel').disabled   = !ena;
  tr.querySelector('.step-inp').disabled  = !ena;
  tr.querySelector('.feed-inp').disabled  = !ena;
  tr.querySelector('.mode-sel').disabled  = !ena;
  tr.querySelectorAll('.edit-only').forEach(el => el.style.display = ena ? '' : 'none');
}

function applyEditModeToTable() {
  document.querySelectorAll('#mapping-rows tr').forEach(tr => applyEditModeToRow(tr));
  const th = document.querySelector('#mapping-table th.edit-only');
  if (th) th.style.display = editMode ? '' : 'none';
}

function addMappingRow(kc = 0, mod = 0) {
  const entry = { kc, mod, mode: 'once', cmd: '', axis: 'X', dir: 1, step: 1.0, feed: 1000 };
  mappingData.push(entry);
  const idx = mappingData.length - 1;
  const tr = appendMappingRow(entry, idx);
  if (editMode) {
    applyEditModeToRow(tr);
    tr.querySelector('.cmd-input').focus();
  }
}

function deleteMappingRow(idx) {
  mappingData.splice(idx, 1);
  renderMappingTable();
}

// collectFromInputs: re-read all row inputs → rebuild mappingData
function collectFromInputs() {
  mappingData = [];
  document.querySelectorAll('#mapping-rows tr').forEach(tr => {
    const kc  = parseInt(tr.dataset.kc  || '0');
    const mod = parseInt(tr.dataset.mod || '0');
    const mode = tr.dataset.mode || 'once';
    if (!kc) return;  // skip rows with no keycode

    const entry = { kc, mod, mode };
    if (mode === 'once') {
      entry.cmd = tr.querySelector('.cmd-input').value.trim();
      if (!entry.cmd) return;  // skip empty commands
    } else {
      entry.axis = tr.querySelector('.axis-sel').value;
      entry.dir  = parseInt(tr.querySelector('.dir-sel').value);
      entry.feed = parseInt(tr.querySelector('.feed-inp').value) || 1000;
      if (mode === 'step') {
        entry.step = parseFloat(tr.querySelector('.step-inp').value) || 1.0;
      }
    }
    mappingData.push(entry);
  });
}

// ── Edit mode ─────────────────────────────────────────────────
function toggleEditMode() {
  editMode = !editMode;
  apiPost('/api/editmode', {active: editMode});
  document.getElementById('edit-banner').classList.toggle('hidden', !editMode);
  document.getElementById('act-normal').classList.toggle('hidden', editMode);
  document.getElementById('act-edit').classList.toggle('hidden', !editMode);
  applyEditModeToTable();
}

// ── Key event handling ────────────────────────────────────────
function handleKeyEvent(msg) {
  if (!msg.down) return;
  const kc  = msg.kc;
  const mod = msg.modifier || 0;

  document.querySelectorAll('#mapping-rows tr').forEach(tr => tr.classList.remove('lit'));
  const row = document.querySelector(
    `#mapping-rows tr[data-kc="${kc}"][data-mod="${mod}"]`
  );
  if (row) {
    row.classList.add('lit');
    row.scrollIntoView({block: 'nearest', behavior: 'smooth'});
    if (editMode) {
      const rowMode = row.dataset.mode || 'once';
      if (rowMode === 'once') row.querySelector('.cmd-input').focus();
      else row.querySelector('.axis-sel').focus();
    }
  } else if (editMode) {
    addMappingRow(kc, mod);
    setTimeout(() => {
      const newRow = document.querySelector(
        `#mapping-rows tr[data-kc="${kc}"][data-mod="${mod}"]`
      );
      if (newRow) {
        newRow.classList.add('lit');
        newRow.scrollIntoView({block: 'nearest', behavior: 'smooth'});
        newRow.querySelector('.cmd-input').focus();
      }
    }, 30);
  }
}

function handleKeyUp(msg) {
  const mod = msg.modifier || 0;
  const row = document.querySelector(
    `#mapping-rows tr[data-kc="${msg.kc}"][data-mod="${mod}"]`
  );
  if (row) row.classList.remove('lit');
}

// ── Modifier pills ────────────────────────────────────────────
const MOD_IDS = ['mod-lctrl','mod-lshift','mod-lalt','mod-lgui',
                 'mod-rctrl','mod-rshift','mod-ralt','mod-rgui'];

function updateModifiers(modifier) {
  MOD_IDS.forEach((id, bit) => {
    const el = document.getElementById(id);
    if (!el) return;
    el.classList.toggle('active', !!(modifier & (1 << bit)));
  });
}

// ── Status polling ────────────────────────────────────────────
function pollStatus() {
  fetch('/api/status')
    .then(r => r.ok ? r.json() : null)
    .then(s => { if (s) updateStatus(s); })
    .catch(() => {});
}

function updateStatus(s) {
  const wifiEl = document.getElementById('st-wifi');
  const fncEl  = document.getElementById('st-fnc');
  const hidEl  = document.getElementById('st-hid');

  if (s.wifi_state === 'connected') {
    wifiEl.textContent = '● WiFi ' + s.sta_ip;
    wifiEl.className = 'ok';
  } else if (s.wifi_state === 'connecting') {
    wifiEl.textContent = '◌ WiFi…';
    wifiEl.className = 'warn';
  } else {
    wifiEl.textContent = '○ AP ' + (s.ap_ip || '192.168.4.1');
    wifiEl.className = '';
  }

  fncConnected = !!s.fnc_connected;
  fncEl.textContent = fncConnected ? '● FNC' : '○ FNC';
  fncEl.className   = fncConnected ? 'ok' : '';

  document.getElementById('fnc-warn').classList.toggle('hidden', fncConnected);

  hidEl.textContent = s.hid_connected ? '● HID' : '○ HID';
  hidEl.className   = s.hid_connected ? 'ok' : '';

  if (s.kro !== undefined) document.getElementById('kro-val').textContent = s.kro;

  const mapEl = document.getElementById('st-map');
  if (mapEl && s.mapping_count !== undefined) {
    mapEl.textContent = '📋 ' + s.mapping_count;
    mapEl.title = s.mapping_count + ' mapping entries in device RAM';
  }
}

// ── WebSocket (key events + FNC responses) ────────────────────
let _keyTimer = null;
function showKeyInBar(msg) {
  const el = document.getElementById('st-key');
  el.textContent = '⌨ ' + kcFullLabel(msg.kc, msg.modifier || 0) + (msg.cmd ? ' → ' + msg.cmd : '');
  clearTimeout(_keyTimer);
  _keyTimer = setTimeout(() => { el.textContent = ''; }, 3000);
}

function connectWS() {
  const ws = new WebSocket('ws://' + location.host + '/ws');

  ws.onmessage = function(e) {
    try {
      const msg = JSON.parse(e.data);
      if (msg.type === 'status')   { updateStatus(msg); }
      if (msg.type === 'modifier') { updateModifiers(msg.modifier); }
      if (msg.type === 'fnc') {
        const el = document.getElementById('fnc-response');
        if (el) {
          el.classList.remove('hidden');
          el.style.color = 'var(--ok)';
          el.textContent += '\n' + msg.text;
          el.scrollTop = el.scrollHeight;
        }
      }
      if (msg.type === 'key') {
        updateModifiers(msg.modifier || 0);
        if (msg.down) {
          handleKeyEvent(msg);
          showKeyInBar(msg);
        } else {
          handleKeyUp(msg);
        }
      }
    } catch (_) {}
  };

  ws.onclose = function() { setTimeout(connectWS, 3000); };
  ws.onerror = function() { ws.close(); };
}

// ── FluidNC test ──────────────────────────────────────────────
async function fncTest() {
  const el = document.getElementById('fnc-response');
  el.textContent = '…';
  el.classList.remove('hidden');
  try {
    const r = await apiPost('/api/fnc/send', {cmd: '$#'});
    if (!r.ok) {
      el.textContent = r.error || 'FNC not connected';
      el.style.color = 'var(--accent)';
      return;
    }
    el.textContent = 'Command $# sent — response:';
    el.style.color = 'var(--ok)';
  } catch(e) { el.textContent = 'Network error'; el.style.color = 'var(--accent)'; }
}

// ── Export / Import config ────────────────────────────────────
async function exportConfig() {
  try {
    const r = await fetch('/api/config');
    if (!r.ok) throw new Error(r.status);
    const blob = await r.blob();
    const a = document.createElement('a');
    a.href = URL.createObjectURL(blob);
    a.download = 'fluidncpad-config.json';
    a.click();
    URL.revokeObjectURL(a.href);
    toast('Config exported');
  } catch(e) { toast('Export failed', false); }
}

async function importConfig(event) {
  const file = event.target.files[0];
  if (!file) return;
  try {
    const text = await file.text();
    const data = JSON.parse(text);
    const r = await apiPost('/api/config', data);
    if (r.ok) {
      toast('Config imported — reloading…');
      setTimeout(loadConfig, 600);
    } else {
      toast('Import failed (server)', false);
    }
  } catch(e) { toast('Import failed: ' + e.message, false); }
  event.target.value = '';
}

// ── Init ──────────────────────────────────────────────────────
// loadSuggestions first so SUGG_HTML is ready before renderMapping calls appendMappingRow
loadSuggestions().then(() => loadConfig()).then(() => attachDirtyListeners());
connectWS();
setInterval(pollStatus, 2000);
