/*
 *  Copyright (C) 2012-2026  The BoxedWine Team
 *
 *  This program is free software; you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation; either version 2 of the License, or
 *  (at your option) any later version.
 */

#include "boxedwine.h"

#ifdef __TEST
#include "../cpu/testCPU.h"
#include "../../x11/x11.h"
#include "../../../tools/x11/X11_def.h"
#include "knativesystem.h"

static BOXEDWINE_MUTEX paletteTestMutex;

static void initPaletteTestServer() {
    // The CPU test runner has no native screen. Allocate the headless backing
    // screen before XServer queries its default depth; no SDL window is made.
    if (!KNativeSystem::getScreen()) KNativeSystem::initWindow(640, 480, 8, 100, 100, B("0"), 0, 0);
}

extern void x11_init();

void testX11ConcurrentInitialization() {
    extern Int99Callback int9BCallback[];
    extern U32 int9BCallbackSize;
    std::atomic<bool> valid(true);
    auto initializeAndCheck = [&]() {
        for (U32 attempt = 0; attempt < 32; ++attempt) {
            x11_init();
            U32 keycode = XKeyboard::keysymToKeycode(XK_a);
            const char* name = XKeyboard::getKeysymName(XK_Escape);
            if (!keycode || XKeyboard::keycodeToKeysym(keycode, 0) != XK_a ||
                XKeyboard::keycodeToKeysym(keycode, 1) != XK_A ||
                !name || strcmp(name, "Escape") ||
                int9BCallbackSize != X11_COUNT || !int9BCallback[X11_CREATE_IMAGE] ||
                !int9BCallback[X11_GET_WM_HINTS]) {
                valid = false;
            }
        }
    };
#if defined(BOXEDWINE_MULTI_THREADED) && !defined(__EMSCRIPTEN__)
    // Release all callers together while the process-wide tables are still cold.
    constexpr U32 workerCount = 16;
    std::mutex mutex;
    std::condition_variable condition;
    U32 ready = 0;
    bool start = false;
    std::vector<std::thread> workers;
    for (U32 i = 0; i < workerCount; ++i) {
        workers.emplace_back([&]() {
            {
                std::unique_lock<std::mutex> lock(mutex);
                ++ready;
                condition.notify_all();
                condition.wait(lock, [&]() { return start; });
            }
            initializeAndCheck();
        });
    }
    {
        std::unique_lock<std::mutex> lock(mutex);
        condition.wait(lock, [&]() { return ready == workerCount; });
        start = true;
    }
    condition.notify_all();
    for (auto& worker : workers) worker.join();
#else
    initializeAndCheck();
#endif
    if (!valid) testFail("X11 initialization did not publish complete keyboard and callback tables");
}

void testCapturedMouseSensitivity() {
    CapturedMouse mouse;
    auto position = [&](int rawX, int rawY, int expectedX, int expectedY) {
        int x = rawX, y = rawY;
        mouse.map(x, y);
        if (x != expectedX || y != expectedY) testFail("Captured mouse %d,%d -> %d,%d, expected %d,%d", rawX, rawY, x, y, expectedX, expectedY);
    };
    mouse.configure(true, false, true, 50);
    position(321, 238, 321, 238); // A grab alone is not relative input.
    mouse.warp(319, 239); // Alice's recenter point.
    position(329, 229, 324, 234);
    position(329, 229, 324, 234); // Queries and events must not count twice.
    mouse.warp(319, 239);
    for (int i = 0; i < 100; ++i) {
        position(320, 238, 319 + i % 2, 239 - i % 2);
        position(320, 238, 319 + i % 2, 239 - i % 2);
        mouse.warp(319, 239);
        position(319, 239, 319, 239); // Warp event contributes no movement.
    }
    // Both signs, direction changes, and changing the warp target.
    position(318, 240, 319, 239);
    mouse.warp(500, 400);
    position(501, 399, 500, 400);
    mouse.configure(true, false, true, 200);
    mouse.warp(319, 239);
    position(324, 236, 329, 233);
    for (int i = 0; i < 100; ++i) {
        mouse.warp(319, 239);
        position(319, 239, 319, 239);
    }
    // Visible menus, release, focus loss, and 100% all bypass the transform.
    for (int mode = 0; mode < 4; ++mode) {
        mouse.configure(mode != 0, mode == 1, mode != 2, mode == 3 ? 100 : 50);
        mouse.warp(319, 239);
        position(329, 229, 329, 229);
        mouse.configure(true, false, true, 50);
        position(329, 229, 329, 229); // No old anchor on reentry.
        mouse.warp(319, 239);
        position(320, 238, 319, 239); // No old remainder either.
    }
    mouse.reset(); // Resolution/presentation change.
    position(329, 229, 329, 229);
    mouse.configure(true, false, true, 0); // Legacy default.
    mouse.warp(319, 239);
    position(329, 229, 329, 229);
    mouse.configure(true, false, true, 1000);
    mouse.warp(0, 0);
    position(INT32_MAX, INT32_MIN, INT32_MAX, INT32_MIN); // Saturate, never wrap.
}

void testX11ImageIncludeInferiors() {
	// No global X server or native window is needed for these backing-store
	// checks. The test windows retain dirty state locally.
	class ImageWindow : public XWindow {
	public:
		using XWindow::XWindow;
		void setDirty() override { isDirty = true; }
	};
	testNewInstruction(0);
	VisualPtr visual = std::make_shared<Visual>();
	visual->bits_per_rgb = 32;
	auto parent = std::make_shared<ImageWindow>(0, nullptr, 8, 6, 32, 50, 60, InputOutput, 0, visual);
	auto child = std::make_shared<ImageWindow>(0, parent, 4, 3, 32, 2, 1, InputOutput, 0, visual);
	auto nested = std::make_shared<ImageWindow>(0, child, 2, 2, 32, 1, 1, InputOutput, 0, visual);
	auto partial = std::make_shared<ImageWindow>(0, parent, 4, 3, 32, 5, 4, InputOutput, 0, visual);
	auto unmapped = std::make_shared<ImageWindow>(0, parent, 2, 2, 32, 0, 0, InputOutput, 0, visual);
	auto otherDepth = std::make_shared<ImageWindow>(0, parent, 2, 2, 24, 0, 0, InputOutput, 0, visual);
	std::vector<XWindowPtr> children = {child, nested, partial, unmapped, otherDepth};
	for (const auto& window : children) {
		window->isMapped = window != unmapped;
		window->addToParent();
	}
	XGCPtr gc = std::make_shared<XGC>(parent);
	for (U32 y = 0; y < 8; ++y) {
		for (U32 x = 0; x < 8; ++x) {
			testContext().memory->writed(TEST_HEAP_ADDRESS + (y * 8 + x) * 4, 0x100000 + y * 100 + x);
		}
	}
	auto upload = [&]() {
		if (parent->copyImageData(testContext().thread, gc, TEST_HEAP_ADDRESS, 32, 32, 1, 1, 1, 1, 5, 4) != Success) {
			testFail("X11 image upload failed");
		}
	};
	upload(); // ClipByChildren must not overwrite the child backing stores.
	for (const auto& window : children) {
		for (U32 i = 0; i < window->getDataSize(); ++i) {
			if (window->getData()[i]) testFail("ClipByChildren changed a child image");
		}
	}
	gc->values.subwindow_mode = IncludeInferiors;
	auto check = [&](S32 left, S32 top, S32 right, S32 bottom) {
		for (const auto& window : children) {
			S32 ox = 0, oy = 0;
			window->windowToScreen(ox, oy);
			ox -= 50; oy -= 60;
			for (U32 y = 0; y < window->height(); ++y) {
				for (U32 x = 0; x < window->width(); ++x) {
					S32 px = ox + x, py = oy + y;
					U32 expected = window != unmapped && window != otherDepth && px >= left && px < right && py >= top && py < bottom
						? 0x100000 + py * 100 + px : 0;
					U32 actual;
					memcpy(&actual, window->getData() + y * window->getBytesPerLine() + x * 4, 4);
					if (actual != expected) testFail("IncludeInferiors child pixel mismatch at %u,%u: %x != %x", x, y, actual, expected);
				}
			}
		}
	};
	upload();
	check(1, 1, 6, 5);
	// The clip is in the parent's coordinates for the children too.
	for (const auto& window : children) memset(window->getData(), 0, window->getDataSize());
	XRectangle clip; clip.x = 2; clip.y = 1; clip.width = 3; clip.height = 2;
	gc->hasClipRects = true; gc->clip_rects = {clip};
	gc->values.clip_x_origin = 1; gc->values.clip_y_origin = 1;
	upload();
	check(3, 2, 6, 4);
	if (gc->values.clip_x_origin != 1 || gc->values.clip_y_origin != 1) testFail("Image upload changed the clip origin");
	// Break the parent/child shared-pointer ownership in this isolated tree.
	for (auto it = children.rbegin(); it != children.rend(); ++it) (*it)->removeFromParent();
}

void testX11ImageScanlinePadding() {
    x11_init();
    testNewInstruction(0);
    CPU* cpu = testContext().cpu;
    KMemory* memory = cpu->memory;
    const struct { U32 width, depth, pad, suppliedPitch, expectedPitch; } cases[] = {
        {153, 32, 32, 0, 612}, // Wine's partial GDI text upload.
        {154, 24, 32, 0, 616}, {1, 32, 32, 0, 4},
        {5, 16, 32, 0, 12}, {3, 8, 32, 0, 4},
        {3, 8, 16, 0, 4}, {3, 8, 8, 0, 3},
        {1, 1, 8, 0, 1}, {9, 1, 8, 0, 2},
        {17, 1, 16, 0, 4}, {33, 1, 32, 0, 8},
        {153, 32, 32, 1024, 1024} // Preserve an explicit client stride.
    };
    for (const auto& row : cases) {
        U32 args[] = {0, 0, row.depth, ZPixmap, 0, TEST_HEAP_ADDRESS,
            row.width, 3, row.pad, row.suppliedPitch};
        for (U32 i = 0; i < 10; ++i) {
            memory->writed(cpu->seg[SS].address + cpu->reg[4].u32 + (i + 1) * 4, args[i]);
        }
        callX11(cpu, X11_CREATE_IMAGE);
        U32 address = EAX;
        if (!address) { testFail("XCreateImage failed"); continue; }
        XImage image;
        XImage::read(memory, address, &image);
        if ((U32)image.bytes_per_line != row.expectedPitch) {
            testFail("XCreateImage width=%u depth=%u pad=%u stride=%d expected=%u",
                row.width, row.depth, row.pad, image.bytes_per_line, row.expectedPitch);
        }
        if (row.width == 153 && !row.suppliedPitch) {
            // A row-dependent pattern catches the observed shifted scanlines
            // through the actual image-upload operation, beyond header checks.
            for (U32 y = 0; y < 3; ++y) {
                for (U32 x = 0; x < 153; ++x) {
                    memory->writed(TEST_HEAP_ADDRESS + (y * 153 + x) * 4, 0x11000000 + y * 0x10000 + x);
                }
            }
            VisualPtr visual = std::make_shared<Visual>();
            visual->bits_per_rgb = 32;
            auto drawable = std::make_shared<XDrawable>(153, 3, 32, visual, false, false);
            auto gc = std::make_shared<XGC>(drawable);
            if (drawable->putImage(cpu->thread, gc, &image, 0, 0, 0, 0, 153, 3) != Success) {
                testFail("XCreateImage test upload failed");
            }
            U32 incorrect = 0;
            for (U32 y = 0; y < 3; ++y) {
                for (U32 x = 0; x < 153; ++x) {
                    U32 pixel;
                    memcpy(&pixel, drawable->getData() + y * drawable->getBytesPerLine() + x * 4, 4);
                    incorrect += pixel != 0x11000000 + y * 0x10000 + x;
                }
            }
            if (incorrect) testFail("XCreateImage shifted %u uploaded pixels", incorrect);
        }
        cpu->thread->process->free(address);
    }
}

void testXInputValuatorLayout() {
	testNewInstruction(0);
	KMemory* memory = testContext().memory;
	const U32 address = TEST_HEAP_ADDRESS;
	for (U32 offset = 0; offset < 52; offset += 4) memory->writed(address + offset, 0xcccccccc);
	XIValuatorClassInfo::write(memory, address, XIValuatorClass, 7, 1, 42, -10.5, 123.25, 17.75, 300, XIModeRelative);
	long2Double value;
	value.l = memory->readq(address + 32);
	if (value.d != 17.75 || memory->readd(address + 40) != 300 || memory->readd(address + 44) != XIModeRelative) {
		testFail("XInput valuator value, resolution, or relative mode has wrong guest ABI offset");
	}
	if (memory->readd(address + 48) != 0xcccccccc) testFail("XInput valuator write overran guest structure");
}

// Bug: a game's huge hidden popup asked for 1.6 GB and ended the emulator, and 32768x32768 wrapped the
// size to 0, kept w and h, and writes then landed at the bottom of wasm memory.
void testX11OversizedDrawable() {
    BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(paletteTestMutex);
    x11_init();
    testNewInstruction(0);
    initPaletteTestServer();
    auto server = XServer::getServer();
    auto thread = testContext().thread;
    auto visual = std::make_shared<Visual>();
    visual->bits_per_rgb = 32;
    const U32 sizes[][2] = {{20000, 20000}, {32768, 32768}, {0x40000000, 4}, {4, 0xffffffff}};
    auto small = server->createNewPixmap(2, 2, 32, visual);
    auto gc = server->createGC(small);
    memset(small->getData(), 0x5a, small->getDataSize());
    for (const auto& size : sizes) {
        auto big = server->createNewPixmap(size[0], size[1], 32, visual);
        if (big->getData() || big->getDataSize() || big->getBytesPerLine()) testFail("Oversized drawable has pixels");
        if (big->width() != size[0] || big->height() != size[1]) testFail("Oversized drawable lost its size");
        if (big->copyImageData(thread, gc, TEST_HEAP_ADDRESS, 4, 32, 0, 0, 0, 0, 1, 1) != Success ||
            big->copy(thread, gc, small, 0, 0, 2, 2, 0, 0) != Success ||
            small->copy(thread, gc, big, 0, 0, 2, 2, 0, 0) != Success ||
            big->fillRectangle(thread, gc, 0, 0, 2, 2) != Success ||
            big->drawLine(thread, gc, 0, 0, 2, 2) != Success)
            testFail("Drawing on an oversized drawable failed");
        for (U32 i = 0; i < small->getDataSize(); ++i) {
            if (small->getData()[i] != 0x5a) testFail("Copy from an oversized drawable changed the target");
        }
        // Shrinking must give it pixels again, growing must drop them.
        big->setSize(3, 3);
        if (!big->getData() || big->getDataSize() != 36 || big->getBytesPerLine() != 12) testFail("Resized drawable has no pixels");
        big->setSize(size[0], size[1]);
        if (big->getData() || big->getBytesPerLine()) testFail("Oversized resize kept pixels");
        server->removePixmap(big->id);
    }
    server->removeGC(gc->id);
    server->removePixmap(small->id);
}

// Each of these stopped the emulator or read host memory out of bounds when a guest passed it.
void testX11BadGuestValues() {
    BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(paletteTestMutex);
    x11_init();
    testNewInstruction(0);
    initPaletteTestServer();
    auto server = XServer::getServer();
    auto root = server->getRoot();
    auto thread = testContext().thread;
    auto memory = thread->memory;
    CPU* cpu = testContext().cpu;
    auto call = [&](U32 function, std::initializer_list<U32> args) {
        U32 i = 1;
        for (U32 arg : args) memory->writed(cpu->seg[SS].address + cpu->reg[4].u32 + i++ * 4, arg);
        callX11(cpu, function);
        return EAX;
    };
    // width * height * 4 wrapped to 0, so the guest got a tiny image that claims a huge size.
    if (call(X11_CURSOR_IMAGE_CREATE, {0x8000, 0x8000}) || call(X11_CURSOR_IMAGE_CREATE, {0x10000, 0x10000}))
        testFail("XcursorImageCreate accepted a size that overflows");
    if (!call(X11_CURSOR_IMAGE_CREATE, {X_CURSOR_MAX_SIDE, 1})) testFail("XcursorImageCreate refused a legal size");
    // colors[pixel] had no bound (FreeColors and StoreColor check theirs).
    U32 colors = TEST_HEAP_ADDRESS;
    memory->writed(colors, MAX_COLORMAP_SIZE);
    if (call(X11_QUERY_COLORS, {0, root->colorMap->id, colors, 1}) != BadValue) testFail("XQueryColors accepted a pixel past the map");
    memory->writed(colors, MAX_COLORMAP_SIZE - 1);
    if (call(X11_QUERY_COLORS, {0, root->colorMap->id, colors, 1}) != Success) testFail("XQueryColors refused the last pixel");
    // A null Visual or display reached createNewWindow, a null attributes pointer reached setAttributes.
    U32 display = server->openDisplay(thread);
    U32 badVisual = TEST_HEAP_ADDRESS + 256;
    auto visual = std::make_shared<Visual>();
    visual->visualid = 0xfffffff0;
    visual->write(memory, badVisual);
    if (call(X11_CREATE_WINDOW, {display, root->id, 0, 0, 2, 2, 0, 32, InputOutput, badVisual, 0, 0})) testFail("XCreateWindow accepted an unknown visual");
    U32 notDisplay = TEST_HEAP_ADDRESS + 1024;
    for (U32 i = 0; i < sizeof(Display); i += 4) memory->writed(notDisplay + i, 0xfffffff0);
    if (call(X11_CREATE_WINDOW, {notDisplay, root->id, 0, 0, 2, 2, 0, 32, InputOutput, CopyFromParent, 0, 0})) testFail("XCreateWindow accepted a bad display");
    if (call(X11_CHANGE_WINDOW_ATTRIBUTES, {display, root->id, CWEventMask, 0}) != BadValue) testFail("XChangeWindowAttributes accepted null attributes");
    // None on the root left it no cursor, and every window's getCursor ends there.
    if (call(X11_DEFINE_CURSOR, {display, root->id, None}) != Success || !root->cursor) testFail("XDefineCursor(root, None) dropped the root cursor");
}

// Bug: IntlRo, IntlYen, Convert, NonConvert, KanaMode, Lang1 and Lang2 had no row here, so the keys were lost.
// The SDL numbers are the ones in the page's key table (knativeinputSDL.cpp).
void testX11JisKeys() {
    x11_init();
    const struct { U32 sdl, keysym, keysymShift; } keys[] = {
        {135, XK_backslash, XK_underscore}, {137, XK_backslash, XK_bar}, {136, XK_Hiragana_Katakana, XK_Hiragana_Katakana},
        {138, XK_Henkan_Mode, XK_Henkan_Mode}, {139, XK_Muhenkan, XK_Muhenkan},
        {144, XK_Hiragana_Katakana, XK_Hiragana_Katakana}, {145, XK_Eisu_toggle, XK_Eisu_toggle}
    };
    for (const auto& key : keys) {
        U32 keycode = XKeyboard::sdl2x11(key.sdl);
        if (!keycode) testFail("JIS key %u has no keycode", key.sdl);
        if (XKeyboard::keycodeToKeysym(keycode, 0) != key.keysym || XKeyboard::keycodeToKeysym(keycode, 1) != key.keysymShift)
            testFail("JIS key %u has the wrong keysyms", key.sdl);
    }
    // Shift+\ on a US keyboard must stay |: the JIS keys must not take over the keysym lookups.
    const U32 usKeys[][2] = {{XK_backslash, 0x33}, {XK_bar, 0x33}, {XK_underscore, 0x14}};
    for (const auto& key : usKeys) {
        if (XKeyboard::keysymToKeycode(key[0]) != key[1]) testFail("A JIS key took over keysym %x", key[0]);
    }
    // Bug: PrintScreen shared F10's keycode 0x4c, the later row won and F10 reached Wine as XK_Print.
    // Every key needs a keycode of its own.
    U32 keycodeOwner[256] = {};
    for (U32 sdl = 1; sdl < 512; ++sdl) {
        U32 keycode = XKeyboard::sdl2x11(sdl);
        if (!keycode || keycode > 255) continue;
        if (keycodeOwner[keycode]) testFail("SDL keys %u and %u share keycode 0x%x", keycodeOwner[keycode], sdl, keycode);
        else keycodeOwner[keycode] = sdl;
    }
    if (XKeyboard::keycodeToKeysym(XKeyboard::sdl2x11(67), 0) != XK_F10) testFail("F10 does not reach the guest as XK_F10"); // SDL_SCANCODE_F10
    if (XKeyboard::keycodeToKeysym(XKeyboard::sdl2x11(70), 0) != XK_Print) testFail("PrintScreen does not reach the guest as XK_Print"); // SDL_SCANCODE_PRINTSCREEN
}

void testX11GetImageBounds() {
    testNewInstruction(0);
    auto visual = std::make_shared<Visual>();
    visual->bits_per_rgb = 8;
    XDrawable drawable(4, 2, 8, visual, false);
    for (U32 i = 0; i < 8; ++i) drawable.getData()[i] = (U8)(i + 1);
    auto capture = [&](S32 x, S32 y, U32 w, U32 h) {
        return drawable.getImage(testContext().thread, x, y, w, h, AllPlanes, ZPixmap, 0, 0, 0);
    };
    if (capture(0, 0, 0, 1) || capture(0, 0, 1, 0) || capture(0, 0, 0xffffffff, 2))
        testFail("XGetImage accepted an empty or overflowing image");
    // Last pixel of the last row: copying the padded stride would overread.
    U32 address = capture(3, 1, 1, 1);
    if (!address) { testFail("XGetImage rejected a valid edge pixel"); return; }
    XImage image;
    auto memory = testContext().memory;
    XImage::read(memory, address, &image);
    if (image.bytes_per_line != 4 || memory->readd(image.data) != 8)
        testFail("XGetImage edge pixel/padding incorrect");
    testContext().thread->process->free(image.data);
    testContext().thread->process->free(address);
    // A software cursor can save pixels across all four edges. Keep the
    // requested dimensions, fill missing pixels/padding, and copy only bounds.
    address = capture(-1, -1, 6, 4);
    if (!address) { testFail("XGetImage rejected a rectangle crossing drawable edges"); return; }
    XImage::read(memory, address, &image);
    if (image.width != 6 || image.height != 4 || image.bytes_per_line != 8)
        testFail("XGetImage changed the requested edge rectangle");
    for (U32 row = 0; row < 4; ++row) {
        for (U32 column = 0; column < 8; ++column) {
            U8 expected = row >= 1 && row <= 2 && column >= 1 && column <= 4 ?
                (U8)((row - 1) * 4 + column) : 0;
            if (memory->readb(image.data + row * 8 + column) != expected)
                testFail("XGetImage edge clipping/padding incorrect");
        }
    }
    testContext().thread->process->free(image.data);
    testContext().thread->process->free(address);
    address = capture(4, 2, 1, 1);
    if (!address) { testFail("XGetImage rejected an offscreen cursor rectangle"); return; }
    XImage::read(memory, address, &image);
    if (memory->readd(image.data)) testFail("XGetImage offscreen pixels were not cleared");
    testContext().thread->process->free(image.data);
    testContext().thread->process->free(address);
    drawable.setSize(0, 0);
    if (capture(0, 0, 1, 1)) testFail("XGetImage accepted an empty backing store");
    auto monoVisual = std::make_shared<Visual>();
    monoVisual->bits_per_rgb = 1;
    XDrawable mono(33, 1, 1, monoVisual, false);
    if (mono.getBytesPerLine() != 8) testFail("monochrome drawable lost a partial byte");
    memset(mono.getData(), 0xaa, mono.getDataSize());
    address = mono.getImage(testContext().thread, 1, 0, 32, 1, AllPlanes, ZPixmap, 0, 0, 0);
    if (!address) { testFail("XGetImage rejected a monochrome rectangle"); return; }
    XImage::read(memory, address, &image);
    if (memory->readd(image.data) != 0x55555555) testFail("XGetImage lost the monochrome bit offset");
    testContext().thread->process->free(image.data);
    testContext().thread->process->free(address);
}

void testX11MonochromeCopy() {
    // Keep a guard inside the allocation so the regression reports an error
    // deterministically instead of corrupting the test process's heap.
    class GuardedBitmap : public XDrawable {
    public:
        GuardedBitmap(U32 width, const VisualPtr& visual) : XDrawable(width, 32, 1, visual, false) {
            delete[] data;
            data = new U8[size + 8];
        }
        void setDirty() override { isDirty = true; }
    };
    testNewInstruction(0);
    auto visual = std::make_shared<Visual>();
    visual->bits_per_rgb = 1;
    auto check = [&](U32 bitmapWidth, S32 sx, S32 sy, U32 width, U32 height, S32 dx, S32 dy, bool same) {
        auto src = std::make_shared<GuardedBitmap>(bitmapWidth, visual);
        auto dst = same ? src : std::make_shared<GuardedBitmap>(bitmapWidth, visual);
        U32 size = src->getDataSize(), pitch = src->getBytesPerLine();
        for (U32 i = 0; i < size + 8; ++i) {
            src->getData()[i] = (U8)(i * 37 + 0x69);
            if (!same) dst->getData()[i] = (U8)(i * 13 + 0xa5);
        }
        std::vector<U8> before(src->getData(), src->getData() + size + 8);
        std::vector<U8> expected(dst->getData(), dst->getData() + size + 8);
        bool copied = false;
        // Build the expected result from the original pixels, including when
        // source and destination overlap. Leave all other bits/padding intact.
        for (S32 y = 0; y < 32; ++y) {
            for (S32 x = 0; x < (S32)bitmapWidth; ++x) {
                S64 rx = (S64)x - dx, ry = (S64)y - dy;
                S64 sourceX = sx + rx, sourceY = sy + ry;
                if (rx < 0 || ry < 0 || rx >= width || ry >= height ||
                    sourceX < 0 || sourceX >= bitmapWidth || sourceY < 0 || sourceY >= 32) continue;
                copied = true;
                U8 bit = (before[sourceY * pitch + sourceX / 8] >> (sourceX & 7)) & 1;
                U8& pixel = expected[y * pitch + x / 8];
                pixel = (pixel & ~(1 << (x & 7))) | (bit << (x & 7));
            }
        }
        if (dst->copy(testContext().thread, nullptr, src, sx, sy, width, height, dx, dy) != Success)
            testFail("monochrome copy failed");
        if (memcmp(dst->getData() + size, expected.data() + size, 8)) {
            testFail("monochrome copy overran the bitmap");
            return false;
        }
        if (memcmp(dst->getData(), expected.data(), size))
            testFail("monochrome copy changed pixels/padding: src=(%d,%d) dst=(%d,%d) size=%ux%u same=%d",
                sx, sy, dx, dy, width, height, same);
        if (!same && memcmp(src->getData(), before.data(), size + 8))
            testFail("monochrome copy modified its source");
        if (dst->isDirty != copied) testFail("monochrome copy dirty state incorrect");
        return true;
    };
    // Drowned God's 32x32 cursor: the old byte-rounded copy wrote one byte
    // beyond the final row while copying 31x31 pixels to (1,1).
    if (!check(32, 0, 0, 31, 31, 1, 1, false)) return;
    for (S32 srcBit = 0; srcBit < 8; ++srcBit) {
        for (S32 dstBit = 0; dstBit < 8; ++dstBit) {
            check(33, srcBit, 0, 25, 32, dstBit, 0, false);
        }
    }
    check(32, 0, 0, 31, 31, 1, 1, true);
    check(32, 1, 1, 31, 31, 0, 0, true);
    check(33, 2, 0, 27, 32, 5, 0, true);
    check(33, 5, 0, 27, 32, 2, 0, true);
    check(32, -2, -3, 40, 40, -1, -1, false);
    check(32, 30, 30, 8, 8, 0, 0, false);
    check(32, 0, 0, 8, 8, 30, 30, false);
    check(32, 32, 0, 1, 1, 0, 0, false);
    check(32, 0, 0, 1, 1, 32, 0, false);
    check(32, 0, 0, 0, 32, 1, 1, false);
    check(32, (-2147483647 - 1), (-2147483647 - 1), 0xffffffff, 0xffffffff,
        (-2147483647 - 1), (-2147483647 - 1), false);

    // XPutImage onto a bitmap at bit offsets: the byte-rounded put shifted the bits, overwrote the
    // neighbouring ones and wrote one byte past the last row.
    auto put = [&](S32 sx, S32 sy, U32 width, U32 height, S32 dx, S32 dy) {
        auto dst = std::make_shared<GuardedBitmap>(32, visual);
        U32 size = dst->getDataSize(), pitch = dst->getBytesPerLine();
        for (U32 i = 0; i < size + 8; ++i) dst->getData()[i] = (U8)(i * 13 + 0xa5);
        for (U32 i = 0; i < 32 * 4; ++i) testContext().memory->writeb(TEST_HEAP_ADDRESS + i, (U8)(i * 37 + 0x69));
        std::vector<U8> expected(dst->getData(), dst->getData() + size + 8);
        for (U32 y = 0; y < height; ++y) {
            for (U32 x = 0; x < width; ++x) {
                S32 tx = dx + (S32)x, ty = dy + (S32)y;
                if (tx >= 32 || ty >= 32) continue;
                U32 px = sx + x;
                U8 bit = (testContext().memory->readb(TEST_HEAP_ADDRESS + (sy + y) * 4 + px / 8) >> (px & 7)) & 1;
                U8& pixel = expected[ty * pitch + tx / 8];
                pixel = (pixel & ~(1 << (tx & 7))) | (bit << (tx & 7));
            }
        }
        if (dst->copyImageData(testContext().thread, nullptr, TEST_HEAP_ADDRESS, 4, 1, sx, sy, dx, dy, width, height) != Success)
            testFail("monochrome put failed");
        if (memcmp(dst->getData() + size, expected.data() + size, 8)) testFail("monochrome put overran the bitmap");
        else if (memcmp(dst->getData(), expected.data(), size))
            testFail("monochrome put changed pixels: src=(%d,%d) dst=(%d,%d) size=%ux%u", sx, sy, dx, dy, width, height);
    };
    put(0, 0, 32, 32, 1, 1);
    put(1, 1, 31, 31, 0, 0);
    put(3, 0, 20, 32, 5, 0);
    put(0, 0, 13, 4, 0, 0);
    put(0, 0, 32, 32, 0, 0);
}

void testX11ImageReadback() {
    class ImageWindow : public XWindow {
    public:
        using XWindow::XWindow;
        void setDirty() override { isDirty = true; }
    };
    testNewInstruction(0);
    auto thread = testContext().thread;
    auto memory = thread->memory;
    for (U32 depth : {8u, 32u}) {
        auto visual = std::make_shared<Visual>();
        visual->bits_per_rgb = depth;
        auto root = std::make_shared<ImageWindow>(0, nullptr, 8, 6, depth, 50, 60, InputOutput, 0, visual);
        auto game = std::make_shared<ImageWindow>(0, root, 5, 4, depth, 1, 1, InputOutput, 0, visual);
        auto nested = std::make_shared<ImageWindow>(0, game, 4, 4, depth, 3, 2, InputOutput, 0, visual);
        auto overlap = std::make_shared<ImageWindow>(0, root, 2, 2, depth, 5, 3, InputOutput, 0, visual);
        auto partial = std::make_shared<ImageWindow>(0, root, 4, 3, depth, 6, 5, InputOutput, 0, visual);
        auto hidden = std::make_shared<ImageWindow>(0, root, 8, 6, depth, 0, 0, InputOutput, 0, visual);
        auto input = std::make_shared<ImageWindow>(0, root, 8, 6, depth, 0, 0, InputOnly, 0, visual);
        auto otherDepth = std::make_shared<ImageWindow>(0, root, 8, 6, depth + 1, 0, 0, InputOutput, 0, visual);
        std::vector<XWindowPtr> windows = {root, game, nested, overlap, partial, hidden, input, otherDepth};
        for (U32 i = 0; i < windows.size(); ++i) {
            auto window = windows[i];
            window->isMapped = window != hidden;
            if (window != root) window->addToParent();
            for (U32 y = 0; y < window->height(); ++y) for (U32 x = 0; x < window->width(); ++x) {
                U32 color = 11 + i * 11;
                memcpy(window->getData() + y * window->getBytesPerLine() + x * (depth / 8), &color, depth / 8);
            }
        }
        auto expected = [&](S32 x, S32 y) -> U32 {
            if (x < 0 || y < 0 || x >= 8 || y >= 6) return 0;
            U32 value = 11;
            if (x >= 1 && x < 6 && y >= 1 && y < 5) {
                value = 22;
                if (x >= 4 && y >= 3) value = 33;
            }
            if (x >= 5 && x < 7 && y >= 3 && y < 5) value = 44;
            if (x >= 6 && y == 5) value = 55;
            return value;
        };
        auto verify = [&]() {
            U32 address = root->getImage(thread, -1, -1, 10, 8, AllPlanes, ZPixmap, 0, 0, 0);
            XImage image;
            XImage::read(memory, address, &image);
            for (U32 y = 0; y < 8; ++y) for (U32 x = 0; x < 10; ++x) {
                U32 pixel = image.data + y * image.bytes_per_line + x * (depth / 8);
                U32 actual = depth == 8 ? memory->readb(pixel) : memory->readd(pixel);
                if (actual != expected(x - 1, y - 1)) testFail("Window readback depth=%u at %u,%u: %u", depth, x, y, actual);
            }
            thread->process->free(image.data);
            thread->process->free(address);
        };
        verify(); // Includes nested children, stacking, parent clipping and screen edges.
        auto gc = std::make_shared<XGC>(root);
        gc->values.subwindow_mode = IncludeInferiors;
        for (U32 i = 0; i < 6; ++i) memory->writed(TEST_HEAP_ADDRESS + i * 4, 0xcccccccc);
        for (S32 x : {0, 3, 5}) {
            U32 address = root->getImage(thread, x, 3, 3, 2, AllPlanes, ZPixmap, 0, 0, 0);
            XImage saved;
            XImage::read(memory, address, &saved);
            root->copyImageData(thread, gc, TEST_HEAP_ADDRESS, 3 * (depth / 8), depth, 0, 0, x, 3, 3, 2);
            root->putImage(thread, gc, &saved, 0, 0, x, 3, 3, 2);
            thread->process->free(saved.data);
            thread->process->free(address);
            verify(); // Repeated cursor movement must leave the visible background intact.
        }
        for (auto it = windows.rbegin(); it != windows.rend() - 1; ++it) (*it)->removeFromParent();
    }
}

void testX11PalettedDrawing() {
    BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(paletteTestMutex);
    x11_init();
    testNewInstruction(0);
    initPaletteTestServer();
    auto visual = std::make_shared<Visual>();
    visual->bits_per_rgb = 8;
    auto server = XServer::getServer();
    auto drawable = server->createNewPixmap(5, 4, 8, visual);
    auto gc = server->createGC(drawable);
    auto thread = testContext().thread;
    auto memory = thread->memory;
    CPU* cpu = testContext().cpu;
    auto call = [&](U32 function, std::initializer_list<U32> args, U32 expected = Success) {
        U32 i = 1;
        for (U32 arg : args) memory->writed(cpu->seg[SS].address + cpu->reg[4].u32 + i++ * 4, arg);
        callX11(cpu, function);
        if (EAX != expected) testFail("Paletted drawing X11 call failed: %u", function);
    };
    auto pixel = [&](U32 x, U32 y) { return drawable->getData()[y * drawable->getBytesPerLine() + x]; };
    memset(drawable->getData(), 0xcc, drawable->getDataSize());
    gc->values.foreground = 73;
    drawable->fillRectangle(thread, gc, -2, -2, 4, 4);
    for (U32 y = 0; y < 4; y++) for (U32 x = 0; x < drawable->getBytesPerLine(); x++) {
        if (pixel(x, y) != (x < 2 && y < 2 ? 73 : 0xcc)) testFail("8-bit fill bounds/padding");
    }
    drawable->fillRectangle(thread, gc, 7, 7, 2, 2);
    gc->values.foreground = 42;
    drawable->drawLine(thread, gc, 4, 3, 4, -3);
    drawable->drawLine(thread, gc, 8, 3, -3, 3);
    for (U32 y = 0; y < 4; y++) if (pixel(4, y) != 42) testFail("8-bit reversed vertical line");
    for (U32 x = 0; x < 5; x++) if (pixel(x, 3) != 42) testFail("8-bit reversed horizontal line");
    gc->values.foreground = 99;
    gc->values.cap_style = CapNotLast;
    drawable->drawLine(thread, gc, 0, 3, 4, 3);
    if (pixel(3, 3) != 99 || pixel(4, 3) != 42) testFail("8-bit CapNotLast endpoint");
    gc->values.cap_style = CapButt;

    // The XFillRectangles guest ABI uses signed 16-bit origins and 8-byte records.
    U32 rects = TEST_HEAP_ADDRESS;
    memory->writew(rects, (U16)-1); memory->writew(rects + 2, 0);
    memory->writew(rects + 4, 2); memory->writew(rects + 6, 1);
    memory->writew(rects + 8, 3); memory->writew(rects + 10, 2);
    memory->writew(rects + 12, 2); memory->writew(rects + 14, 1);
    call(X11_FILL_RECTANGLES, {0, drawable->id, gc->id, rects, 2});
    if (pixel(0, 0) != 99 || pixel(3, 2) != 99 || pixel(4, 2) != 99) testFail("XFillRectangles guest layout");

    memory->writew(rects, 0); memory->writew(rects + 2, 0);
    memory->writew(rects + 4, 2); memory->writew(rects + 6, 1);
    call(X11_SET_CLIP_RECTANGLES, {0, gc->id, 1, 1, rects, 1, 0});
    gc->values.foreground = 17;
    drawable->fillRectangle(thread, gc, 0, 0, 5, 4);
    if (pixel(1, 1) != 17 || pixel(2, 1) != 17 || pixel(0, 0) != 99 || pixel(4, 3) != 42)
        testFail("8-bit GC clip rectangle/origin");
    call(X11_SET_CLIP_RECTANGLES, {0, gc->id, 0, 0, rects, 0, 0});
    gc->values.foreground = 18;
    drawable->fillRectangle(thread, gc, 0, 0, 5, 4);
    if (pixel(1, 1) != 17) testFail("Empty GC clip must suppress drawing");
    call(X11_SET_CLIP_MASK, {0, gc->id, None});

    // XSetDashes retains a complete pattern, expands odd lists, and rejects
    // invalid replacements without changing the existing GC.
    memory->writeb(rects, 3); memory->writeb(rects + 1, 2); memory->writeb(rects + 2, 1);
    call(X11_SET_DASHES, {0, gc->id, 5, rects, 3});
    if (gc->dashList != std::vector<U8>({3, 2, 1, 3, 2, 1}) || gc->values.dash_offset != 5)
        testFail("XSetDashes odd pattern/offset");
    memory->writeb(rects, 0);
    call(X11_SET_DASHES, {0, gc->id, 0, rects, 1}, BadValue);
    if (EAX != BadValue || gc->dashList[0] != 3 || gc->values.dash_offset != 5)
        testFail("XSetDashes accepted a zero length");
    call(X11_SET_DASHES, {0, gc->id, 0, rects, 0}, BadValue);
    if (EAX != BadValue) testFail("XSetDashes accepted an empty pattern");

    const U8 rops[] = {0, 0x12, 0x84, 0x96, 0x48, 0x5a, 0xcc, 0xde,
        0x21, 0x33, 0xa5, 0xb7, 0x69, 0x7b, 0xed, 0xff};
    for (U32 op = 0; op < 16; op++) {
        drawable->getData()[0] = 0x5a;
        gc->values.foreground = 0x96;
        gc->values.function = op;
        gc->values.plane_mask = 0x3c;
        drawable->fillRectangle(thread, gc, 0, 0, 1, 1);
        if (pixel(0, 0) != ((0x5a & ~0x3c) | (rops[op] & 0x3c))) testFail("8-bit raster operation %u", op);
    }
    server->removeGC(gc->id);
    server->removePixmap(drawable->id);
}

void testX11ImageRasterOperations() {
    BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(paletteTestMutex);
    testNewInstruction(0);
    initPaletteTestServer();
    auto server = XServer::getServer();
    auto thread = testContext().thread;
    const U32 results[] = {0, 0x12, 0x84, 0x96, 0x48, 0x5a, 0xcc, 0xde,
        0xffffff21, 0xffffff33, 0xffffffa5, 0xffffffb7, 0xffffff69,
        0xffffff7b, 0xffffffed, 0xffffffff};
    for (U32 bits : {1u, 8u, 16u, 24u, 32u}) {
        auto visual = std::make_shared<Visual>(); visual->bits_per_rgb = bits;
        auto target = server->createNewPixmap(5, 3, bits, visual);
        auto gc = server->createGC(target);
        U32 limit = bits == 32 ? 0xffffffff : (1u << bits) - 1;
        U32 pitch = target->getBytesPerLine();
        auto write = [&](U8* data, U32 x, U32 y, U32 value) {
            if (bits == 1) {
                U8 mask = (U8)(1 << (x & 7));
                U8& pixel = data[y * pitch + x / 8];
                pixel = (pixel & ~mask) | ((value & 1) << (x & 7));
            } else memcpy(data + y * pitch + x * (bits / 8), &value, bits / 8);
        };
        auto pixel = [&](U32 x, U32 y) {
            const U8* row = target->getData() + y * pitch;
            if (bits == 1) return (U32)((row[x / 8] >> (x & 7)) & 1);
            U32 value = 0; memcpy(&value, row + x * (bits / 8), bits / 8); return value;
        };
        std::vector<U8> source(target->getDataSize(), 0);
        for (U32 y = 0; y < 3; ++y) for (U32 x = 0; x < 5; ++x) write(source.data(), x, y, 0x96);
        thread->memory->memcpy(TEST_HEAP_ADDRESS, source.data(), (U32)source.size());
        XImage image{};
        image.data = TEST_HEAP_ADDRESS; image.bytes_per_line = pitch; image.bits_per_pixel = bits;
        XRectangle clip; clip.x = 0; clip.y = 0; clip.width = 5; clip.height = 3;
        for (bool clipped : {false, true}) {
            gc->hasClipRects = clipped;
            if (clipped) gc->clip_rects = {clip};
            for (U32 mask : {0xffffffffu, 0x3cu}) for (U32 op = 0; op < 16; ++op) {
                for (U32 y = 0; y < 3; ++y) for (U32 x = 0; x < 5; ++x) write(target->getData(), x, y, 0x5a);
                gc->values.function = op; gc->values.plane_mask = mask;
                if (target->putImage(thread, gc, &image, 1, 1, 1, 1, 3, 1) != Success)
                    testFail("%u-bit image raster operation %u rejected", bits, op);
                U32 expected = ((0x5a & ~mask) | (results[op] & mask)) & limit;
                for (U32 y = 0; y < 3; ++y) for (U32 x = 0; x < 5; ++x) {
                    if (pixel(x, y) != (y == 1 && x >= 1 && x < 4 ? expected : 0x5a & limit))
                        testFail("%u-bit image raster operation %u mask %x clipped %d at %u,%u", bits, op, mask, clipped, x, y);
                }
            }
        }
        // Clipping must use destination coordinates, including a negative
        // destination and a source bitmap that starts between byte boundaries.
        for (U32 y = 0; y < 3; ++y) for (U32 x = 0; x < 5; ++x) write(target->getData(), x, y, 0x5a);
        gc->values.function = GXcopy; gc->values.plane_mask = 0xffffffff;
        clip.x = 2; clip.y = 1; clip.width = 1; clip.height = 1;
        gc->hasClipRects = true; gc->clip_rects = {clip};
        if (target->putImage(thread, gc, &image, 0, 0, -1, 1, 5, 1) != Success)
            testFail("%u-bit clipped image upload rejected", bits);
        if (pixel(1, 1) != (0x5a & limit) || pixel(2, 1) != (0x96 & limit) || pixel(3, 1) != (0x5a & limit))
            testFail("%u-bit image upload ignored GC clipping", bits);
        if (bits == 8) {
            // Shift an exact-fit clip by one pixel to exercise both paths.
            // The pitches differ and each source row has distinct bytes.
            const U8 rows[] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12};
            thread->memory->memcpy(TEST_HEAP_ADDRESS, rows, sizeof(rows));
            image.bytes_per_line = 6;
            clip.x = -1; clip.y = -1; clip.width = 4; clip.height = 2;
            gc->clip_rects = {clip};
            gc->values.clip_y_origin = 2;
            for (S32 origin : {1, 2}) {
                gc->values.clip_x_origin = origin;
                memset(target->getData(), 0xcc, target->getDataSize());
                if (target->putImage(thread, gc, &image, 1, 0, -1, 1, 5, 2) != Success)
                    testFail("8-bit bounded row copy rejected");
                for (U32 y = 0; y < 3; ++y) for (U32 x = 0; x < pitch; ++x) {
                    bool visible = y >= 1 && x >= (U32)(origin - 1) && x < 4;
                    U8 expected = visible ? rows[(y - 1) * 6 + x + 2] : 0xcc;
                    if (target->getData()[y * pitch + x] != expected)
                        testFail("8-bit row copy origin %d at %u,%u", origin, x, y);
                }
            }
        }
        if (bits == 1) {
            // An unaligned bitmap copy must preserve neighboring bits and
            // must not round the source offset up to the next byte.
            gc->hasClipRects = false;
            source.assign(source.size(), 0);
            source[pitch] = 0x12;
            thread->memory->memcpy(TEST_HEAP_ADDRESS, source.data(), (U32)source.size());
            memset(target->getData(), 0xff, target->getDataSize());
            target->putImage(thread, gc, &image, 1, 1, 0, 0, 4, 1);
            if (target->getData()[0] != 0xf9 || target->getData()[pitch] != 0xff)
                testFail("monochrome image upload lost bit alignment or neighboring pixels");
        }
        server->removeGC(gc->id); server->removePixmap(target->id);
    }
}

void testX11PatternFills() {
    BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(paletteTestMutex);
    initPaletteTestServer();
    auto server = XServer::getServer();
    for (U32 bits : {1u, 8u, 16u, 32u}) {
        auto visual = std::make_shared<Visual>(); visual->bits_per_rgb = bits;
        auto bitmapVisual = std::make_shared<Visual>(); bitmapVisual->bits_per_rgb = 1;
        auto target = server->createNewPixmap(7, 5, bits, visual);
        auto tile = server->createNewPixmap(3, 2, bits, visual);
        auto stipple = server->createNewPixmap(3, 2, 1, bitmapVisual);
        auto gc = server->createGC(target);
        auto pixel = [&](const XDrawablePtr& image, U32 x, U32 y) {
            U8* row = image->getData() + y * image->getBytesPerLine();
            U32 value = 0;
            if (image->getBitsPerPixel() == 1) value = (row[x / 8] >> (x & 7)) & 1;
            else memcpy(&value, row + x * (image->getBitsPerPixel() / 8), image->getBitsPerPixel() / 8);
            return value;
        };
        for (U32 y = 0; y < 2; y++) for (U32 x = 0; x < 3; x++) {
            U32 value = 1 + x + y * 3;
            if (bits == 1) tile->getData()[y * tile->getBytesPerLine()] |= (value & 1) << x;
            else memcpy(tile->getData() + y * tile->getBytesPerLine() + x * (bits / 8), &value, bits / 8);
        }
        stipple->getData()[0] = 5; stipple->getData()[stipple->getBytesPerLine()] = 2;
        XGCValues values = gc->values;
        values.tile = tile->id; values.stipple = stipple->id;
        gc->updateValues(GCTile | GCStipple, &values);
        server->removePixmap(tile->id); server->removePixmap(stipple->id);
        gc->values.ts_x_origin = 4; gc->values.ts_y_origin = -3;
        gc->values.fill_style = FillTiled;
        memset(target->getData(), 0xcc, target->getDataSize());
        if (target->fillRectangle(nullptr, gc, -2, -1, 12, 8) != Success) testFail("%u-bit tile fill failed", bits);
        for (U32 y = 0; y < 5; y++) for (U32 x = 0; x < 7; x++) {
            if (pixel(target, x, y) != pixel(tile, (x + 2) % 3, (y + 3) % 2)) testFail("%u-bit tile origin/repetition/lifetime", bits);
        }
        // Empty and offscreen rectangles leave both pixels and row padding intact.
        std::vector<U8> before(target->getData(), target->getData() + target->getDataSize());
        target->fillRectangle(nullptr, gc, 20, 20, 2, 2);
        target->fillRectangle(nullptr, gc, 0, 0, 0, 5);
        if (memcmp(before.data(), target->getData(), before.size())) testFail("%u-bit empty fill changed pixels", bits);
        for (U32 y = 0; y < 5; y++) {
            U32 used = (7 * bits + 7) / 8;
            for (U32 x = used; x < target->getBytesPerLine(); x++)
                if (target->getData()[y * target->getBytesPerLine() + x] != 0xcc) testFail("%u-bit tile changed row padding", bits);
        }
        // A retained tile must be ignored for solid brushes.
        gc->values.fill_style = FillSolid; gc->values.foreground = 0x96;
        const U32 rops[] = {0, 0x12, 0x84, 0x96, 0x48, 0x5a, 0xcc, 0xde,
            ~0xdeu, ~0xccu, ~0x5au, 0x96u | ~0x5au, ~0x96u, ~0x96u | 0x5au, ~0x12u, 0xffffffff};
        for (U32 op = 0; op < 16; op++) {
            memset(target->getData(), 0, target->getDataSize());
            target->getData()[0] = 0x5a;
            gc->values.function = op; gc->values.plane_mask = bits == 1 ? 1 : 0x3c;
            target->fillRectangle(nullptr, gc, 0, 0, 1, 1);
            U32 expected = bits == 1 ? (rops[op] & 1) : ((0x5a & ~0x3c) | (rops[op] & 0x3c));
            if (pixel(target, 0, 0) != expected) testFail("%u-bit patterned GC solid raster operation %u", bits, op);
        }
        gc->values.function = GXcopy; gc->values.plane_mask = 0xffffffff;
        gc->values.foreground = 3; gc->values.background = 4;
        XRectangle clip; clip.x = 0; clip.y = 0; clip.width = 4; clip.height = 2;
        gc->hasClipRects = true; gc->clip_rects = {clip};
        gc->values.clip_x_origin = 1; gc->values.clip_y_origin = 2;
        for (S32 style : {FillTiled, FillStippled, FillOpaqueStippled}) {
            gc->values.fill_style = style;
            memset(target->getData(), 0, target->getDataSize());
            target->fillRectangle(nullptr, gc, 0, 0, 7, 5);
            for (U32 y = 0; y < 5; y++) for (U32 x = 0; x < 7; x++) {
                U32 expected = 0;
                if (x >= 1 && x < 5 && y >= 2 && y < 4) {
                    U32 tx = (x + 2) % 3, ty = (y + 3) % 2;
                    expected = style == FillTiled ? pixel(tile, tx, ty) : pixel(stipple, tx, ty) ? 3 : style == FillOpaqueStippled ? 4 : 0;
                }
                if (bits == 1) expected &= 1;
                if (pixel(target, x, y) != expected) testFail("%u-bit fill style %d clip/origin", bits, style);
            }
        }
        gc->clip_rects.clear();
        memset(target->getData(), 0, target->getDataSize());
        target->fillRectangle(nullptr, gc, 0, 0, 7, 5);
        if (pixel(target, 1, 2)) testFail("Empty pattern clip should suppress painting");
        server->removeGC(gc->id); server->removePixmap(target->id);
    }
}

// Bug: XPutImage and XCopyArea clipped only the right and bottom edges, so a negative corner wrote into the
// previous row (or before the host buffer), a huge height never ended, and a PBuffer (no pixels) was written at address 0.
void testX11CopyBounds() {
    testNewInstruction(0);
    auto thread = testContext().thread;
    auto memory = thread->memory;
    auto visual = std::make_shared<Visual>();
    visual->bits_per_rgb = 32;
    for (U32 i = 0; i < 16; ++i) memory->writed(TEST_HEAP_ADDRESS + i * 4, 100 + i); // 4 x 4 image, pitch 16
    auto fresh = [&]() {
        auto d = std::make_shared<XDrawable>(4, 3, 32, visual, false);
        for (U32 i = 0; i < 12; ++i) ((U32*)d->getData())[i] = 1;
        return d;
    };
    auto put = [&](const std::shared_ptr<XDrawable>& d, S32 sx, S32 sy, S32 dx, S32 dy, U32 w, U32 h, U32 pitch = 16) {
        if (d->copyImageData(thread, nullptr, TEST_HEAP_ADDRESS, pitch, 32, sx, sy, dx, dy, w, h) != Success) testFail("X11 image copy failed");
    };
    auto expect = [&](const std::shared_ptr<XDrawable>& d, const U32 (&pixels)[12], const char* what) {
        if (memcmp(d->getData(), pixels, sizeof(pixels))) testFail("X11 copy wrote the wrong pixels: %s", what);
    };
    auto image = fresh();
    put(image, 0, 0, -1, 1, 2, 1);
    { const U32 want[12] = {1,1,1,1, 101,1,1,1, 1,1,1,1}; expect(image, want, "image left edge wrapped into the row above"); }
    image = fresh();
    put(image, 0, 0, 1, -1, 2, 2);
    { const U32 want[12] = {1,104,105,1, 1,1,1,1, 1,1,1,1}; expect(image, want, "image top edge"); }
    image = fresh();
    put(image, 0, 0, 3, 2, 4, 4);
    { const U32 want[12] = {1,1,1,1, 1,1,1,1, 1,1,1,100}; expect(image, want, "image right and bottom edges"); }
    image = fresh();
    put(image, 0, 0, 4, 0, 1, 1); put(image, 0, 0, 0, 3, 1, 1); put(image, 0, 0, -1, 0, 1, 1); put(image, 0, 0, 0, -3, 4, 3);
    { const U32 want[12] = {1,1,1,1, 1,1,1,1, 1,1,1,1}; expect(image, want, "image fully outside"); }
    image = fresh();
    put(image, 0, 0, 0, 0, 1, 0x80000000u, 0); // negative as S32, and the source never moves
    { const U32 want[12] = {100,1,1,1, 100,1,1,1, 100,1,1,1}; expect(image, want, "image height 0x80000000"); }

    auto source = std::make_shared<XDrawable>(4, 2, 32, visual, false);
    for (U32 i = 0; i < 8; ++i) ((U32*)source->getData())[i] = 200 + i;
    auto area = [&](const std::shared_ptr<XDrawable>& d, S32 sx, S32 sy, U32 w, U32 h, S32 dx, S32 dy) {
        if (d->copy(thread, nullptr, source, sx, sy, w, h, dx, dy) != Success) testFail("X11 area copy failed");
    };
    auto dest = fresh();
    area(dest, -1, 1, 2, 1, 0, 0);
    { const U32 want[12] = {1,204,1,1, 1,1,1,1, 1,1,1,1}; expect(dest, want, "area source left edge"); }
    dest = fresh();
    area(dest, 3, 1, 4, 4, 0, 0);
    { const U32 want[12] = {207,1,1,1, 1,1,1,1, 1,1,1,1}; expect(dest, want, "area source right and bottom edges"); }
    dest = fresh();
    area(dest, 0, 0, 2, 1, -1, 1);
    { const U32 want[12] = {1,1,1,1, 201,1,1,1, 1,1,1,1}; expect(dest, want, "area destination left edge"); }
    dest = fresh();
    area(dest, 0, -1, 1, 2, 2, 2);
    { const U32 want[12] = {1,1,1,1, 1,1,1,1, 1,1,1,1}; expect(dest, want, "area source and destination cut to nothing"); }
    area(dest, 4, 0, 1, 1, 0, 0); area(dest, 0, 2, 1, 1, 0, 0);
    { const U32 want[12] = {1,1,1,1, 1,1,1,1, 1,1,1,1}; expect(dest, want, "area source fully outside"); }

    // No pixels at all, either side
    auto pbuffer = std::make_shared<XPBuffer>(4, 3, 32, visual, 0, false, 0);
    auto empty = std::make_shared<XDrawable>(0, 0, 32, visual, false);
    put(pbuffer, 0, 0, 0, 0, 4, 3);
    put(empty, 0, 0, 0, 0, 4, 3);
    area(pbuffer, 0, 0, 4, 2, 0, 0);
    area(empty, 0, 0, 4, 2, 0, 0);
    dest = fresh();
    if (dest->copy(thread, nullptr, pbuffer, 0, 0, 4, 3, 0, 0) != Success) testFail("X11 area copy from a PBuffer failed");
    { const U32 want[12] = {1,1,1,1, 1,1,1,1, 1,1,1,1}; expect(dest, want, "area from a PBuffer"); }

    // Bitmaps take the same clip: a negative source corner cuts the rectangle, it doesn't drop the copy.
    auto bitVisual = std::make_shared<Visual>();
    bitVisual->bits_per_rgb = 1;
    auto bits = std::make_shared<XDrawable>(8, 1, 1, bitVisual, false);
    auto bitSource = std::make_shared<XDrawable>(8, 1, 1, bitVisual, false);
    bitSource->getData()[0] = 0x01;
    auto gc = std::make_shared<XGC>(bits);
    if (bits->copy(thread, gc, bitSource, -1, 0, 2, 1, 0, 0) != Success || bits->getData()[0] != 0x02) testFail("X11 1-bit copy with a negative source corner");
}

// Bug: rows were copied top to bottom, so a scroll down within one drawable smeared its first row.
void testX11CopyWithinDrawable() {
    testNewInstruction(0);
    auto thread = testContext().thread;
    auto visual = std::make_shared<Visual>();
    visual->bits_per_rgb = 32;
    auto d = std::make_shared<XDrawable>(3, 4, 32, visual, false);
    U32* p = (U32*)d->getData();
    auto reset = [&]() { for (U32 i = 0; i < 12; ++i) p[i] = i; };
    auto check = [&](const U32 (&want)[12], const char* what) {
        if (memcmp(p, want, sizeof(want))) testFail("X11 self copy wrong: %s", what);
    };
    reset();
    d->copy(thread, nullptr, d, 0, 0, 3, 3, 0, 1);
    { const U32 want[12] = {0,1,2, 0,1,2, 3,4,5, 6,7,8}; check(want, "down one row"); }
    reset();
    d->copy(thread, nullptr, d, 0, 1, 3, 3, 0, 0);
    { const U32 want[12] = {3,4,5, 6,7,8, 9,10,11, 9,10,11}; check(want, "up one row"); }
    reset();
    d->copy(thread, nullptr, d, 0, 1, 2, 2, 1, 1);
    { const U32 want[12] = {0,1,2, 3,3,4, 6,6,7, 9,10,11}; check(want, "right within a row"); }
    reset();
    d->copy(thread, nullptr, d, 1, 0, 2, 3, 0, 1);
    { const U32 want[12] = {0,1,2, 1,2,5, 4,5,8, 7,8,11}; check(want, "down and left"); }
}

// Bug: once Caps Lock really stays on, LockMask shifted every key, so Caps + 1 typed '!'.
void testX11CapsLockKeys() {
    x11_init();
    auto check = [](U32 keysym, U32 state, const char* want) {
        char buffer[16] = {};
        U32 len = XKeyboard::translate(keysym, state, buffer, sizeof(buffer));
        if (len != strlen(want) || memcmp(buffer, want, len)) testFail("X11 key %x state %x gave '%s', expected '%s'", keysym, state, buffer, want);
    };
    check(XK_a, 0, "a");
    check(XK_a, LockMask, "A");
    check(XK_A, ShiftMask, "A");
    check(XK_A, ShiftMask | LockMask, "a");
    check(XK_1, 0, "1");
    check(XK_1, LockMask, "1");
    check(XK_exclam, ShiftMask, "!");
    check(XK_exclam, ShiftMask | LockMask, "!");
    check(XK_KP_1, NumMask, "1");
}

// Bug: a bigger 8 or 16 bit window composited its old, smaller converted copy at the new pitch until the guest drew.
void testX11ResizeMarksDirty() {
    BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(paletteTestMutex);
    x11_init();
    testNewInstruction(0);
    initPaletteTestServer();
    auto server = XServer::getServer();
    auto visual = std::make_shared<Visual>();
    visual->bits_per_rgb = 16;
    auto window = server->createNewWindow(0, server->getRoot(), 2, 2, 16, 0, 0, InputOutput, 0, visual);
    window->isDirty = false;
    window->moveResize(5, 5, 2, 2);
    if (window->isDirty) testFail("X11 move alone marked the pixels dirty");
    window->moveResize(5, 5, 4, 4);
    if (!window->isDirty) testFail("X11 moveResize to a new size did not mark the window dirty");
    window->isDirty = false;
    XWindowChanges changes = {};
    changes.width = 6;
    window->configure(CWWidth, &changes);
    if (!window->isDirty) testFail("X11 configure to a new size did not mark the window dirty");
    // A request that changes nothing must not redraw the display.
    server->isDisplayDirty = false;
    changes.x = 5;
    window->configure(CWX | CWWidth, &changes);
    if (server->isDisplayDirty) testFail("X11 configure with unchanged geometry marked the display dirty");
    changes.x = 7;
    window->configure(CWX, &changes);
    if (!server->isDisplayDirty) testFail("X11 configure to a new position did not mark the display dirty");
    // Raising a window over a sibling changes what is shown, with no geometry change.
    auto above = server->createNewWindow(0, server->getRoot(), 2, 2, 16, 0, 0, InputOutput, 0, visual);
    server->isDisplayDirty = false;
    changes.stack_mode = 0; // Above
    window->configure(CWStackMode, &changes);
    if (!server->isDisplayDirty) testFail("X11 raising a window did not mark the display dirty");
    server->destroyWindow(above->id);
    server->destroyWindow(window->id);
}

static std::vector<U32> destroyNotifies(const DisplayDataPtr& data) {
    std::vector<U32> result;
    U32 count = data->lockEvents();
    for (U32 i = 0; i < count; ++i) {
        XEvent* e = data->getEvent(i);
        if (e->type == DestroyNotify) result.push_back(e->xdestroywindow.window);
    }
    data->unlockEvents();
    return result;
}

// Bug: only the named window was destroyed: its children stayed in the server, held their parent, and so
// leaked both pixel buffers, and no client heard of them.
void testX11DestroyWindowTree() {
    BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(paletteTestMutex);
    x11_init();
    testNewInstruction(0);
    initPaletteTestServer();
    auto thread = testContext().thread;
    auto server = XServer::getServer();
    DisplayDataPtr data = server->getDisplayDataByAddressOfDisplay(thread->memory, server->openDisplay(thread));
    auto visual = std::make_shared<Visual>();
    visual->bits_per_rgb = 32;
    auto parent = server->createNewWindow(data->displayId, server->getRoot(), 4, 4, 32, 0, 0, InputOutput, 0, visual);
    auto child = server->createNewWindow(data->displayId, parent, 2, 2, 32, 0, 0, InputOutput, 0, visual);
    auto grandchild = server->createNewWindow(data->displayId, child, 1, 1, 32, 0, 0, InputOutput, 0, visual);
    const U32 parentId = parent->id, childId = child->id, grandchildId = grandchild->id;
    for (U32 id : {parentId, childId, grandchildId}) data->setEventMask(id, StructureNotifyMask);
    std::weak_ptr<XWindow> parentAlive = parent, childAlive = child, grandchildAlive = grandchild;
    parent = child = grandchild = nullptr;
    server->destroyWindow(parentId);
    if (server->getWindow(childId) || server->getWindow(grandchildId)) testFail("X11 subwindows outlived their parent");
    if (!parentAlive.expired() || !childAlive.expired() || !grandchildAlive.expired()) testFail("X11 destroyed windows are still held");
    if (destroyNotifies(data) != std::vector<U32>{grandchildId, childId, parentId}) testFail("X11 DestroyNotify must come for every window, inferiors first");
    server->closeDisplay(thread, data);
}

// Bug: a client going away left its windows mapped: drawn in every composite, in the way of clicks, holding memory.
void testX11ClientWindowsGoWithIt() {
    BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(paletteTestMutex);
    x11_init();
    testNewInstruction(0);
    initPaletteTestServer();
    auto thread = testContext().thread;
    auto server = XServer::getServer();
    auto visual = std::make_shared<Visual>();
    visual->bits_per_rgb = 32;
    auto newWindow = [&](U32 display) { return server->createNewWindow(display, server->getRoot(), 2, 2, 32, 0, 0, InputOutput, 0, visual)->id; };
    auto open = [&]() { return server->getDisplayDataByAddressOfDisplay(thread->memory, server->openDisplay(thread)); };
    DisplayDataPtr closing = open();
    DisplayDataPtr exiting = open();
    const U32 other = newWindow(exiting->displayId + 1000); // another client's: must survive both
    const U32 ofClosing = newWindow(closing->displayId);
    const U32 ofExiting = newWindow(exiting->displayId);
    server->closeDisplay(thread, closing);
    if (server->getWindow(ofClosing)) testFail("X11 XCloseDisplay left the display's window");
    if (!server->getWindow(ofExiting) || !server->getWindow(other)) testFail("X11 XCloseDisplay took another display's window");
    server->processExit(thread->process->id);
    if (server->getWindow(ofExiting)) testFail("X11 process exit left the process's window");
    if (!server->getWindow(other)) testFail("X11 process exit took a window of another client");
    server->destroyWindow(other);
}

// Bug: on tab blur the owner window and its display were used unchecked, and a destroyed owner stayed the owner.
void testX11ClipboardOwnerGone() {
    BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(paletteTestMutex);
    x11_init();
    testNewInstruction(0);
    initPaletteTestServer();
    auto server = XServer::getServer();
    auto input = KNativeSystem::getCurrentInput();
    auto visual = std::make_shared<Visual>();
    visual->bits_per_rgb = 32;
    auto window = server->createNewWindow(0x7ffffff0, server->getRoot(), 2, 2, 32, 0, 0, InputOutput, 0, visual);
    server->selectionOwner = window->id;
    for (auto& blur : input->onFocusLost) blur(); // its display doesn't exist
    if (server->selectionOwner) testFail("X11 clipboard owner with no display stayed the owner");
    server->selectionOwner = window->id;
    server->destroyWindow(window->id);
    if (server->selectionOwner) testFail("X11 destroyed clipboard owner stayed the owner");
    server->selectionOwner = 0x7ffffff1; // no such window
    for (auto& blur : input->onFocusLost) blur();
    if (server->selectionOwner) testFail("X11 unknown clipboard owner stayed the owner");
}

// Bug: XFreeCursor did nothing, so every cursor made stayed for the whole session. X lets a client free a
// cursor a window still uses: the id goes at once, the cursor when the last user does.
void testX11FreeCursor() {
    BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(paletteTestMutex);
    x11_init();
    testNewInstruction(0);
    initPaletteTestServer();
    auto server = XServer::getServer();
    auto visual = std::make_shared<Visual>();
    visual->bits_per_rgb = 32;
    auto cursor = std::make_shared<XCursor>(68);
    const U32 id = cursor->id;
    server->addCursor(cursor);
    auto window = server->createNewWindow(0, server->getRoot(), 2, 2, 32, 0, 0, InputOutput, 0, visual);
    window->cursor = cursor;
    std::weak_ptr<XCursor> alive = cursor;
    cursor = nullptr;
    server->removeCursor(id);
    if (server->getCursor(id)) testFail("X11 freed cursor id still resolves");
    if (window->getCursor() != alive.lock()) testFail("X11 cursor in use by a window was freed");
    window->cursor = nullptr;
    if (!alive.expired()) testFail("X11 freed cursor outlived its last user");
    server->destroyWindow(window->id);
}

// Bug: every pointer motion stayed in the event queue, so a click waited behind all the positions before it.
void testX11MotionCoalesced() {
    BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(paletteTestMutex);
    x11_init();
    testNewInstruction(0);
    initPaletteTestServer();
    auto thread = testContext().thread;
    auto server = XServer::getServer();
    DisplayDataPtr data = server->getDisplayDataByAddressOfDisplay(thread->memory, server->openDisplay(thread));
    XEvent motion = {};
    motion.type = MotionNotify;
    motion.xmotion.window = 5;
    for (int x = 1; x <= 3; x++) {
        motion.xmotion.x = x;
        data->putEvent(motion);
    }
    XEvent press = {};
    press.type = ButtonPress;
    press.xbutton.window = 5;
    data->putEvent(press);
    motion.xmotion.x = 4;
    data->putEvent(motion);
    motion.xmotion.x = 5;
    motion.xmotion.state = 1; // a button is now held: not the same motion
    data->putEvent(motion);
    U32 count = data->lockEvents();
    if (count != 4) testFail("X11 queued motion was not coalesced, %u events", count);
    else if (data->getEvent(0)->xmotion.x != 3 || data->getEvent(1)->type != ButtonPress || data->getEvent(2)->xmotion.x != 4 || data->getEvent(3)->xmotion.x != 5)
        testFail("X11 motion coalescing lost the newest position or reordered a press");
    data->unlockEvents();
    server->closeDisplay(thread, data);
}

// Bug: -fitWindow resizes the screen to a size the cached XRR list does not hold, and the current
// configuration then fell back to entry 0 (1024x768 or the desktop) instead of the nearest size.
void testX11XrrCurrentAfterResize() {
    BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(paletteTestMutex);
    x11_init();
    testNewInstruction(0);
    initPaletteTestServer();
    auto thread = testContext().thread;
    auto server = XServer::getServer();
    auto screen = KNativeSystem::getScreen();
    U32 oldCx = screen->screenWidth(), oldCy = screen->screenHeight();
    DisplayDataPtr data = server->getDisplayDataByAddressOfDisplay(thread->memory, server->openDisplay(thread));
    XrrGetSizes(thread, data, 0, 0);
    KNativeSystem::changeScreenSize(810, 590);
    U32 index = XrrConfigCurrentConfiguration(thread, data, TEST_HEAP_ADDRESS);
    U32 cx = 0, cy = 0;
    if (!XrrGetSize(thread, data, index, cx, cy) || cx != 800 || cy != 600)
        testFail("XRR current mode for an 810x590 screen is %ux%u, not the nearest 800x600", cx, cy);
    KNativeSystem::changeScreenSize(oldCx, oldCy);
    server->closeDisplay(thread, data);
}

void testX11HiddenWindowInvalidation() {
    BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(paletteTestMutex);
    x11_init();
    testNewInstruction(0);
    initPaletteTestServer();
    auto server = XServer::getServer();
    auto visual = std::make_shared<Visual>();
    visual->bits_per_rgb = 8;
    auto window = server->createNewWindow(0, nullptr, 2, 2, 8, 0, 0, InputOutput, 0, visual);
    auto gc = server->createGC(window);
    gc->values.foreground = 42;
    window->fillRectangle(nullptr, gc, 0, 0, 2, 2);

    // A presentation consumes the display request but skips unmapped windows.
    // Their backing pixels remain dirty until they can actually be drawn.
    server->isDisplayDirty = false;
    window->draw();
    if (!window->isDirty) testFail("Hidden window lost its pending pixels");
    window->mapWindow();
    if (!server->isDisplayDirty) testFail("Mapping an already-dirty window did not request a redraw");

    window->unmapWindow();
    server->isDisplayDirty = false;
    window->draw();
    gc->values.foreground = 73;
    window->fillRectangle(nullptr, gc, 0, 0, 2, 2);
    if (!server->isDisplayDirty) testFail("Updating an already-dirty window did not request a redraw");
    server->removeGC(gc->id);
    server->destroyWindow(window->id);
}

void testX11DialogFocusRevert() {
    BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(paletteTestMutex);
    x11_init();
    testNewInstruction(0);
    initPaletteTestServer();
    auto server = XServer::getServer();
    auto visual = std::make_shared<Visual>();
    visual->bits_per_rgb = 8;
    const XWindowPtr& root = server->getRoot();
    auto owner = server->createNewWindow(0, root, 4, 4, 8, 0, 0, InputOutput, 0, visual);
    auto dialog = server->createNewWindow(0, root, 2, 2, 8, 1, 1, InputOutput, 0, visual);
    auto plain = server->createNewWindow(0, root, 2, 2, 8, 1, 1, InputOutput, 0, visual);
    dialog->setTransient(owner->id);
    owner->mapWindow();
    dialog->mapWindow();
    plain->mapWindow();

    // Wine focuses its windows with RevertToParent. Like a window manager, the server must give
    // focus back to a closing dialog's owner; the parent of a top-level dialog is the root, and
    // Wine then treats the owner as deactivated (a fullscreen game minimizes itself).
    if (server->setInputFocus(nullptr, dialog->id, RevertToParent, 0) != Success || server->getInputFocusWindow() != dialog)
        testFail("Could not focus the dialog");
    dialog->unmapWindow();
    if (server->getInputFocusWindow() != owner) testFail("Closing a dialog did not focus its owner window");

    // Explicit None and PointerRoot policies must also be honored for transients.
    dialog->mapWindow();
    if (server->setInputFocus(nullptr, dialog->id, RevertToNone, 0) != Success)
        testFail("Could not focus the dialog with RevertToNone");
    dialog->unmapWindow();
    U32 revertTo;
    U32 focus = server->getInputFocus(revertTo);
    if (focus != None || revertTo != RevertToNone)
        testFail("RevertToNone: got focus=%u (owner=%u), revert=%u; expected None", focus, owner->id, revertTo);

    dialog->mapWindow();
    if (server->setInputFocus(nullptr, dialog->id, RevertToPointerRoot, 0) != Success)
        testFail("Could not focus the dialog with RevertToPointerRoot");
    dialog->unmapWindow();
    focus = server->getInputFocus(revertTo);
    if (focus != PointerRoot || revertTo != RevertToPointerRoot)
        testFail("RevertToPointerRoot did not preserve the requested policy");

    // A window without an owner still reverts to its parent.
    if (server->setInputFocus(nullptr, plain->id, RevertToParent, 0) != Success || server->getInputFocusWindow() != plain)
        testFail("Could not focus the plain window");
    plain->unmapWindow();
    if (server->getInputFocusWindow() != root) testFail("RevertToParent did not focus the parent");

    server->setInputFocus(nullptr, PointerRoot, RevertToPointerRoot, 0);
    server->destroyWindow(dialog->id);
    server->destroyWindow(plain->id);
    server->destroyWindow(owner->id);
}

void testX11DisplayWindowCleanup() {
    BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(paletteTestMutex);
    x11_init();
    testNewInstruction(0);
    initPaletteTestServer();
    auto server = XServer::getServer();
    auto& context = testContext();
    auto first = server->getDisplayDataByAddressOfDisplay(context.memory, server->openDisplay(context.thread));
    auto second = server->getDisplayDataByAddressOfDisplay(context.memory, server->openDisplay(context.thread));
    auto visual = std::make_shared<Visual>();
    visual->bits_per_rgb = 8;
    auto root = server->getRoot();
    auto owner = server->createNewWindow(first->displayId, root, 8, 8, 8, 0, 0, InputOutput, 0, visual);
    auto child = server->createNewWindow(second->displayId, owner, 2, 2, 8, 1, 1, InputOutput, 0, visual);
    auto survivor = server->createNewWindow(second->displayId, root, 4, 4, 8, 20, 20, InputOutput, 0, visual);
    owner->mapWindow(); child->mapWindow(); survivor->mapWindow();
    server->setInputFocus(nullptr, child->id, RevertToParent, 0);

    server->closeDisplay(context.thread, first);
    if (server->getWindow(owner->id) || server->getWindow(child->id) || owner->mapped() || child->mapped())
        testFail("Closing a display retained its window or another client's inferior");
    if (server->getInputFocusWindow() != root)
        testFail("Closing a display retained focus on its destroyed window");
    if (!server->getWindow(survivor->id) || !survivor->mapped() || !server->getDisplayDataById(second->displayId))
        testFail("Closing a display destroyed an unrelated window or connection");

    server->processExit(context.process->id);
    if (server->getDisplayDataById(second->displayId) || server->getWindow(survivor->id) || survivor->mapped())
        testFail("Process exit left a ghost window or display connection");
    if (server->getWindow(root->id) != root)
        testFail("Display cleanup destroyed the server root");
    // Keep the shared test server usable if a regression fails above.
    server->setInputFocus(nullptr, PointerRoot, RevertToPointerRoot, 0);
    server->destroyWindow(child->id); server->destroyWindow(owner->id); server->destroyWindow(survivor->id);
}

// An override-redirect popup (a menu) bypasses window-manager activation: mapping one
// that offers WM_TAKE_FOCUS must not send it, or Wine activates the popup and closes
// the menu (Cinebench R11.5 File menu). A managed window still gets the handshake.
void testX11PopupNoTakeFocus() {
    BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(paletteTestMutex);
    x11_init();
    testNewInstruction(0);
    initPaletteTestServer();
    auto server = XServer::getServer();
    auto& context = testContext();
    auto display = server->getDisplayDataByAddressOfDisplay(context.memory, server->openDisplay(context.thread));
    auto visual = std::make_shared<Visual>();
    visual->bits_per_rgb = 8;
    auto root = server->getRoot();
    U32 protocols = server->internAtom(B("WM_PROTOCOLS"), false);
    U32 takeFocus = server->internAtom(B("WM_TAKE_FOCUS"), false);
    auto owner = server->createNewWindow(display->displayId, root, 8, 8, 8, 0, 0, InputOutput, 0, visual);
    auto popup = server->createNewWindow(display->displayId, root, 4, 4, 8, 1, 1, InputOutput, 0, visual);
    auto managed = server->createNewWindow(display->displayId, root, 4, 4, 8, 2, 2, InputOutput, 0, visual);
    XSetWindowAttributes attributes = {};
    attributes.override_redirect = True;
    popup->setAttributes(display, &attributes, CWOverrideRedirect);
    popup->setProperty(protocols, XA_ATOM, 32, sizeof(takeFocus), (U8*)&takeFocus, false);
    managed->setProperty(protocols, XA_ATOM, 32, sizeof(takeFocus), (U8*)&takeFocus, false);
    owner->mapWindow();
    server->setInputFocus(nullptr, owner->id, RevertToParent, 0);
    auto takeFocusSent = [&](const XWindowPtr& wnd) {
        XEvent event;
        return display->findAndRemoveEvent(wnd->id, ClientMessage, event) && event.xclient.message_type == protocols && event.xclient.data.l[0] == (S32)takeFocus;
    };
    popup->mapWindow();
    if (takeFocusSent(popup)) testFail("Mapping an override-redirect popup sent WM_TAKE_FOCUS");
    if (server->getInputFocusWindow() != owner) testFail("Mapping an override-redirect popup moved focus from its owner");
    managed->mapWindow();
    if (!takeFocusSent(managed)) testFail("Mapping a managed window did not send WM_TAKE_FOCUS");

    server->setInputFocus(nullptr, PointerRoot, RevertToPointerRoot, 0);
    server->closeDisplay(context.thread, display);
}

void testX11PaletteInvalidation() {
    BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(paletteTestMutex);
    x11_init();
    testNewInstruction(0);
    initPaletteTestServer();
    auto server = XServer::getServer();
    auto visual = std::make_shared<Visual>();
    visual->bits_per_rgb = 8;
    auto map = server->getColorMap(server->createColorMap(visual.get(), AllocNone));
    for (U32 pixel : map->nativePixels) if (pixel) testFail("New colormap contains undefined RGB values");
    auto first = server->createNewWindow(0, nullptr, 2, 2, 8, 0, 0, InputOutput, 0, visual);
    auto second = server->createNewWindow(0, nullptr, 2, 2, 8, 0, 0, InputOutput, 0, visual);
    first->colorMap = second->colorMap = map;
    first->isDirty = second->isDirty = false;
    map->colors[42].flags = COLOR_ALLOCATED | COLOR_WRITE;
    CPU* cpu = testContext().cpu;
    auto memory = cpu->memory;
    U32 color = TEST_HEAP_ADDRESS;
    memory->writed(color, 42);
    memory->writew(color + 4, 0x1212); memory->writew(color + 6, 0x3434); memory->writew(color + 8, 0x5656);
    memory->writeb(color + 10, 7);
    U32 args[] = {0, map->id, color};
    for (U32 i = 0; i < 3; i++) memory->writed(cpu->seg[SS].address + cpu->reg[4].u32 + (i + 1) * 4, args[i]);
    server->isDisplayDirty = false;
    callX11(cpu, X11_STORE_COLOR);
    if (EAX != Success || !first->isDirty || !second->isDirty || !server->isDisplayDirty)
        testFail("Palette-only change did not invalidate every sharing window");
    map->buildCache();
    if (map->nativePixels[42] != 0x123456) testFail("Palette RGB cache did not update");
    // Replacing a window's map must also invalidate its converted pixels.
    first->isDirty = false;
    XSetWindowAttributes attributes = {};
    attributes.colormap = server->createColorMap(visual.get(), AllocNone);
    first->setAttributes(nullptr, &attributes, 1L << 13);
    if (!first->isDirty || first->colorMap == map) testFail("Colormap replacement did not invalidate the window");
    // AllocAll must make every palette cell writable, not just cell zero.
    visual->c_class = PseudoColor;
    visual->map_entries = MAX_COLORMAP_SIZE;
    U32 visualAddress = TEST_HEAP_ADDRESS + 64;
    visual->write(memory, visualAddress);
    U32 createArgs[] = {77, 0, visualAddress, AllocAll};
    for (U32 i = 0; i < 4; i++) memory->writed(cpu->seg[SS].address + cpu->reg[4].u32 + (i + 1) * 4, createArgs[i]);
    callX11(cpu, X11_CREATE_COLORMAP);
    auto privateMap = server->getColorMap(EAX);
    if (!privateMap) testFail("AllocAll did not create a colormap");
    for (U32 i = 0; i < MAX_COLORMAP_SIZE; i++) {
        U32 uses = 0;
        if (privateMap->colors[i].flags != (COLOR_ALLOCATED | COLOR_WRITE) ||
            !privateMap->colors[i].uses.get(77, uses) || uses != 1)
            testFail("AllocAll did not allocate writable cell %u", i);
    }
    server->destroyWindow(first->id);
    server->destroyWindow(second->id);
}

#if defined(BOXEDWINE_MULTI_THREADED) && !defined(__EMSCRIPTEN__)
#include <SDL.h>
#include "../../../platform/sdl/knativescreenSDL.h"

// Catches: a window destroyed while a composite on the main thread is past its mapped check getting a texture
// cache entry after clearTextureCache found none, which nothing would ever remove.
void testX11ClearedUndrawnWindowGetsNoCache() {
    initPaletteTestServer();
    KNativeScreenSDL* screen = dynamic_cast<KNativeScreenSDL*>(KNativeSystem::getScreen().get());
    if (!screen) {
        testFail("the test screen is not a KNativeScreenSDL");
        return;
    }
    const U32 id = 0x7FFFFF01; // no XWindow has it
    U32 pixel = 0;
    screen->clearTextureCache(id); // never drawn: returns without the main thread
    screen->putBitsOnWnd(id, (U8*)&pixel, 32, 4, 0, 0, 1, 1, nullptr, true); // the composite that was past the check
    if (screen->hasTextureCache(id)) {
        testFail("a window cleared before its first draw got a cache entry");
        return; // removing it would need the main thread's SDL loop, which the runner doesn't have
    }
    // Only for the composite in flight: the next one starts with clear().
    const U32 later = 0x7FFFFF02;
    screen->clearTextureCache(later);
    screen->clear();
    screen->putBitsOnWnd(later, (U8*)&pixel, 32, 4, 0, 0, 1, 1, nullptr, true);
    if (!screen->hasTextureCache(later)) {
        testFail("a new composite still skipped a window cleared before it");
    }
}
#endif

#endif
