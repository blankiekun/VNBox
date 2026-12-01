// Exercise the shipped producer and worklet against a deterministic audio clock.
import assert from 'node:assert/strict';
import {readFile} from 'node:fs/promises';
import test from 'node:test';
import vm from 'node:vm';

const source = await readFile(new URL('./boxedwine-audio-worklet.js', import.meta.url), 'utf8');

function fixture({channels = 2, capacity = 512, moduleFailure = false, rate = 48000, outputRate = 48000, primeFrames = 0} = {}) {
    let library, Processor, now = 0;
    const errors = [], listeners = new Map();
    const context = vm.createContext({
        addToLibrary(value) { library = value; },
        SharedArrayBuffer, Int32Array, Float32Array, Atomics, Map, Math, Array,
        URL: Object.assign(class extends URL {}, {createObjectURL: () => 'blob:test', revokeObjectURL() {}}),
        URLSearchParams, Blob, Module: {}, HEAPF32: new Float32Array(4096),
        performance: {now: () => now},
        navigator: {userActivation: {hasBeenActive: false}},
        crossOriginIsolated: true,
        window: {location: {search: ''},
            addEventListener(name, callback) { listeners.set(name, callback); },
            removeEventListener(name) { listeners.delete(name); }},
        setInterval() { return 1; }, clearInterval() {},
        err(message) { errors.push(message); },
        AudioContext: class {
            sampleRate = 48000;
            state = 'suspended';
            destination = {};
            audioWorklet = {addModule: () => moduleFailure ? Promise.reject(Error('blocked module')) : Promise.resolve()};
            resume() { this.state = 'running'; return Promise.resolve(); }
            close() { this.state = 'closed'; return Promise.resolve(); }
        },
        AudioWorkletNode: class { connect() {} disconnect() { this.disconnected = true; } }
    });
    vm.runInContext(source, context);
    context.BoxedwineAudio = library.$BoxedwineAudio;
    const audio = context.BoxedwineAudio;
    vm.runInNewContext('(' + audio.processorSource.toString() + ')()', {
        AudioWorkletProcessor: class {}, Int32Array, Float32Array, Atomics, Math, sampleRate: outputRate,
        registerProcessor(name, value) { assert.equal(name, 'boxedwine-pcm'); Processor = value; }
    });
    const control = new Int32Array(new SharedArrayBuffer(40));
    const pcm = new Float32Array(new SharedArrayBuffer(capacity * channels * 4));
    const device = {id: 1, channels, capacity, rate, control, pcm, node: {disconnect() {}}, closing: false,
        lastDrain: 0, drainFraction: 0, queueFailures: 0, targetFrames: Math.floor(rate * 0.03)};
    audio.devices.set(1, device);
    audio.context = {state: 'running', sampleRate: 48000};
    const processor = new Processor({processorOptions: {control: control.buffer, pcm: pcm.buffer, channels, rate, primeFrames}});
    function render(frames = 128) {
        const output = Array.from({length: channels}, () => new Float32Array(frames).fill(99));
        const running = processor.process([], [output]);
        return {output, running};
    }
    function queue(values) {
        context.HEAPF32.set(values);
        return audio.queue(1, 0, values.length / channels);
    }
    return {audio, context, device, control, processor, Processor, render, queue, errors, listeners, library,
        advance(ms) { now += ms; audio.tick(); }};
}

test('stereo samples retain channel order across physical ring wrap', () => {
    const f = fixture({capacity: 256});
    f.control[0] = f.control[1] = 220;
    const samples = Array.from({length: 200}, (_, i) => (i % 2 ? -1 : 1) * (i + 1) / 256);
    assert.equal(f.queue(samples), 100);
    const {output} = f.render();
    for (let i = 0; i < 100; ++i) {
        assert.equal(output[0][i], samples[2 * i]);
        assert.equal(output[1][i], samples[2 * i + 1]);
    }
    assert(output.every(channel => channel.slice(100).every(x => x === 0)));
    assert.equal(f.audio.queued(f.device), 0);
    assert.equal(f.control[0], 320);
});

test('counter rollover preserves FIFO ordering and real consumption', () => {
    const f = fixture({channels: 1});
    f.control[0] = f.control[1] = -64;
    f.queue(Array.from({length: 256}, (_, i) => i));
    assert.equal(f.audio.queued(f.device), 256);
    assert.deepEqual(Array.from(f.render().output[0]), Array.from({length: 128}, (_, i) => i));
    assert.equal(f.audio.queued(f.device), 128);
    assert.deepEqual(Array.from(f.render().output[0]), Array.from({length: 128}, (_, i) => i + 128));
    assert.equal(f.audio.queued(f.device), 0);
    assert.equal(f.control[0], 192);
});

test('unaligned guest float writes preserve samples and channel order', () => {
    const f = fixture();
    const data = new DataView(f.context.HEAPF32.buffer);
    const samples = [0.25, -0.5, 0.75, -1];
    samples.forEach((value, index) => data.setFloat32(3 + index * 4, value, true));
    assert.equal(f.audio.queue(1, 3, 2), 2);
    const {output} = f.render();
    assert.deepEqual(Array.from(output[0].slice(0, 2)), [0.25, 0.75]);
    assert.deepEqual(Array.from(output[1].slice(0, 2)), [-0.5, -1]);
});

test('a full ring rejects the entire write without overwriting unplayed audio', () => {
    const f = fixture({channels: 1, capacity: 128});
    assert.equal(f.queue(Array(128).fill(0.5)), 128);
    assert.equal(f.queue([0.75]), 0);
    assert.equal(f.device.queueFailures, 1);
    assert(f.render().output[0].every(x => x === 0.5));
});

test('one pthread status query distinguishes queued, empty, and failed output', () => {
    const f = fixture({channels: 1});
    f.queue(Array(256).fill(0.5));
    let status = f.library.bw_audio_status(1);
    assert.equal(status, 256);
    f.render();
    status = f.library.bw_audio_status(1);
    assert.equal(status, 128);
    f.render();
    assert.equal(f.library.bw_audio_status(1), 0);
    f.audio.failed = true;
    assert.equal(f.library.bw_audio_status(1), -1);
    f.audio.failed = false;
    f.audio.close(1, false);
    assert.equal(f.library.bw_audio_status(1), -1);
});

test('underruns output silence without consuming future frames or replaying old samples', () => {
    const f = fixture({channels: 1});
    f.queue([0.25, 0.5]);
    f.render();
    const consumed = f.control[0];
    assert(f.render().output[0].every(x => x === 0));
    assert.equal(f.control[0], consumed);
    assert.equal(f.control[4], 1);
    f.queue(Array(128).fill(0.75));
    assert(f.render().output[0].every(x => x === 0.75));
    f.render();
    assert.equal(f.control[4], 2);
});

test('render quantum is taken from the output buffer, not hardcoded to 128', () => {
    const f = fixture({channels: 1});
    f.queue(Array(512).fill(0.5));
    f.render(256);
    assert.equal(f.control[6], 256);
    assert.equal(f.audio.queued(f.device), 256);
});

test('producer reacquires the Wasm heap after memory growth', () => {
    const f = fixture({channels: 1});
    f.queue([0.25]);
    f.context.HEAPF32 = new Float32Array([0.75]);
    assert.equal(f.audio.queue(1, 0, 1), 1);
    assert.deepEqual(Array.from(f.render().output[0].slice(0, 2)), [0.25, 0.75]);
});

test('running queue follows the consumer, not elapsed wall time', () => {
    const f = fixture({channels: 1});
    f.queue(Array(256).fill(0.25));
    f.advance(1000);
    assert.equal(f.audio.queued(f.device), 256);
    f.render();
    assert.equal(f.audio.queued(f.device), 128);
});

test('blocked autoplay drains silently and stops emulating consumption on resume', () => {
    const f = fixture({channels: 1});
    f.audio.context.state = 'suspended';
    f.queue(Array(512).fill(0.25));
    f.advance(5);
    assert.equal(f.audio.queued(f.device), 272);
    f.audio.context.state = 'running';
    f.advance(100);
    assert.equal(f.audio.queued(f.device), 272);
    f.render();
    assert.equal(f.audio.queued(f.device), 144);
});

test('draining close keeps the tail alive and then releases the node', () => {
    const f = fixture({channels: 1});
    f.device.node = {disconnect() { this.disconnected = true; }};
    f.queue([0.5]);
    f.audio.close(1, true);
    assert(f.audio.devices.has(1));
    assert.equal(f.queue([0.75]), 0);
    assert.equal(f.render().output[0][0], 0.5);
    f.advance(10);
    assert.equal(f.audio.devices.size, 0);
    assert.equal(f.device.node.disconnected, true);
    assert.equal(f.render().running, false);
});

test('unsupported or explicitly selected SDL bypasses worklet initialization', () => {
    const f = fixture();
    f.context.window.location.search = '?audioBackend=sdl';
    assert.equal(f.audio.available(), false);
    f.context.window.location.search = '';
    f.context.AudioWorkletNode = undefined;
    assert.equal(f.audio.available(), false);
    assert.equal(f.audio.open(2), 0);
});

// A page that isn't cross-origin isolated (blankie.moe): no SharedArrayBuffer, PCM and counters go by message.
async function messageFixture({channels = 1, rate = 48000, beforeNode = null} = {}) {
    let library, Processor, now = 0, posts = 0;
    const pending = [], reports = [];
    const port = () => ({onmessage: null, peer: null,
        postMessage(data) { if (data.c) { ++posts; reports.push(data.c); } pending.push([this.peer, structuredClone(data)]); }});
    const context = vm.createContext({
        addToLibrary(value) { library = value; },
        Int32Array, Float32Array, ArrayBuffer, Atomics, Map, Math, Array,
        URL: Object.assign(class extends URL {}, {createObjectURL: () => 'blob:test', revokeObjectURL() {}}),
        URLSearchParams, Blob, Module: {}, HEAPF32: new Float32Array(4096),
        performance: {now: () => now}, Date: {now: () => now}, navigator: {}, crossOriginIsolated: false,
        window: {location: {search: ''}, addEventListener() {}, removeEventListener() {}},
        setInterval() { return 1; }, clearInterval() {}, err() {},
        AudioContext: class {
            sampleRate = 48000; state = 'running'; destination = {};
            audioWorklet = {addModule: () => Promise.resolve()};
            resume() { return Promise.resolve(); }
        },
        AudioWorkletNode: class {
            constructor(ctx, name, options) {
                this.port = port();
                const inner = port();
                this.port.peer = inner; inner.peer = this.port;
                globalThis.__port = inner;
                this.processor = new Processor(options);
            }
            connect() {} disconnect() {}
        }
    });
    vm.runInContext(source, context);
    const audio = context.BoxedwineAudio = library.$BoxedwineAudio;
    vm.runInNewContext('(' + audio.processorSource.toString() + ')()', {
        AudioWorkletProcessor: class { constructor() { this.port = globalThis.__port; } },
        globalThis, Int32Array, Float32Array, Atomics, Math, sampleRate: 48000, Date: {now: () => now},
        registerProcessor(name, value) { Processor = value; }
    });
    const id = audio.open(channels, rate, Math.floor(rate * 0.03));
    assert(id);
    if (beforeNode) beforeNode({audio, id, context, advance(ms) { now += ms; }});
    await audio.loading;
    await Promise.resolve();
    const device = audio.devices.get(id);
    assert.equal(device.messages, true);
    assert(device.node, 'worklet node must exist without SharedArrayBuffer');
    function pump() { while (pending.length) { const [to, data] = pending.shift(); to.onmessage({data}); } }
    function render(frames = 128) {
        pump();
        const output = Array.from({length: channels}, () => new Float32Array(frames));
        const running = device.node.processor.process([], [output]);
        pump();
        return {output, running};
    }
    function queue(values) {
        context.HEAPF32.set(values);
        return audio.queue(id, 0, values.length / channels);
    }
    return {audio, context, device, id, render, queue, pump, posted: () => posts, reports, advance(ms) { now += ms; }};
}

test('without SharedArrayBuffer the worklet plays posted PCM in order and reports its reads', async () => {
    const f = await messageFixture();
    const input = Array.from({length: 2048}, (_, i) => (i % 97) / 97);
    assert.equal(f.queue(input), 2048);
    const output = [];
    for (let i = 0; i < 16; ++i) output.push(...f.render().output[0]);
    assert.deepEqual(output, Array.from(new Float32Array(input)));
    assert.equal(f.audio.queued(f.device), 0);
    assert.equal(f.audio.snapshot().devices[0].starvationEpisodes, 0);
});

test('message mode counts frames played since the last report, never past the write', async () => {
    const f = await messageFixture();
    f.queue(Array(1024).fill(0.5));
    f.render();
    assert.equal(f.audio.queued(f.device), 896);
    f.advance(5); // 240 frames at 48 kHz while the emulator held the page thread
    assert.equal(f.audio.queued(f.device), 656);
    f.advance(1000); // capped at 100 ms = 4800 frames, clamped to the write
    assert.equal(f.audio.queued(f.device), 0);
    assert.equal(f.audio.queue(f.id, 0, 1), 1, 'a guess never makes the ring look overfull');
});

// The bug: a report from a priming worklet counted frames on, so the guest saw an empty queue and wrote more.
test('message mode counts no frames on from a worklet that is not playing yet', async () => {
    const f = await messageFixture();
    f.queue(Array(64).fill(0.5)); // below primeFrames: the worklet waits up to 20 ms for more
    f.render();
    f.advance(10);
    assert.equal(f.audio.queued(f.device), 64);
});

test('a report the page reads late still counts from when the worklet sent it', async () => {
    const f = await messageFixture();
    f.queue(Array(2048).fill(0.5));
    f.pump();
    f.device.node.processor.process([], [[new Float32Array(128)]]); // reads 128, report waits in the queue
    f.advance(10);  // the emulator held the page thread for 10 ms (480 frames played)
    f.pump();
    assert.equal(f.audio.queued(f.device), 2048 - 128 - 480);
});

test('message mode drain while suspended skips the worklet ahead too', async () => {
    const f = await messageFixture();
    f.audio.context.state = 'suspended';
    f.queue(Array(512).fill(0.25));
    f.advance(5);
    f.audio.tick();
    f.pump();
    assert.equal(f.audio.queued(f.device), 272);
    assert.equal(f.device.node.processor.control[0], 240, 'the worklet skips what the page drained');
    f.audio.context.state = 'running';
    for (let i = 0; i < 8; ++i) f.render(); // past the 20 ms start cushion
    assert.equal(f.device.node.processor.control[0], f.device.control[0]);
    assert(f.audio.queued(f.device) < 272);
});

test('message mode draining close plays the tail and releases the device', async () => {
    const f = await messageFixture({rate: 11025});
    f.queue([1]);
    f.audio.close(f.id, true);
    const rendered = f.render();
    assert(rendered.output[0].some(x => x !== 0));
    assert.equal(rendered.running, false);
    f.audio.tick();
    assert.equal(f.audio.devices.size, 0);
});

test('message mode reports about every 20 ms in steady playback, not every quantum', async () => {
    const f = await messageFixture();
    const chunk = Array(4096).fill(0.5); // the fake heap holds 4096 floats
    for (let i = 0; i < 375; ++i) {
        if (i % 32 === 0) f.queue(chunk);
        f.render();
    }
    assert(f.posted() <= 60, 'too many reports: ' + f.posted());
    assert(f.posted() >= 40, 'too few reports: ' + f.posted());
});

test('message mode PCM keeps its order across ring wrap and reports reuse one counters array', async () => {
    const f = await messageFixture({channels: 2});
    assert.equal(f.device.capacity, 32768);
    const input = [], output = [[], []];
    for (let k = 0; k < 20; ++k) { // 40960 frames: past the 32768-frame ring
        const chunk = Array.from({length: 4096}, (_, i) => ((k * 4096 + i) % 1009) / 1009);
        assert.equal(f.queue(chunk), 2048);
        input.push(...chunk);
        for (let i = 0; i < 16; ++i) {
            const rendered = f.render().output;
            output[0].push(...rendered[0]);
            output[1].push(...rendered[1]);
        }
    }
    const expected = Array.from(new Float32Array(input));
    assert.deepEqual(output[0], expected.filter((_, i) => i % 2 === 0));
    assert.deepEqual(output[1], expected.filter((_, i) => i % 2 === 1));
    assert(f.reports.length > 1);
    assert.equal(new Set(f.reports).size, 1, 'a report must not allocate a counters copy');
});

test('nodes of one rate share one filter table and 1:1 nodes build none', () => {
    const f = fixture({channels: 1, rate: 11025});
    const options = (rate) => ({processorOptions: {control: new SharedArrayBuffer(40),
        pcm: new SharedArrayBuffer(4096 * 4), channels: 1, rate}});
    assert.equal(new f.Processor(options(11025)).filter, f.processor.filter);
    assert.notEqual(new f.Processor(options(22050)).filter, f.processor.filter);
    assert.equal(new f.Processor(options(48000)).filter, null);
});

test('message mode reports at once when playback starts and when the ring empties', async () => {
    const f = await messageFixture();
    f.queue(Array(256).fill(0.5));
    for (let i = 0; i < 64 && f.device.node.processor.control[0] !== 256; ++i) f.render();
    assert.equal(f.device.node.processor.control[0], 256);
    assert.equal(f.audio.queued(f.device), 0);
    assert.equal(f.device.control[0], 256);
});

test('a draining close before the node exists still reaches the worklet', async () => {
    const f = await messageFixture({rate: 11025, beforeNode: ({audio, id, context}) => {
        context.HEAPF32.set([1]);
        assert.equal(audio.queue(id, 0, 1), 1);
        audio.close(id, true);
    }});
    let running = true;
    for (let i = 0; i < 64 && running; ++i) running = f.render().running;
    assert.equal(running, false, 'the processor must stop after the tail');
    f.audio.tick();
    assert.equal(f.audio.devices.size, 0);
});

// Bug: the page drained everything while the worklet module loaded, the node got the read position only,
// took write = 0 for about 4e9 queued frames and ran ahead of the writer for the rest of the session.
test('a node created after the page drained everything starts level with the writer', async () => {
    const f = await messageFixture({beforeNode: ({audio, id, context, advance}) => {
        context.HEAPF32.set(Array(480).fill(0.25));
        assert.equal(audio.queue(id, 0, 480), 480);
        advance(20); // 960 frames of silent drain: more than is queued
        audio.tick();
    }});
    f.pump();
    const processor = f.device.node.processor;
    assert.deepEqual([processor.control[0], processor.control[1]], [480, 480]);
    for (let i = 0; i < 4; ++i) {
        assert(f.render().output[0].every(x => x === 0));
    }
    assert.equal(processor.control[0], 480, 'nothing is queued: the read must not move');
    assert.equal(f.queue(Array(256).fill(0.5)), 256);
    const played = [];
    for (let i = 0; i < 64 && processor.control[0] !== 736; ++i) played.push(...f.render().output[0]);
    assert.equal(processor.control[0], 736);
    assert.equal(played.filter(x => x !== 0).length, 256);
    assert(played.every(x => x === 0 || x === 0.5));
    assert.equal(f.audio.queued(f.device), 0);
});

test('processor failure releases backpressure so a blocked writer can select SDL', () => {
    const f = fixture({channels: 1, capacity: 128});
    f.queue(Array(128).fill(0.5));
    assert.equal(f.library.bw_audio_queued(1), 128);
    f.audio.failed = true;
    assert.equal(f.library.bw_audio_queued(1), 0);
    assert.equal(f.audio.available(), false);
});

test('asynchronous module failure selects fallback and shutdown removes listeners', async () => {
    const f = fixture({moduleFailure: true});
    f.audio.devices.clear();
    f.audio.context = null;
    const id = f.audio.open(2, 48000, 1440);
    assert(id);
    await f.audio.loading;
    assert.equal(f.audio.available(), false);
    assert(f.errors.some(message => message.includes('blocked module')));
    assert.equal(f.listeners.size, 4);
    f.audio.shutdown();
    assert.equal(f.listeners.size, 0);
    assert.equal(f.audio.devices.size, 0);
});

test('11025 Hz resampling starts with a small packet and preserves pitch/amplitude', () => {
    const f = fixture({channels: 1, capacity: 4096, rate: 11025});
    const input = Array.from({length: 2048}, (_, i) => 0.5 * Math.sin(2 * Math.PI * 1000 * i / 11025));
    f.queue(input.slice(0, 128));
    const first = f.render().output[0];
    assert(first.some(x => Math.abs(x) > 0.4), 'A small packet must reach output without 512-frame staging');
    assert.equal(f.control[0], 29);
    f.queue(input.slice(128));
    const output = Array.from(first);
    for (let i = 0; i < 40; ++i) output.push(...f.render().output[0]);
    let error = 0;
    for (let i = 128; i < output.length; ++i) {
        error += (output[i] - 0.5 * Math.sin(2 * Math.PI * 1000 * i / 48000)) ** 2;
    }
    assert(Math.sqrt(error / (output.length - 128)) < 0.001);
    assert.equal(f.control[4], 0, 'Well-fed resampling must not starve');
});

test('resampling is continuous across callback sizes, ring wrap, and counter rollover', () => {
    const a = fixture({channels: 1, capacity: 4096, rate: 11025});
    const b = fixture({channels: 1, capacity: 4096, rate: 11025});
    b.control[0] = b.control[1] = -100;
    const input = Array.from({length: 2048}, (_, i) => Math.sin(i * 0.4));
    a.queue(input);
    b.queue(input);
    const actual = [], expected = [];
    for (let i = 0; i < 20; ++i) actual.push(...a.render(256).output[0]);
    for (let i = 0; i < 40; ++i) expected.push(...b.render(128).output[0]);
    assert.deepEqual(actual, expected);
    assert.equal(a.audio.queued(a.device), b.audio.queued(b.device));
});

test('downsampling filters frequencies above the output Nyquist frequency', () => {
    function rms(frequency) {
        const f = fixture({channels: 1, capacity: 4096, rate: 48000, outputRate: 16000});
        f.queue(Array.from({length: 3072}, (_, i) => Math.sin(2 * Math.PI * frequency * i / 48000)));
        const output = [];
        for (let i = 0; i < 7; ++i) output.push(...f.render().output[0]);
        return Math.sqrt(output.slice(128).reduce((sum, x) => sum + x * x, 0) / (output.length - 128));
    }
    assert(rms(1000) > 0.7);
    assert(rms(12000) < 0.01);
});

test('draining resampling emits the filter tail before releasing the node', () => {
    const f = fixture({channels: 1, rate: 11025});
    f.device.node = {disconnect() {}};
    f.queue([1]);
    f.audio.close(1, true);
    const rendered = f.render();
    assert(rendered.output[0].some(x => x !== 0));
    assert.equal(f.control[0], 1);
    assert.equal(f.control[9], 1);
    assert.equal(rendered.running, false);
    f.advance(10);
    assert.equal(f.audio.devices.size, 0);
});

test('a final short packet is consumed without waiting for the guest to close', () => {
    const f = fixture({channels: 1, rate: 11025});
    f.queue([1, 0, 0]);
    let nonzero = 0;
    for (let i = 0; i < 20; ++i) {
        const rendered = f.render();
        assert.equal(rendered.running, true);
        nonzero += rendered.output[0].filter(x => x !== 0).length;
    }
    assert(nonzero > 0);
    assert.equal(f.audio.queued(f.device), 0, 'WaveOut must be able to observe its final frames consumed');
    assert.equal(f.control[0], 3);
    assert.equal(f.control[9], 0, 'An idle stream remains open for the next sound');
    f.queue([0.5]);
    for (let i = 0; i < 20; ++i) f.render();
    assert.equal(f.control[0], 4);
    assert.equal(f.processor.tail, 0);
});

test('startup collects real PCM and short packets cannot wait forever', () => {
    const f = fixture({channels: 1, primeFrames: 960});
    f.queue([0.5]);
    for (let i = 0; i < 7; ++i) assert(f.render().output[0].every(x => x === 0));
    assert.equal(f.render().output[0][0], 0.5);
    assert.equal(f.control[0], 1);
    // Recovery must also time out instead of restarting its timer each quantum.
    f.queue([0.75]);
    for (let i = 0; i < 7; ++i) assert(f.render().output[0].every(x => x === 0));
    assert.equal(f.render().output[0][0], 0.75);
});

test('repeated starvation cannot change the published queue limit', () => {
    const f = fixture({channels: 1, rate: 11025});
    const initial = f.audio.snapshot().devices[0].targetQueueMs;
    for (let i = 1; i <= 6; ++i) {
        f.control[5] = i * 48000;
        f.control[1] = i * 11000;
        f.control[0] = f.control[1] - 220;
        f.control[3] = i * 1000;
        f.control[4] = i * 4;
        f.advance(1000);
        assert.equal(f.audio.snapshot().devices[0].targetQueueMs, initial);
        assert.equal(f.audio.queued(f.device), 220, 'Underrun telemetry must not consume queued PCM');
    }
});

test('initialization and reopening use the capacity negotiated by C++', async () => {
    const f = fixture();
    f.audio.devices.clear();
    f.audio.context = null;
    const first = f.library.bw_audio_open(1, 11025, 330);
    await f.audio.loading;
    assert.equal(f.audio.snapshot().devices[0].targetQueueMs, 330 * 1000 / 11025);
    f.audio.close(first, false);
    const second = f.library.bw_audio_open(2, 22050, 661);
    await f.audio.loading;
    assert.equal(f.audio.snapshot().devices[0].targetQueueMs, 661 * 1000 / 22050);
    assert.equal(f.library.bw_audio_status(second), 0);
});
