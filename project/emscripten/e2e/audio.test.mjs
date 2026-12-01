// node --test project/emscripten/e2e/audio.test.mjs: the e2e audio check's numbers from a capture, no browser or sound server.
import assert from 'node:assert/strict';
import test from 'node:test';
import { analyze } from './audio.mjs';

const RATE = 48000;
// Stereo s16le: loud (a square wave) where loud(second) says so, silent elsewhere.
const pcm = (seconds, loud) => {
  const samples = new Int16Array(seconds * RATE * 2);
  for (let f = 0; f < seconds * RATE; f++) if (loud(f / RATE)) samples[2 * f] = samples[2 * f + 1] = f & 32 ? 8000 : -8000;
  return Buffer.from(samples.buffer);
};

test('sound time is the time with sound, not the span from first to last sound', () => {
  // A second of music, a 28 s dropout, then a blip at the end.
  const a = analyze(pcm(30, t => t < 1 || t >= 29.9));
  assert.equal(a.soundSeconds, 1.1);
  assert.equal(a.spanSeconds, 30);
  assert.equal(a.longestGapMs, 28900);
});

test('steady sound counts in full, silence as none', () => {
  assert.equal(analyze(pcm(2, () => true)).soundSeconds, 2);
  const quiet = analyze(pcm(2, () => false));
  assert.equal(quiet.soundSeconds, 0);
  assert.equal(quiet.spanSeconds, 0);
});
