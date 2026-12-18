// stats=1's slow GL call log (source/kernel/vnboxstats.cpp), the production EM_JS bodies run as shipped: a host GL /
// WebGL / wined3d call over 5 ms is logged by name, at most 4 lines per [stats] window, and the window's count and
// slowest call go in the [stats] line. The GL counter report itself is testWebGLCounters.mjs.
import assert from 'node:assert/strict';
import {readFileSync} from 'node:fs';
import test from 'node:test';
import vm from 'node:vm';

const read = (file) => readFileSync(new URL('../../source/' + file, import.meta.url), 'utf8');
const stats = read('kernel/vnboxstats.cpp');
function body(name) {
    const match = stats.match(new RegExp(`EM_JS\\(void,\\s*${name},\\s*\\(([^)]*)\\),\\s*\\{([\\s\\S]*?)\\n\\}\\);`));
    assert.ok(match, 'production ' + name);
    const params = match[1].split(',').map((p) => p.trim().split(/\s+/).pop()).filter(Boolean);
    return `(function(${params.join(',')}) {${match[2]}\n})`;
}

function page() {
    const lines = [];
    let line = null;
    const context = vm.createContext({
        Module: {}, out: (s) => lines.push(s), UTF8ToString: (p) => p,
        stringToUTF8: (s) => { line = s; },
    });
    const slow = vm.runInContext(body('statsSlowGlJs'), context);
    const part = vm.runInContext(body('statsJsPart'), context);
    return {lines, slow, window: () => (part(0, 640, 2), line)};
}

test('logs the first 4 slow calls of a window by name and counts the rest with the slowest', () => {
    const p = page();
    p.slow('present glFlush', 6.25);
    p.slow('present SDL_GL_SwapWindow', 22.04);
    for (let i = 0; i < 8; i++) p.slow('glXSwapBuffers', 7);
    assert.deepEqual(p.lines, ['[slowgl] present glFlush 6.3ms', '[slowgl] present SDL_GL_SwapWindow 22.0ms',
        '[slowgl] glXSwapBuffers 7.0ms', '[slowgl] glXSwapBuffers 7.0ms']);
    assert.match(p.window(), / \| slowGl>5ms=10 max present SDL_GL_SwapWindow 22\.0ms( |$)/);
});

test('each window starts over: count, slowest and the 4 logged lines', () => {
    const p = page();
    for (let i = 0; i < 6; i++) p.slow('glFinish', 9);
    p.window();
    assert.match(p.window(), / \| slowGl>5ms=0( |$)/);
    p.slow(0, 5.5); // no name: an int99 index without one
    assert.equal(p.lines.length, 5);
    assert.equal(p.lines[4], '[slowgl] ? 5.5ms');
    assert.match(p.window(), /slowGl>5ms=1 max \? 5\.5ms/);
});

test('the present times its flush, swap and canvas steps one by one', () => {
    const sdlgl = read('opengl/sdl/sdlgl.cpp');
    for (const step of ['showWindow', 'glFlush', 'thread canvas copy', 'SDL_GL_SwapWindow', 'resizeWebGLCanvas']) {
        assert.ok(sdlgl.includes(`vnboxStatSlowGl("present ${step}"`), step);
    }
    assert.match(read('opengl/glcommon.cpp'), /vnboxStatGl\([^;]*GLCallCounters::name\(index\)\);/);
    assert.match(read('wined3d/thunkHost.cpp'), /vnboxStatSlowGl\([^;]*wd3d_call_names\[id\], start, seq\);/);
    // an outer call (glXSwapBuffers, a wined3d present) holding a recorded step is not recorded again
    assert.match(stats, /if \(ms > 5 && seq == vnboxSlowGlSeq\) vnboxStatSlowGlRecord/);
    assert.match(read('../include/vnboxstats.h'), /start && seq == vnboxSlowGlSeq/);
});
