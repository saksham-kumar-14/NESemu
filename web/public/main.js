import createNES from './nes.js';
const NES_FPS = 60.0988;
const FRAME_MS = 1000 / NES_FPS;
const SUPPORTED_MAPPERS = [0, 1, 2, 3, 4, 7];

const BTN = { A: 1, B: 2, SELECT: 4, START: 8, UP: 16, DOWN: 32, LEFT: 64, RIGHT: 128 };

const KEYMAP = {
  ArrowUp: BTN.UP, ArrowDown: BTN.DOWN, ArrowLeft: BTN.LEFT, ArrowRight: BTN.RIGHT,
  KeyX: BTN.A, KeyZ: BTN.B, Enter: BTN.START, ShiftLeft: BTN.SELECT, ShiftRight: BTN.SELECT,
};

const $ = (id) => document.getElementById(id);
const canvas = $('canvas');
const ctx = canvas.getContext('2d');
const status = $('status');

let nes = null;
let loaded = false;
let paused = false;
let romName = '';
let saveKey = null;
let lastSave = null;

let keyboardButtons = 0;
let touchButtons = 0;

function setStatus(text, isError = false) {
  status.textContent = text;
  status.classList.toggle('error', isError);
}

function romHash(bytes) {
  let h = 0x811c9dc5;
  for (let i = 0; i < bytes.length; i++) {
    h ^= bytes[i];
    h = Math.imul(h, 0x01000193);
  }
  return (h >>> 0).toString(16).padStart(8, '0');
}

function describeFailure(bytes) {
  const isNes = bytes.length >= 16 && bytes[0] === 0x4e && bytes[1] === 0x45 && bytes[2] === 0x53 && bytes[3] === 0x1a;
  if (!isNes) return 'That file is not an iNES (.nes) ROM.';
  const mapper = (bytes[7] & 0xf0) | (bytes[6] >> 4);
  if (!SUPPORTED_MAPPERS.includes(mapper)) {
    return `This game uses mapper ${mapper}, which isn't supported yet (supported: ${SUPPORTED_MAPPERS.join(', ')}).`;
  }
  return 'The ROM could not be loaded (it may be truncated).';
}

function loadRom(bytes, name) {
  if (!nes) return;
  saveBattery();
  const ptr = nes._malloc(bytes.length);
  nes.HEAPU8.set(bytes, ptr);
  const ok = nes._nes_load(ptr, bytes.length);
  nes._free(ptr);

  if (!ok) {
    setStatus(describeFailure(bytes), true);
    return;
  }

  loaded = true;
  romName = name;
  saveKey = null;
  lastSave = null;
  if (nes._nes_has_battery()) {
    saveKey = `nesemu-save-${romHash(bytes)}`;
    restoreBattery();
  }

  setPaused(false);
  $('welcome').classList.add('hidden');
  for (const id of ['pause', 'reset', 'fullscreen']) $(id).disabled = false;
  setStatus(`${name} · mapper ${nes._nes_mapper()}${saveKey ? ' · battery save' : ''}`);
}

async function loadFile(file) {
  if (!file) return;
  const bytes = new Uint8Array(await file.arrayBuffer());
  loadRom(bytes, file.name);
}

async function loadUrl(url) {
  try {
    const res = await fetch(url);
    if (!res.ok) throw new Error(`${res.status} ${res.statusText}`);
    const bytes = new Uint8Array(await res.arrayBuffer());
    loadRom(bytes, url.split('/').pop());
  } catch (err) {
    setStatus(`Couldn't download ${url}: ${err.message}`, true);
  }
}

function saveBytes() {
  const ptr = nes._nes_save_ptr();
  const size = nes._nes_save_size();
  return nes.HEAPU8.slice(ptr, ptr + size);
}

function saveBattery() {
  if (!nes || !loaded || !saveKey) return;
  const bytes = saveBytes();
  if (lastSave && bytes.every((b, i) => b === lastSave[i])) return;
  try {
    localStorage.setItem(saveKey, btoa(String.fromCharCode(...bytes)));
    lastSave = bytes;
  } catch {

  }
}

function restoreBattery() {
  let stored = null;
  try { stored = localStorage.getItem(saveKey); } catch { }
  if (!stored) return;
  const bytes = Uint8Array.from(atob(stored), (c) => c.charCodeAt(0));
  const ptr = nes._nes_save_ptr();
  nes.HEAPU8.set(bytes.subarray(0, nes._nes_save_size()), ptr);
  lastSave = bytes;
}

setInterval(saveBattery, 3000);
addEventListener('pagehide', saveBattery);
document.addEventListener('visibilitychange', () => { if (document.hidden) saveBattery(); });

function gamepadButtons() {
  let b = 0;
  for (const pad of navigator.getGamepads?.() ?? []) {
    if (!pad) continue;
    const pressed = (i) => pad.buttons[i]?.pressed;
    if (pressed(1)) b |= BTN.A;
    if (pressed(0) || pressed(2)) b |= BTN.B;
    if (pressed(8)) b |= BTN.SELECT;
    if (pressed(9)) b |= BTN.START;
    if (pressed(12) || pad.axes[1] < -0.5) b |= BTN.UP;
    if (pressed(13) || pad.axes[1] > 0.5) b |= BTN.DOWN;
    if (pressed(14) || pad.axes[0] < -0.5) b |= BTN.LEFT;
    if (pressed(15) || pad.axes[0] > 0.5) b |= BTN.RIGHT;
  }
  return b;
}

addEventListener('keydown', (e) => {
  if (e.target instanceof HTMLInputElement) return;
  const bit = KEYMAP[e.code];
  if (bit) {
    keyboardButtons |= bit;
    e.preventDefault();
    return;
  }
  if (e.repeat || !loaded) return;
  if (e.code === 'KeyP') togglePause();
  else if (e.code === 'KeyR') reset();
  else if (e.code === 'KeyF') toggleFullscreen();
});

addEventListener('keyup', (e) => {
  const bit = KEYMAP[e.code];
  if (bit) keyboardButtons &= ~bit;
});

addEventListener('blur', () => { keyboardButtons = 0; touchButtons = 0; });

for (const button of document.querySelectorAll('#touch button')) {
  const bit = Number(button.dataset.btn);
  const press = (e) => { e.preventDefault(); touchButtons |= bit; button.classList.add('held'); };
  const release = () => { touchButtons &= ~bit; button.classList.remove('held'); };
  button.addEventListener('pointerdown', press);
  button.addEventListener('pointerup', release);
  button.addEventListener('pointercancel', release);
  button.addEventListener('pointerleave', release);
  button.addEventListener('contextmenu', (e) => e.preventDefault());
}

function setPaused(value) {
  paused = value;
  $('pause').textContent = paused ? 'Resume' : 'Pause';
  $('paused').classList.toggle('hidden', !paused);
}

function togglePause() { if (loaded) setPaused(!paused); }

function reset() {
  if (!loaded) return;
  nes._nes_reset();
  setPaused(false);
}

function toggleFullscreen() {
  if (!loaded) return;
  if (document.fullscreenElement) document.exitFullscreen();
  else $('screen').requestFullscreen?.();
}

$('open').addEventListener('click', () => $('file').click());
$('open-overlay').addEventListener('click', () => $('file').click());
$('demo-overlay').addEventListener('click', () => loadUrl('nestest.nes'));
$('file').addEventListener('change', (e) => { loadFile(e.target.files[0]); e.target.value = ''; });
$('pause').addEventListener('click', togglePause);
$('reset').addEventListener('click', reset);
$('fullscreen').addEventListener('click', toggleFullscreen);

let dragDepth = 0;
addEventListener('dragenter', (e) => { e.preventDefault(); dragDepth++; $('drop').classList.remove('hidden'); });
addEventListener('dragleave', () => { if (--dragDepth <= 0) { dragDepth = 0; $('drop').classList.add('hidden'); } });
addEventListener('dragover', (e) => e.preventDefault());
addEventListener('drop', (e) => {
  e.preventDefault();
  dragDepth = 0;
  $('drop').classList.add('hidden');
  loadFile(e.dataTransfer.files[0]);
});

let lastTime = null;
let carry = 0;
let fpsFrames = 0;
let fpsSince = performance.now();

function draw() {
  const ptr = nes._nes_framebuffer();
  const pixels = new Uint8ClampedArray(nes.HEAPU8.buffer, ptr, 256 * 240 * 4);
  ctx.putImageData(new ImageData(pixels, 256, 240), 0, 0);
}

function loop(now) {
  requestAnimationFrame(loop);

  const dt = lastTime === null ? FRAME_MS : now - lastTime;
  lastTime = now;
  if (!loaded || paused) return;

  carry = Math.min(carry + dt, FRAME_MS * 4);
  let ran = 0;
  while (carry >= FRAME_MS) {
    nes._nes_set_buttons(0, keyboardButtons | touchButtons | gamepadButtons());
    nes._nes_frame();
    carry -= FRAME_MS;
    ran++;
  }
  if (ran) draw();

  fpsFrames += ran;
  if (now - fpsSince >= 1000) {
    const fps = (fpsFrames * 1000) / (now - fpsSince);
    setStatus(`${romName} · mapper ${nes._nes_mapper()}${saveKey ? ' · battery save' : ''} · ${fps.toFixed(1)} fps`);
    fpsFrames = 0;
    fpsSince = now;
  }
}


setStatus('Loading emulator…');
createNES().then((module) => {
  nes = module;
  setStatus('No game loaded.');
  requestAnimationFrame(loop);

  const rom = new URLSearchParams(location.search).get('rom');
  if (rom) loadUrl(rom);
}).catch((err) => {
  setStatus(`The emulator failed to start: ${err.message}`, true);
});
