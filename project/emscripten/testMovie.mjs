// Real-browser test of the movies (vnbox-movie.js) with the real decoder (vnbox-movie-decoder.c, pl_mpeg): one plays to its
// end with picture and sound, and what goes wrong with one leaves the next alone. vnbox-movie.check.mjs covers the order of
// quartz's commands with a fake decoder.
//   node testMovie.mjs <chromium|firefox> <Build/JitJspi folder>      (PLAYWRIGHT = where to find playwright)
// testdata/movie.mpg is ffmpeg's own test picture and tone:
//   ffmpeg -f lavfi -i testsrc=size=64x48:rate=25 -f lavfi -i sine=frequency=440:sample_rate=44100 -t 1 -c:v mpeg1video -b:v 100k -c:a mp2 -b:a 64k -ac 2 -f mpeg movie.mpg
import assert from 'node:assert/strict';
import fs from 'node:fs';
import http from 'node:http';
import { createRequire } from 'node:module';
import path from 'node:path';

const [browser = 'chromium', build = new URL('./Build/JitJspi', import.meta.url).pathname] = process.argv.slice(2);
const { [browser]: engine } = createRequire(process.env.PLAYWRIGHT ? path.resolve(process.env.PLAYWRIGHT) + '/' : import.meta.url)('playwright');
const PAGE = `<!doctype html><meta charset=utf-8><canvas id=canvas width=640 height=480></canvas>
<script src=lazyfs.js></script><script src=vnbox-movie-decoder.js></script><script src=vnbox-movie.js></script>`;
const server = http.createServer((req, res) => {
    const name = req.url.slice(1);
    if (name === 'test.html') return res.writeHead(200, { 'content-type': 'text/html' }).end(PAGE);
    const file = name === 'movie.mpg' ? new URL('./testdata/movie.mpg', import.meta.url) : path.join(build, name);
    if (!fs.existsSync(file)) return res.writeHead(404).end();
    res.writeHead(200, { 'content-type': name.endsWith('.js') ? 'text/javascript' : 'application/octet-stream' }).end(fs.readFileSync(file));
});
await new Promise(ok => server.listen(0, '127.0.0.1', ok));
const instance = await engine.launch({ headless: true }), page = await instance.newPage();
await page.goto(`http://127.0.0.1:${server.address().port}/test.html`);

// Plays one movie as quartz does and says what came of it. prepare: what goes wrong, run in the page.
const play = (id, what) => page.evaluate(async ([id, what]) => {
    const good = window.good = window.good || await (await fetch('movie.mpg')).blob(), errors = [], error = console.error, { AudioContext } = window;
    console.error = m => errors.push(m);
    let sounds = 0;
    const { start } = AudioBufferSourceNode.prototype;
    AudioBufferSourceNode.prototype.start = function (...a) { sounds++; return start.apply(this, a); };
    if (what === 'no audio') { vnboxMovieAudio = null; window.AudioContext = class { constructor() { throw new Error('no device'); } }; }
    window.vnboxMovieBlob = () => what === 'not a movie' ? new Blob([new Uint8Array(50000).fill(65)])
        : what === 'cut short' ? good.slice(0, 9000) : what === 'damaged' ? new Blob([good.slice(0, 6000), new Uint8Array(6000).fill(255), good.slice(12000)]) : good;
    vnboxMovieCommand(id, 'open', 'movie.mpg');
    vnboxMovieCommand(id, 'rect', '0 0 640 480');
    vnboxMovieCommand(id, 'run', '');
    const until = performance.now() + 15000;
    while (!vnboxMovieCommand(id, 'status', '') && performance.now() < until) await new Promise(ok => setTimeout(ok, 20));
    const { canvas, D, m } = vnboxMovies.get(id), pixels = canvas.width === 64 ? canvas.getContext('2d').getImageData(0, 0, 64, 48).data : [];
    const out = { ended: !!vnboxMovieCommand(id, 'status', ''), frames: D._vm_frames(m), colours: new Set(new Uint32Array(pixels.buffer || 0)).size, sounds, errors: errors.length };
    vnboxMovieCommand(id, 'close', '');
    console.error = error; window.AudioContext = AudioContext; AudioBufferSourceNode.prototype.start = start;
    return out;
}, [id, what]);

const whole = r => { assert.equal(r.ended, true); assert.ok(r.frames >= 20, 'frames ' + r.frames); assert.ok(r.colours > 8, 'a picture, not one colour: ' + r.colours); };
let r = await play(1, '');
whole(r);
assert.ok(r.sounds > 5, 'sounds ' + r.sounds);
assert.equal(r.errors, 0);
r = await play(2, 'not a movie');
assert.deepEqual([r.ended, r.errors], [true, 1], 'the game goes on, the player is told');
for (const what of ['cut short', 'damaged']) assert.equal((await play(3, what)).ended, true, what);
r = await play(4, 'no audio');
whole(r);
assert.deepEqual([r.sounds, r.errors], [0, 1], 'the picture alone, and the player is told');
r = await play(5, '');
whole(r);
assert.ok(r.sounds > 5, 'sound is back for the next movie');
await instance.close();
server.close();
console.log('movie test ok (' + browser + ')');
