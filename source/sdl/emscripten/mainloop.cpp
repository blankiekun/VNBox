/*
 *  Copyright (C) 2012-2025  The BoxedWine Team
 *
 *  This program is free software; you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation; either version 2 of the License, or
 *  (at your option) any later version.
 *
 *  This program is distributed in the hope that it will be useful,
 *  but WITHOUT ANY WARRANTY; without even the implied warranty of
 *  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 *  GNU General Public License for more details.
 *
 *  You should have received a copy of the GNU General Public License
 *  along with this program; if not, write to the Free Software
 *  Foundation, Inc., 59 Temple Place - Suite 330, Boston, MA 02111-1307, USA.
 */

#ifdef __EMSCRIPTEN__
#include <emscripten/emscripten.h>
#include "boxedwine.h"
#include "knativesocket.h"
#include "kbrowsersocket.h"
#include "knativesystem.h"
#include "vnboxstats.h"
#include "vnboxparam.h"
#include "../../x11/x11.h"
#include <algorithm>
#include <new>
#include "kdspaudio_math.h"

#ifdef BOXEDWINE_MULTI_THREADED
#include "knativethread.h"
#include "../../x11/x11.h"

U32 getNextTimer();
void runTimers();

extern std::atomic<int> platformThreadCount;

static U32 lastTitleUpdate = 0;
static thread_local bool isMainThread;

extern int allocatedRamPages;

bool isMainthread() {
    return isMainThread;
}

static BString getSize(int pages)
{
    pages *= 4;
    if (pages < 2048) {
        return BString::valueOf(pages) + B("KB");
    }
    if (pages < 2048 * 1024) {
        return BString::valueOf(pages / 1024) + B("MB");
    }
    return BString::valueOf(pages / 1024 / 1024) + B("GB");
}
extern int allocatedRamPages;
void mainloop() {
    isMainThread = true;
    checkBrowserSocketEvents();
    if (XServer* server = XServer::getServer(true)) {
        // Direct X11 drawing can dirty a window without an XFlush (for example,
        // MDK Perf's 8-bit GDI graph). Present it on the normal redraw cadence
        // instead of waiting for mouse input to flush the guest's X display.
        server->draw();
    }
        U32 t = KSystem::getMilliesSinceStart();
        U32 nextTimer = getNextTimer();
        if (nextTimer == 0) {
            runTimers();
        }
           
        if (lastTitleUpdate + 5000 < t) {
            lastTitleUpdate = t;
            BString title;
            if (KSystem::title.length()) {
                title = KSystem::title;
            } else {
                title = B("BoxedWine " BOXEDWINE_VERSION_DISPLAY);
            }

            title.append(" ");
            title.append(getSize(allocatedRamPages));
	    emscripten_set_window_title(title.c_str());
        }
#ifdef BOXEDWINE_RECORDER
        BOXEDWINE_RECORDER_RUN_SLICE();
#endif
        if (!KNativeSystem::getCurrentInput()->processEvents()) {
            KNativeSystem::cleanup();
        }
}

void waitForProcessToFinish(const std::shared_ptr<KProcess>& process, KThread* thread) {
    BOXEDWINE_CRITICAL_SECTION_WITH_CONDITION(KSystem::processesCond);
    while (!process->isTerminated()) {
        BOXEDWINE_CONDITION_WAIT(KSystem::processesCond);
    }
}

#else

static U32 lastTitleUpdate = 0;
static int mainLoopTimingMode = -1;
static int mainLoopTimingValue = -1;
#ifdef BOXEDWINE_JSPI
// what boxedwine_tick returns: ms to wait before the next tick, or below 0 the next tick runs from a message, after a due
// frame but at most -1 - jspiTickDelay ms later (-1: at once)
static int jspiTickDelay = -1;
#endif
static U32 idleWaitMs = 16; // the idleWait= URL param: longest idle wait while no guest timer is due sooner

static void updateMainLoopTiming(bool idle) {
    int mode = EM_TIMING_SETTIMEOUT;
    int value = 1;
    // Keep yielding to the browser between slices without paying the nested
    // timer delay while guest work is available. Sleeping guests still use a
    // timer so they do not continuously post messages to the browser.
    if (!idle) {
        mode = EM_TIMING_SETIMMEDIATE;
    }
    if (idle) {
        // Browsers hold a timeout set from inside another timeout for at least 4 ms,
        // which would run a guest timer due sooner than that late, such as one of an
        // audio driver's 10 ms periods. A timeout set after a message is not held,
        // so wait for such a timer with one message and then one timeout.
        U32 nextTimer = getNextTimer();
        if (nextTimer < 4) {
            if (nextTimer == 0 || mainLoopTimingMode == EM_TIMING_SETTIMEOUT) {
                mode = EM_TIMING_SETIMMEDIATE;
            } else {
#ifdef BOXEDWINE_JSPI
                value = (int)nextTimer; // straight to setTimeout, which never fires early
#else
                value = (int)nextTimer + 1; // emscripten rounds the delay down
#endif
            }
        } else {
            // Sleep until the next guest timer (getNextTimer is taken after the tick, so the tick's
            // own run time is already left out), at most idleWaitMs: a sleeping guest used to be
            // woken every 1 ms. Input wakes the JSPI loop at once (doMainLoop).
            value = (int)std::min(nextTimer, idleWaitMs);
        }
        // a frame the fps cap held back is drawn by the next tick once it is due (not while hidden: nothing is drawn)
        XServer* server = XServer::getServer(true);
        if (server && server->isDisplayDirty && server->getRoot() && XServer::drawFps && !XServer::hidden && mode == EM_TIMING_SETTIMEOUT) {
            U64 now = KSystem::getMicroCounter();
            int due = XServer::nextDrawUs > now ? (int)((XServer::nextDrawUs - now + 999) / 1000) : 0;
            value = std::min(value, due);
        }
    }
#ifdef BOXEDWINE_JSPI
    // a busy guest waits for a due frame so the browser can paint, but not past its next timer; an idle guest whose timer is due runs at once
    jspiTickDelay = mode == EM_TIMING_SETTIMEOUT ? value : idle ? -1 : -1 - (int)std::min(getNextTimer(), 24u);
    mainLoopTimingMode = mode;
    mainLoopTimingValue = value;
    return;
#endif
    if (mode != mainLoopTimingMode || (mode == EM_TIMING_SETTIMEOUT && value != mainLoopTimingValue)) {
        emscripten_set_main_loop_timing(mode, mode == EM_TIMING_SETTIMEOUT ? value : 0);
        mainLoopTimingMode = mode;
        mainLoopTimingValue = value;
    }
}

static constexpr U32 MIPS_WINDOW = 20;
static U32 mipsSamples[MIPS_WINDOW] = {};
static U32 mipsSampleIndex = 0;
static U32 mipsSampleCount = 0;
static U32 mipsLogCount = 0;
static U64 mipsWarmTotal = 0;
static U32 mipsWarmCount = 0;

static U32 recordMipsSample(U32 mips, U32* minOut, U32* maxOut) {
    mipsSamples[mipsSampleIndex] = mips;
    mipsSampleIndex = (mipsSampleIndex + 1) % MIPS_WINDOW;
    if (mipsSampleCount < MIPS_WINDOW) {
        mipsSampleCount++;
    }
    U64 total = 0;
    U32 minVal = 0xffffffffu;
    U32 maxVal = 0;
    for (U32 i = 0; i < mipsSampleCount; ++i) {
        U32 s = mipsSamples[i];
        total += s;
        if (s < minVal) minVal = s;
        if (s > maxVal) maxVal = s;
    }
    if (minOut) *minOut = minVal;
    if (maxOut) *maxOut = maxVal;
    return mipsSampleCount ? (U32)((total + mipsSampleCount / 2) / mipsSampleCount) : mips;
}

bool isMainthread() {
    return true;
}

#if defined(BOXEDWINE_WASM_JIT) && !defined(BOXEDWINE_MULTI_THREADED)
void wasmJitOomTick(); // jitWasmCodeGen.cpp
#endif

void mainloop() {
    vnboxStatsTick(mainLoopTimingMode == EM_TIMING_SETTIMEOUT ? mainLoopTimingValue : -1); // stats=1 / prof=1
#if defined(BOXEDWINE_WASM_JIT) && !defined(BOXEDWINE_MULTI_THREADED)
    wasmJitOomTick();
#endif
    U64 startTime = KSystem::getMicroCounter();
    checkBrowserSocketEvents();
    bool idle = false;
    U32 t;
    U32 count=0;
    BString mipsTitle;
    while (1) {
        bool ran;
        try {
            ran = runSlice();
        } catch (const std::bad_alloc&) {
            // The heap is full (a page fault's RAM, a decoded op): the next tick would fail at the same eip for good,
            // frozen and silent. Stop the guest. A JS exception ends the tick loop (BOXEDWINE_JSPI) or the main loop.
            // Written files stay safe: IDBFS persists them from JS, without ticks.
            recoverRunSliceException();
            EM_ASM({
                var message = "VNBox ran out of memory and stopped the game. Reload the page to go on; files the game has already saved are kept.";
                if (typeof vnboxReport === "function") vnboxReport("player", message);
                throw new Error(message);
            });
        } catch (...) {
            if (!recoverRunSliceException()) {
                throw;
            }
            break;
        }

        KNativeSystem::tick();
#ifdef BOXEDWINE_RECORDER
        BOXEDWINE_RECORDER_RUN_SLICE();
#endif
#ifdef BOXEDWINE_MULTI_THREADED
        checkWaitingNativeSockets(0);
#endif
        if (!KNativeSystem::getCurrentInput()->processEvents()) {
            KNativeSystem::cleanup();
            return;
        }
        t = KSystem::getMilliesSinceStart();                
        if (lastTitleUpdate+1000 < t) {
            lastTitleUpdate = t;
            U32 mipsRaw = getMIPS();
            vnboxStatsMips = mipsRaw;
            U32 mipsMin = 0, mipsMax = 0;
            U32 mipsAvg = recordMipsSample(mipsRaw, &mipsMin, &mipsMax);
            mipsLogCount++;
            if (mipsLogCount >= MIPS_WINDOW) {
                mipsWarmTotal += mipsRaw;
                mipsWarmCount++;
            }
            U32 mipsWarmAvg = mipsWarmCount ? (U32)((mipsWarmTotal + mipsWarmCount / 2) / mipsWarmCount) : mipsAvg;
            if (mipsLogCount % 10 == 0) { // sample every second, log every 10th
                klog_fmt("[MIPS] count=%u raw=%u avg=%u min=%u max=%u warmAvg=%u warmSamples=%u",
                    mipsLogCount, mipsRaw, mipsAvg, mipsMin, mipsMax, mipsWarmAvg, mipsWarmCount);
            }
	    mipsTitle = B("BoxedWine ");
	    mipsTitle.append(mipsAvg);
	    mipsTitle.append(" MIPS");
	    emscripten_set_window_title(mipsTitle.c_str());
        }
        if (!ran) {
            idle = true;
            break;
        }
        U64 diff = KSystem::getMicroCounter() - startTime;

        KOpenGLPtr openGL = KNativeSystem::getOpenGL();
        if (diff>10000 || KNativeSystem::getScreen()->presentedSinceLastCheck() || (openGL && openGL->presentedSinceLastCheck())) {
            if (diff > 100000) {
                klog_fmt("ran main loop in %dms", (U32)diff / 1000);
            }
            break;
        }
    };
    static bool exited = false;
    // Running, not just listed: processes nobody waits on (the first one, Wine's services after
    // wineserver quits) stay listed as zombies, so the list never empties.
    if (!exited && KSystem::getRunningProcessCount() == 0) {
        // every guest process has exited (an installer finished): tell a page embedding the player
        exited = true;
        klog("all processes have exited");
        EM_ASM({ try { if (parent !== window) parent.postMessage({ type: "vnbox-exit" }, location.origin); } catch (e) { } });
    }
    updateMainLoopTiming(idle);
    vnboxStatsTickEnd(idle);
}

#endif

void vnboxStartFailed(const char* why) {
    klog_fmt("Unable to start: %s", why);
    EM_ASM({
        var why = UTF8ToString($0);
        if (typeof vnboxReport === "function") vnboxReport("boot", why);
        if (typeof gameFailed === "function" && !bootFailure) gameFailed("Unable to start: " + why); /* the first failure is the cause */
    }, why);
}

// The one reading path for VNBox URL options (vnboxparam.h).
int vnboxUrlInt(const char* name, int dflt, int lo, int hi, const char* env) {
    return EM_ASM_INT({
        var v = typeof vnboxParam === "function" ? vnboxParam(UTF8ToString($0)) : null;
        if (v == null && $4 && typeof process !== "undefined" && process.env) v = process.env[UTF8ToString($4)];
        v = parseInt(v, 10);
        return isNaN(v) ? $1 : Math.min($3, Math.max($2, v));
    }, name, dflt, lo, hi, env);
}

bool vnboxUrlIs(const char* name, const char* value, const char* env) {
    return EM_ASM_INT({
        var v = typeof vnboxParam === "function" ? vnboxParam(UTF8ToString($0)) : null;
        if (v == null && $2 && typeof process !== "undefined" && process.env) v = process.env[UTF8ToString($2)];
        return v === UTF8ToString($1) ? 1 : 0;
    }, name, value, env) != 0;
}

bool doMainLoop() {
    // Smoothness knobs, read before the guest runs. audioPeriod: frames per SDL audio callback
    // (the non-worklet audio path).
#ifndef BOXEDWINE_MULTI_THREADED
    idleWaitMs = vnboxUrlInt("idleWait", idleWaitMs, 1, 1000);
#endif
    XServer::drawFps = vnboxUrlInt("fps", XServer::drawFps, 0, 240); // frames shown per second at most, 0 = unlocked
    U32 period = vnboxUrlInt("audioPeriod", KDspAudioMath::sdlPeriodFrames, 256, 16384);
    KDspAudioMath::sdlPeriodFrames = 1u << (31 - __builtin_clz(period)); // a power of two, as SDL wants
    EM_ASM(
#ifndef SDL2
            SDL.defaults.copyOnLock = false;
            SDL.defaults.discardOnLock = true;
#endif
            //SDL.defaults.opaqueFrontBuffer = false;
    );
#ifdef BOXEDWINE_JSPI
    // JSPI needs every entry into wasm that may suspend to be a promising export, which
    // emscripten's main loop callback is not: drive mainloop from JS through one, never
    // re-entering while a tick is suspended, paced like updateMainLoopTiming paces
    // emscripten's loop (a message while the guest has work, a timeout while it sleeps).
    // Firefox runs a chain of messages ahead of painting (one frame per ~80 ms while the
    // guest is busy, during movies and loads): once a frame is due, the next busy tick waits for it.
    // Input during an idle wait or a wait for a frame runs the next tick right after the event's handlers have queued it
    // (one wait ends: the next busy tick waits for a frame again).
    // Mouse motion does not: moving over an idle screen would run a tick per event, the next timer takes it.
    // A hidden page gets no frames: the guest and audio keep running, nothing is drawn (vnbox_set_hidden),
    // a tick waiting for a frame goes on at once, and the next tick once visible draws the latest frame.
    // Firefox also stops frames in a display:none iframe, with document.hidden still false (a wrapper minimizing its
    // window). A frame not there after 24 ms (a frame and a half at 60 Hz) ends the wait, and no tick waits again until a
    // frame comes: not pacing, the guest runs flat out then, this only removes a wait that may never end. It was 100 ms:
    // a browser 2-4 frames late (34-63 ms seen) held the guest that long, and the audio worklet holds about 30-40 ms.
    // A guest timer due sooner (an audio driver's 10 ms period) ends the wait when it is due.
    EM_ASM({
        var tick = WebAssembly.promising(wasmExports["boxedwine_tick"]);
        var channel = new MessageChannel();
        var lastFrame = performance.now();
        var stopped = false; // the tick failed for good
        var noFrames = false;
        // Frames are asked for only while ticks are busy: an endless request keeps the browser's frame work (and a phone's
        // high refresh rate) going under a sleeping guest. watching: a frame is asked for. busySince: a busy tick since the last.
        var watching = true;
        var busySince = false;
        var frame = function() {
            if (stopped) return;
            noFrames = false;
            lastFrame = performance.now();
            watching = busySince;
            busySince = false;
            if (watching) requestAnimationFrame(frame);
        };
        var post = function() { channel.port2.postMessage(0); };
        var timer = 0;
        var wait = function(delay) { timer = setTimeout(function() { timer = 0; next(); }, delay); };
        var raf = 0; // the frame a tick waits for, which never comes once the page is hidden
        var rafLate = 0;
        var framed = function() { raf = 0; clearTimeout(rafLate); post(); };
        // raf and timer are only set after a tick resolved: waking never enters a tick while one is suspended.
        var wake = function() { if (timer) { clearTimeout(timer); wait(0); } else if (raf) { cancelAnimationFrame(raf); framed(); } };
        var visibility = function() {
            wasmExports["vnbox_set_hidden"](document.hidden ? 1 : 0);
            if (!document.hidden) wake();
            else if (raf) { cancelAnimationFrame(raf); framed(); }
        };
        document.addEventListener("visibilitychange", visibility);
        visibility(); // a player opened in a background tab
        // A GPU reset or a laptop's sleep can blank the 2D canvas, and an idle screen sends no frame by itself.
        var softwareCanvas = document.getElementById("boxedwine-webgl-canvas-0");
        if (softwareCanvas) softwareCanvas.addEventListener("contextrestored", function() { wasmExports["vnbox_canvas_lost"](); wake(); });
        "keydown keyup mousedown mouseup wheel touchstart touchend touchmove".split(" ").forEach(function(type) {
            window.addEventListener(type, wake, true);
        });
        var next = function() { tick().then(function(delay) {
            if (delay < -1) {
                busySince = true;
                // the first busy tick after a sleep: lastFrame is old because nobody asked, not because a frame is due
                if (!watching) { watching = true; lastFrame = performance.now(); requestAnimationFrame(frame); }
            }
            if (delay >= 0) wait(delay);
            else if (delay < -1 && !document.hidden && !noFrames && performance.now() - lastFrame > 12) {
                raf = requestAnimationFrame(framed);
                var limit = -1 - delay; // 24, or sooner when a guest timer is due: that one is not a missing frame
                rafLate = setTimeout(function() { if (limit == 24) noFrames = true; cancelAnimationFrame(raf); framed(); }, limit);
            }
            else post();
        }, function(e) {
#ifdef BOXEDWINE_HOST_WINED3D
            /* a trap or JS error in a host wined3d call: the guest gets an access violation (thunkHost.cpp) */
            if (!(e instanceof WebAssembly.Exception) && wasmExports["vnbox_wd3d_recover"]()) {
                console.log("[wined3d] recovered from: " + String(e) + (e && e.stack ? "\n" + e.stack : ""));
                post();
                return;
            }
#endif
            stopped = true;
            if (typeof gameFailed === "function") gameFailed("The game stopped: " + e + ". Reload to continue.");
            if (typeof vnboxReport === "function") vnboxReport("tick", String(e) + (e && e.stack ? "\n" + e.stack : "")); else console.error("tick failed: " + e); }); };
        channel.port1.onmessage = next;
        requestAnimationFrame(frame);
        next();
    });
    emscripten_exit_with_live_runtime();
#else
    emscripten_set_main_loop(mainloop, 0, 1);
#endif
    return false;
}
#ifdef BOXEDWINE_JSPI
void cdromRunQueuedInsert();
void hostFolderRunQueuedSync();
extern "C" EMSCRIPTEN_KEEPALIVE void vnbox_canvas_lost() {
    XServer::canvasLost = true;
    XServer* server = XServer::getServer(true);
    if (server) server->isDisplayDirty = true;
}
extern "C" EMSCRIPTEN_KEEPALIVE void vnbox_set_hidden(int hidden) {
    bool shownAgain = XServer::hidden && !hidden; // not every browser signals a lost 2D canvas: one frame per tab return
    XServer::hidden = hidden != 0;
    if (shownAgain) vnbox_canvas_lost();
}
extern "C" EMSCRIPTEN_KEEPALIVE int boxedwine_tick() {
    cdromRunQueuedInsert();
    hostFolderRunQueuedSync();
    mainloop();
    return jspiTickDelay;
}
#endif
#endif
