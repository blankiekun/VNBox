// The browser main loop (source/sdl/emscripten/mainloop.cpp), run as shipped with the browser's clocks and the
// wasm tick stubbed. That input gets past the page's own handlers to this loop is testBrowserMouseButtons.mjs.
import assert from 'node:assert/strict';
import {readFileSync} from 'node:fs';
import test from 'node:test';
import vm from 'node:vm';

const source = readFileSync(process.argv[2] || new URL('../../source/sdl/emscripten/mainloop.cpp', import.meta.url), 'utf8');
const start = source.indexOf('var tick = WebAssembly.promising');
const end = source.indexOf('    });', source.indexOf('requestAnimationFrame(frame);\n        next();', start));
assert(start >= 0 && end > start);
const code = source.slice(start, end).replace(/#ifdef[\s\S]*?#endif/g, '');

const busy = -1 - 24; // a busy tick with no guest timer due within the longest frame wait

function browser({hidden = false} = {}) {
    let now = 0, ids = 0;
    const timers = new Map(), frames = new Map(), messages = [], listeners = new Map(), ticks = [];
    const failed = [], reported = [], hiddenCalls = [];
    const flush = () => new Promise(resolve => setImmediate(resolve));
    const channel = {port1: {onmessage: null}, port2: {postMessage: () => messages.push(1)}};
    const document = {hidden, addEventListener: (type, f) => listeners.set(type, f), getElementById: () => null};
    vm.runInContext(code, vm.createContext({
        document, performance: {now: () => now},
        window: {addEventListener: (type, f) => listeners.set(type, f)},
        MessageChannel: function() { return channel; },
        WebAssembly: {promising: () => () => new Promise((resolve, reject) => ticks.push({resolve, reject}))},
        wasmExports: {boxedwine_tick() {}, vnbox_set_hidden: h => hiddenCalls.push(h)},
        setTimeout: (f, ms) => (timers.set(++ids, {f, at: now + ms}), ids),
        clearTimeout: id => timers.delete(id),
        requestAnimationFrame: f => (frames.set(++ids, f), ids),
        cancelAnimationFrame: id => frames.delete(id),
        gameFailed: text => failed.push(text), vnboxReport: (source, text) => reported.push(source),
    }));
    return {document, ticks, timers, frames, messages, failed, reported, hiddenCalls, listeners,
        // Ends the running tick, with the delay it asked for or an error, then lets the page react.
        async finish(delay) { ticks.at(-1).resolve(delay); await flush(); },
        async fail(error) { ticks.at(-1).reject(error); await flush(); },
        // Runs what is due up to ms from now: timers, then posted messages.
        async advance(ms) {
            now += ms;
            for (const [id, timer] of [...timers]) if (timer.at <= now) { timers.delete(id); timer.f(); }
            while (messages.length) { messages.pop(); channel.port1.onmessage(); }
            await flush();
        },
        async paint() { for (const [id, f] of [...frames]) { frames.delete(id); f(); } await this.advance(0); },
        input: type => listeners.get(type)(),
        hide(h) { document.hidden = h; listeners.get('visibilitychange')(); },
    };
}

for (const type of ['keydown', 'keyup', 'mousedown', 'mouseup', 'wheel', 'touchstart', 'touchend', 'touchmove']) {
    // The bug: input during an idle wait sat until the timer, a click answered up to a whole wait late.
    test(`${type} during an idle wait runs the next tick at once`, async () => {
        const b = browser();
        await b.finish(1000);
        assert.equal(b.ticks.length, 1);
        b.input(type);
        await b.advance(0);
        assert.equal(b.ticks.length, 2);
        assert.equal(b.timers.size, 0); // the long wait is gone, or it would run one more tick later
    });
}

// The bug: a click during a busy tick's wait for a frame sat until the frame or the 24 ms limit.
test('a click during a wait for a frame runs the next tick at once, and the next busy tick waits again', async () => {
    const b = browser();
    await b.advance(20);
    await b.finish(busy);
    assert.equal(b.frames.size, 2); // the frame loop's and the wait's
    b.input('mousedown');
    await b.advance(0);
    assert.equal(b.ticks.length, 2);
    assert.equal(b.frames.size, 1); // the wait's frame is cancelled
    assert.equal(b.timers.size, 0); // and its 24 ms limit, which would have stopped frame waits (noFrames)
    await b.finish(busy); // one wait ended, waiting is not disabled: Firefox still gets frames to paint
    await b.advance(0);
    assert.equal(b.ticks.length, 2);
    await b.paint();
    assert.equal(b.ticks.length, 3);
});

// The bug it would catch: a tick per event, which pegs the CPU for moving the mouse over a waiting screen.
test('mouse motion does not wake an idle wait', async () => {
    const b = browser();
    await b.finish(1000);
    assert.equal(b.listeners.has('mousemove'), false);
});

// The bug: a second tick entering wasm while the first is suspended corrupts the guest (see the comment in mainloop.cpp).
test('input while a tick is running does not start another', async () => {
    const b = browser();
    b.input('mousedown');
    await b.advance(1000);
    assert.equal(b.ticks.length, 1);
    await b.finish(1000);
    await b.advance(1000);
    assert.equal(b.ticks.length, 2);
    b.input('keydown'); // the timer has fired: this tick is the running one
    await b.advance(1000);
    assert.equal(b.ticks.length, 2);
});

// The bug: a guest with work queued behind a frame that never comes, stopped for as long as the page is hidden.
test('hiding the page ends a wait for a frame, and hidden ticks wait for none', async () => {
    const b = browser();
    await b.advance(20);
    await b.finish(busy);
    assert.equal(b.frames.size, 2); // the frame loop's and the wait's
    await b.advance(0);
    assert.equal(b.ticks.length, 1);
    b.hide(true);
    assert.deepEqual(b.hiddenCalls.at(-1), 1);
    await b.advance(0);
    assert.equal(b.ticks.length, 2);
    await b.advance(20);
    await b.finish(busy);
    await b.advance(0);
    assert.equal(b.ticks.length, 3);
});

// The bug: a page hidden while it sleeps, then shown: its next tick waits out the whole idle timer with a stale screen.
test('showing the page wakes an idle wait', async () => {
    const b = browser({hidden: true});
    assert.deepEqual(b.hiddenCalls, [1]); // a player opened in a background tab
    await b.finish(1000);
    b.hide(false);
    assert.deepEqual(b.hiddenCalls, [1, 0]);
    await b.advance(0);
    assert.equal(b.ticks.length, 2);
});

// The bug: Firefox gives a display:none iframe no frames with document.hidden false: without the limit the guest stops for good.
test('a frame that never comes ends the wait at 24 ms, and no tick waits again until a frame comes', async () => {
    const b = browser();
    await b.advance(20);
    await b.finish(busy);
    await b.advance(23);
    assert.equal(b.ticks.length, 1);
    await b.advance(1);
    assert.equal(b.ticks.length, 2);
    await b.advance(20);
    await b.finish(busy); // no frames: straight on
    await b.advance(0);
    assert.equal(b.ticks.length, 3);
    await b.paint();    // frames are back: the wait is back
    await b.advance(20);
    await b.finish(busy);
    await b.advance(0);
    assert.equal(b.ticks.length, 3);
});

// The bug: an idle guest whose timer was due (an audio driver's 10 ms period) waited behind the next frame, up to 24 ms.
test('an idle tick whose timer is due runs the next tick at once, not after a frame', async () => {
    const b = browser();
    await b.advance(20);
    await b.finish(-1);
    await b.advance(0);
    assert.equal(b.ticks.length, 2);
    assert.equal(b.frames.size, 1); // only the frame loop's
});

// The bug: a busy guest's timer due sooner than the frame (an audio driver's 10 ms period) waited behind it, up to 24 ms.
test('a guest timer due during a wait for a frame runs the next tick when due, and frames are still waited for', async () => {
    const b = browser();
    await b.advance(20);
    await b.finish(-1 - 5);
    await b.advance(4);
    assert.equal(b.ticks.length, 1);
    await b.advance(1);
    assert.equal(b.ticks.length, 2);
    assert.equal(b.frames.size, 1); // the wait's frame is cancelled: only the frame loop's
    await b.finish(busy); // not taken for a missing frame: the next busy tick still waits
    await b.advance(0);
    assert.equal(b.ticks.length, 2);
    await b.paint();
    assert.equal(b.ticks.length, 3);
});

// The bug: the frame loop asked for the next frame forever, so a sleeping guest kept the browser drawing at the screen's rate.
test('a sleeping guest asks for no frames, and the first busy tick asks again without waiting for one', async () => {
    const b = browser();
    await b.finish(1000);
    await b.paint();
    assert.equal(b.frames.size, 0);
    await b.advance(1000);
    await b.finish(busy);
    assert.equal(b.frames.size, 1); // the frame loop's, not a wait's
    await b.advance(0);
    assert.equal(b.ticks.length, 3);
    await b.advance(13); // still busy with no frame since: this one waits
    await b.finish(busy);
    assert.equal(b.frames.size, 2);
    await b.advance(0);
    assert.equal(b.ticks.length, 3);
    await b.paint();
    assert.equal(b.ticks.length, 4);
    await b.finish(1000);
    await b.paint();
    assert.equal(b.frames.size, 0);
});

// The bug: a loop going on after the wasm trapped, or a dead page with no message.
test('a failed tick says so and is the last', async () => {
    const b = browser();
    await b.fail(new Error('trap'));
    assert.match(b.failed[0], /trap/);
    assert.deepEqual(b.reported, ['tick']);
    await b.advance(1000);
    await b.paint();
    assert.equal(b.ticks.length, 1);
    assert.equal(b.frames.size, 0);
});
