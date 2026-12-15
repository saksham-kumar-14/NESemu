import { readFileSync, writeFileSync } from 'node:fs';
import createNES from './dist/nes.js';

const [romPath, framesArg = '120', outPath] = process.argv.slice(2);
if (!romPath) {
  console.error('usage: node web/smoke_test.mjs <rom.nes> [frames] [out.ppm]');
  process.exit(2);
}

const nes = await createNES();
const rom = readFileSync(romPath);

const ptr = nes._malloc(rom.length);
nes.HEAPU8.set(rom, ptr);
const ok = nes._nes_load(ptr, rom.length);
nes._free(ptr);
if (!ok) {
  console.error(`could not load ${romPath}`);
  process.exit(1);
}

const frames = Number(framesArg);
const start = performance.now();
for (let i = 0; i < frames; i++) nes._nes_frame();
const ms = performance.now() - start;

const fb = nes.HEAPU8.slice(nes._nes_framebuffer(), nes._nes_framebuffer() + 256 * 240 * 4);

let hash = 0x811c9dc5;
const colours = new Set();
for (let i = 0; i < fb.length; i += 4) {
  for (let c = 0; c < 3; c++) hash = Math.imul(hash ^ fb[i + c], 0x01000193);
  colours.add((fb[i] << 16) | (fb[i + 1] << 8) | fb[i + 2]);
}

if (outPath) {
  const rgb = Buffer.alloc(256 * 240 * 3);
  for (let i = 0, j = 0; i < fb.length; i += 4) { rgb[j++] = fb[i]; rgb[j++] = fb[i + 1]; rgb[j++] = fb[i + 2]; }
  writeFileSync(outPath, Buffer.concat([Buffer.from('P6 256 240 255\n'), rgb]));
}

console.log(`${romPath}: mapper ${nes._nes_mapper()}, ${frames} frames in ${ms.toFixed(0)} ms ` +
            `(${(frames / (ms / 1000)).toFixed(0)} fps), ${colours.size} colours, frame hash ${(hash >>> 0).toString(16)}`);
process.exit(colours.size > 1 ? 0 : 1);
