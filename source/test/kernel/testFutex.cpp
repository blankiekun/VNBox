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

#include "devntsync.h"
#include "ksignal.h"
#include "kstat.h"
#include "../../io/fsvirtualnode.h"

#include <atomic>
#include <chrono>
#include <thread>

namespace {

constexpr U32 TEST_FUTEX_ADDRESS = TEST_HEAP_ADDRESS + 0x980;
constexpr U32 TEST_FUTEX_WAIT = 0;
constexpr U32 TEST_FUTEX_WAKE = 1;
constexpr U32 TEST_FUTEX_PRIVATE_FLAG = 128;
constexpr U32 TEST_FUTEX_VALUE = 0x12345678;

bool waitForFutexWorker(const std::atomic<bool>& done, U32 timeoutMs) {
    auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    while (!done.load(std::memory_order_acquire) && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return done.load(std::memory_order_acquire);
}

} // namespace

void testSharedFutexUnmappedAddressReturnsEFAULT() {
    TestContext& context = testContext();
    constexpr U32 address = 0x61000000;
    if (context.memory->mmap(context.thread, address, K_PAGE_SIZE,
        K_PROT_READ | K_PROT_WRITE, K_MAP_FIXED | K_MAP_PRIVATE, -1, 0) != address) {
        testFail("map shared-futex test page");
        return;
    }
    context.memory->writed(address, TEST_FUTEX_VALUE);
    if (context.thread->futex(address, TEST_FUTEX_WAKE, 1, 0, 0, 0, false) != 0) {
        testFail("mapped shared futex wake without waiters must return zero");
    }
    if (context.memory->unmap(address, K_PAGE_SIZE) != 0) {
        testFail("unmap shared-futex test page");
        return;
    }
    for (bool time64 : {false, true}) {
        for (U32 command : {TEST_FUTEX_WAIT, TEST_FUTEX_WAKE}) {
            U32 result = context.thread->futex(address, command, TEST_FUTEX_VALUE,
                0, 0, 0, time64);
            if (result != (U32)-K_EFAULT) {
                testFail("unmapped shared futex command %u time64 %d expected EFAULT, got %d",
                    command, time64, (S32)result);
            }
        }
    }
}

// Catches the #116 clock and deadline math going back: a FUTEX_WAIT_BITSET deadline read on the wrong clock (a
// monotonic one against the epoch times out at once, a realtime one as monotonic never does), a past deadline not
// timing out, or initFutex leaving mask 0 so FUTEX_WAKE_BITSET can't wake a plain FUTEX_WAIT.
void testFutexWaitBitsetDeadline() {
    TestContext& context = testContext();
    constexpr U32 WORD = TEST_FUTEX_ADDRESS + 0x40;
    constexpr U32 TIMESPEC = TEST_FUTEX_ADDRESS + 0x48;
    constexpr U32 WAIT_BITSET = 9;
    constexpr U32 WAKE_BITSET = 10;
    constexpr U32 CLOCK_REALTIME_FLAG = 256;
    constexpr U32 PRIVATE = TEST_FUTEX_PRIVATE_FLAG;
    constexpr S64 HOUR = 3600;
    KMemory* memory = context.memory;
    KThread* mainThread = context.thread;
    auto writeTimespec = [memory](U64 micros) {
        memory->writed(TIMESPEC, (U32)(micros / 1000000));
        memory->writed(TIMESPEC + 4, (U32)(micros % 1000000) * 1000);
    };
    memory->writed(WORD, TEST_FUTEX_VALUE);

    // a past deadline on either clock times out, after the value compare (the monotonic clock may be under 1 s)
    U64 monotonicNow = KSystem::getMicroCounter();
    writeTimespec(monotonicNow > 1000000 ? monotonicNow - 1000000 : 0);
    U32 result = mainThread->futex(WORD, WAIT_BITSET | PRIVATE, TEST_FUTEX_VALUE, TIMESPEC, 0, ~0U, false);
    if (result != (U32)-K_ETIMEDOUT) {
        testFail("monotonic WAIT_BITSET deadline in the past: expected ETIMEDOUT, got %d", (S32)result);
    }
    writeTimespec(KSystem::getSystemTimeAsMicroSeconds() - 1000000);
    result = mainThread->futex(WORD, WAIT_BITSET | PRIVATE | CLOCK_REALTIME_FLAG, TEST_FUTEX_VALUE, TIMESPEC, 0, ~0U, false);
    if (result != (U32)-K_ETIMEDOUT) {
        testFail("realtime WAIT_BITSET deadline 1 s ago: expected ETIMEDOUT, got %d", (S32)result);
    }
    // an empty bitset or a bad timespec is EINVAL
    writeTimespec(KSystem::getMicroCounter() + HOUR * 1000000);
    result = mainThread->futex(WORD, WAIT_BITSET | PRIVATE, TEST_FUTEX_VALUE, TIMESPEC, 0, 0, false);
    if (result != (U32)-K_EINVAL) {
        testFail("WAIT_BITSET with an empty bitset: expected EINVAL, got %d", (S32)result);
    }
    memory->writed(TIMESPEC + 4, 1000000000);
    result = mainThread->futex(WORD, WAIT_BITSET | PRIVATE, TEST_FUTEX_VALUE, TIMESPEC, 0, ~0U, false);
    if (result != (U32)-K_EINVAL) {
        testFail("WAIT_BITSET with nanoseconds of 1e9: expected EINVAL, got %d", (S32)result);
    }

    // a deadline an hour ahead must block, and WAKE_BITSET with mask 1 must wake it, a plain FUTEX_WAIT too
    struct Case { const char* name; U32 op; bool realtime; bool relative; };
    const Case cases[] = {
        {"monotonic WAIT_BITSET", WAIT_BITSET | PRIVATE, false, false},
        {"realtime WAIT_BITSET", WAIT_BITSET | PRIVATE | CLOCK_REALTIME_FLAG, true, false},
        {"relative FUTEX_WAIT", TEST_FUTEX_WAIT | PRIVATE, false, true},
    };
    for (const Case& c : cases) {
        U64 base = c.relative ? 0 : (c.realtime ? KSystem::getSystemTimeAsMicroSeconds() : KSystem::getMicroCounter());
        writeTimespec(base + HOUR * 1000000);
        KThread* waiter = context.process->createThread();
#ifdef BOXEDWINE_MULTI_THREADED
        std::atomic<bool> done(false);
        std::atomic<U32> waitResult(0);
        std::thread worker([waiter, &c, &done, &waitResult]() {
            KThread::setCurrentThread(waiter);
            waitResult.store(waiter->futex(WORD, c.op, TEST_FUTEX_VALUE, TIMESPEC, 0, ~0U, false), std::memory_order_release);
            done.store(true, std::memory_order_release);
            KThread::setCurrentThread(nullptr);
        });
        U32 woken = 0;
        auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(1000);
        while (!done.load(std::memory_order_acquire) && !woken && std::chrono::steady_clock::now() < deadline) {
            woken = mainThread->futex(WORD, WAKE_BITSET | PRIVATE, 1, 0, 0, 1, false);
            if (!woken) {
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
        }
        if (!waitForFutexWorker(done, 1000)) {
            mainThread->futex(WORD, TEST_FUTEX_WAKE | PRIVATE, 1, 0, 0, 0, false);
            waitForFutexWorker(done, 1000);
        }
        worker.join();
        KThread::setCurrentThread(mainThread);
        result = waitResult.load(std::memory_order_acquire);
        if (woken != 1 || result != 0) {
            testFail("%s 1 h ahead: WAKE_BITSET(mask 1) woke %u, wait returned %d, expected 1 and 0", c.name, woken, (S32)result);
        }
#else
        {
            ChangeThread changeThread(waiter);
            result = waiter->futex(WORD, c.op, TEST_FUTEX_VALUE, TIMESPEC, 0, ~0U, false);
        }
        if (result != (U32)-K_WAIT) {
            testFail("%s 1 h ahead: expected the wait to block, got %d", c.name, (S32)result);
        }
        U32 woken = mainThread->futex(WORD, WAKE_BITSET | PRIVATE, 1, 0, 0, 1, false);
        if (woken != 1) {
            testFail("%s: WAKE_BITSET(mask 1) woke %u waiters, expected 1", c.name, woken);
            mainThread->futex(WORD, TEST_FUTEX_WAKE | PRIVATE, 1, 0, 0, 0, false);
        }
        {
            ChangeThread changeThread(waiter);
            result = waiter->futex(WORD, c.op, TEST_FUTEX_VALUE, TIMESPEC, 0, ~0U, false);
        }
        if (result != 0) {
            testFail("%s: the woken wait must return 0, got %d", c.name, (S32)result);
        }
#endif
        context.process->deleteThread(waiter);
    }
}

// Catches: thread exit never walking the robust list (NULL list_op_pending ended it, as it always is), ignoring
// futex_offset, or marking a lock the dying thread doesn't hold.
void testRobustListOnThreadExit() {
    TestContext& context = testContext();
    constexpr U32 PAGE = 0x61400000;
    constexpr U32 HEAD = PAGE;
    constexpr U32 LOCK_OFFSET = 20; // glibc's i386 pthread_mutex_t: __list is 20 bytes after __lock
    constexpr U32 HELD = PAGE + 0x100;
    constexpr U32 NOT_HELD = PAGE + 0x200;
    constexpr U32 PENDING = PAGE + 0x300;
    constexpr U32 WAITERS = 0x80000000;
    constexpr U32 OWNER_DIED = 0x40000000;
    KMemory* memory = context.memory;
    if (memory->mmap(context.thread, PAGE, K_PAGE_SIZE, K_PROT_READ | K_PROT_WRITE, K_MAP_FIXED | K_MAP_PRIVATE, -1, 0) != PAGE) {
        testFail("map robust list page");
        return;
    }
    for (bool withPending : {false, true}) {
        KThread* dying = context.process->createThread();
        memory->writed(HEAD, HELD + LOCK_OFFSET);
        memory->writed(HEAD + 4, (U32)-(S32)LOCK_OFFSET);
        memory->writed(HEAD + 8, withPending ? PENDING + LOCK_OFFSET : 0);
        memory->writed(HELD + LOCK_OFFSET, NOT_HELD + LOCK_OFFSET);
        memory->writed(NOT_HELD + LOCK_OFFSET, HEAD);
        memory->writed(HELD, dying->id | WAITERS);
        memory->writed(NOT_HELD, (dying->id + 1) | WAITERS);
        memory->writed(PENDING, dying->id);
        if (dying->set_robust_list(HEAD, 12) != 0) {
            testFail("set_robust_list");
        }
        context.process->deleteThread(dying);
        if (memory->readd(HELD) != (OWNER_DIED | WAITERS)) {
            testFail("held robust lock after its owner died: 0x%X", memory->readd(HELD));
        }
        if ((memory->readd(NOT_HELD) & OWNER_DIED) != 0) {
            testFail("a robust lock someone else holds was marked: 0x%X", memory->readd(NOT_HELD));
        }
        if ((memory->readd(PENDING) == OWNER_DIED) != withPending) {
            testFail("pending robust lock (listed %d): 0x%X", withPending, memory->readd(PENDING));
        }
    }
    memory->unmap(PAGE, K_PAGE_SIZE);
}

void testTerminatingThreadDoesNotEnterFutexWait() {
#ifdef BOXEDWINE_MULTI_THREADED
    TestContext& context = testContext();
    KThread* mainThread = context.thread;
    KThread* waiter = context.process->createThread();
    std::atomic<bool> done(false);
    std::atomic<U32> result(0);

    context.memory->writed(TEST_FUTEX_ADDRESS, TEST_FUTEX_VALUE);
    waiter->terminating = true;

    std::thread worker([waiter, &done, &result]() {
        KThread::setCurrentThread(waiter);
        result.store(waiter->futex(TEST_FUTEX_ADDRESS, TEST_FUTEX_WAIT | TEST_FUTEX_PRIVATE_FLAG, TEST_FUTEX_VALUE, 0, 0, 0, false), std::memory_order_release);
        done.store(true, std::memory_order_release);
        KThread::setCurrentThread(nullptr);
    });

    if (!waitForFutexWorker(done, 100)) {
        KThread::setCurrentThread(mainThread);
        mainThread->futex(TEST_FUTEX_ADDRESS, TEST_FUTEX_WAKE | TEST_FUTEX_PRIVATE_FLAG, 1, 0, 0, 0, false);
        waitForFutexWorker(done, 1000);
        testFail("terminating thread entered futex wait before returning EINTR");
    }

    worker.join();
    KThread::setCurrentThread(mainThread);

    const U32 expected = -K_EINTR;
    if (result.load(std::memory_order_acquire) != expected) {
        testFail("terminating futex wait expected %d (0x%X), got %d (0x%X)", (S32)expected, expected, (S32)result.load(std::memory_order_acquire), result.load(std::memory_order_acquire));
    }

    context.process->deleteThread(waiter);
#endif
}

#ifndef BOXEDWINE_MULTI_THREADED
namespace {

constexpr U32 NTSYNC_TEST_PAGE = 0x61600000;
constexpr U32 NTSYNC_INDEX_OFFSET = 20;
constexpr U32 NTSYNC_NO_INDEX = 0xABAB;
constexpr U32 IOC_CREATE_SEM = 0x40084e80;
constexpr U32 IOC_SEM_RELEASE = 0xc0044e81;
constexpr U32 IOC_WAIT_ANY = 0xc0284e82;
constexpr U32 IOC_WAIT_ALL = 0xc0284e83;
constexpr U32 IOC_CREATE_EVENT = 0x40084e87;
constexpr U32 IOC_EVENT_SET = 0x80044e88;
constexpr U32 IOC_SEM_READ = 0x80084e8b;
constexpr U32 IOC_EVENT_READ = 0x80084e8d;

template <typename T> U32 ntsyncIoctl(KThread* thread, T* target, U32 request, U32 arg) {
    ChangeThread c(thread);
    thread->cpu->reg[2].u32 = arg; // IOCTL_ARG1
    return target->ioctl(thread, request);
}

FsOpenNode* openTestNtsync() {
    std::shared_ptr<FsNode> node = std::make_shared<FsVirtualNode>(0, k_mdev(10, 124), B("/dev/ntsync"), openDevNtsync,
        K__S_IWRITE | K__S_IREAD | K__S_IFCHR, nullptr, 0, 0, 0);
    return openDevNtsync(node, K_O_RDWR, 0);
}

// struct ntsync_wait_args
void writeNtsyncWaitArgs(KMemory* memory, U32 args, U64 timeout, U32 objs, U32 count) {
    memory->writeq(args, timeout);
    memory->writeq(args + 8, objs);
    memory->writed(args + 16, count);
    memory->writed(args + NTSYNC_INDEX_OFFSET, NTSYNC_NO_INDEX);
    memory->writed(args + 24, 0); // flags: monotonic
    memory->writed(args + 28, 1); // owner
    memory->writed(args + 32, 0); // alert
    memory->writed(args + 36, 0); // pad
}

// What a timeout timer or another wake does: the scheduler runs the blocked ioctl again.
void wakeBlockedThread(KThread* thread) {
    BOXEDWINE_CONDITION cond = thread->waitingCond;
    if (cond) {
        cond->signalAll();
    }
}

} // namespace

// Catches: a thread that takes a signal during WAIT_ANY staying queued on the event, as it was before PR 107, so the
// next set is claimed for it and the thread still waiting sleeps on. Linux takes it out of the wait for the handler.
void testNtsyncSignalDuringWaitLeavesEvent() {
    TestContext& context = testContext();
    constexpr U32 PAGE = NTSYNC_TEST_PAGE;
    constexpr U32 EVENT_ARGS = PAGE;
    constexpr U32 OBJS = PAGE + 0x10;
    constexpr U32 WAIT1 = PAGE + 0x40;
    constexpr U32 WAIT2 = PAGE + 0x80;
    constexpr U32 INDEX_OFFSET = NTSYNC_INDEX_OFFSET;
    constexpr U32 STACK = PAGE + K_PAGE_SIZE / 2;
    constexpr U32 NO_INDEX = NTSYNC_NO_INDEX;
    constexpr U32 HANDLER = 0x2000;
    KMemory* memory = context.memory;
    if (memory->mmap(context.thread, PAGE, K_PAGE_SIZE, K_PROT_READ | K_PROT_WRITE, K_MAP_FIXED | K_MAP_PRIVATE, -1, 0) != PAGE) {
        testFail("map ntsync test page");
        return;
    }
    KProcess* process = context.process.get();
    FsOpenNode* device = openTestNtsync();
    auto ioctl = [](KThread* thread, auto* target, U32 request, U32 arg) {
        return ntsyncIoctl(thread, target, request, arg);
    };
    // manual-reset off, not signaled
    memory->writed(EVENT_ARGS, 0);
    memory->writed(EVENT_ARGS + 4, 0);
    const U32 eventFd = ioctl(context.thread, device, IOC_CREATE_EVENT, EVENT_ARGS);
    KFileDescriptorPtr event = process->getFileDescriptor(eventFd);
    if (!event) {
        testFail("create ntsync event: %d", (S32)eventFd);
        memory->unmap(PAGE, K_PAGE_SIZE);
        return;
    }
    memory->writed(OBJS, eventFd);
    for (U32 args : {WAIT1, WAIT2}) {
        writeNtsyncWaitArgs(memory, args, ~0ULL, OBJS, 1); // no timeout
    }
    KThread* signaled = process->createThread();
    KThread* other = process->createThread();
    if (ioctl(signaled, device, IOC_WAIT_ANY, WAIT1) != (U32)-K_WAIT || ioctl(other, device, IOC_WAIT_ANY, WAIT2) != (U32)-K_WAIT) {
        testFail("both threads must block on the unset event");
    }
    const KSigAction savedAction = process->sigActions[K_SIGUSR1];
    process->sigActions[K_SIGUSR1].handlerAndSigAction = HANDLER;
    process->sigActions[K_SIGUSR1].flags = 0;
    signaled->cpu->reg[4].u32 = STACK;
    signaled->signal(K_SIGUSR1, false);
    process->sigActions[K_SIGUSR1] = savedAction;
    if (signaled->cpu->eip.u32 != HANDLER) {
        testFail("the handler must be entered: eip 0x%X", signaled->cpu->eip.u32);
    }

    ioctl(context.thread, event->kobject.get(), IOC_EVENT_SET, PAGE + 0x20);
    const U32 otherResult = ioctl(other, device, IOC_WAIT_ANY, WAIT2);
    if (otherResult != 0 || memory->readd(WAIT2 + INDEX_OFFSET) != 0) {
        testFail("the thread still waiting must get the event: result %d, index 0x%X", (S32)otherResult, memory->readd(WAIT2 + INDEX_OFFSET));
    }
    if (memory->readd(WAIT1 + INDEX_OFFSET) != NO_INDEX) {
        testFail("the thread in its handler must not be handed the event");
    }
    ioctl(context.thread, event->kobject.get(), IOC_EVENT_READ, PAGE + 0x28);
    if (memory->readd(PAGE + 0x2c) != 0) {
        testFail("the auto-reset event must be taken once");
    }
    process->deleteThread(signaled);
    process->deleteThread(other);
    process->close(eventFd);
    delete device;
    memory->unmap(PAGE, K_PAGE_SIZE);
}

// Catches: the single-threaded rerun of WAIT_ALL not finding its own wait by (thread, argp, all), or tryWakeAll
// taking one object of the set. Either way WaitForMultipleObjects(bWaitAll) gets only part of its objects or never wakes.
void testNtsyncWaitAllRerunTakesEveryObject() {
    TestContext& context = testContext();
    constexpr U32 PAGE = NTSYNC_TEST_PAGE;
    constexpr U32 SEM_ARGS = PAGE;
    constexpr U32 OBJS = PAGE + 0x10;
    constexpr U32 RELEASE = PAGE + 0x20;
    constexpr U32 READ = PAGE + 0x28;
    constexpr U32 WAIT = PAGE + 0x40;
    KMemory* memory = context.memory;
    if (memory->mmap(context.thread, PAGE, K_PAGE_SIZE, K_PROT_READ | K_PROT_WRITE, K_MAP_FIXED | K_MAP_PRIVATE, -1, 0) != PAGE) {
        testFail("map ntsync test page");
        return;
    }
    KProcess* process = context.process.get();
    FsOpenNode* device = openTestNtsync();
    memory->writed(SEM_ARGS, 0); // count
    memory->writed(SEM_ARGS + 4, 2); // max
    const U32 fds[2] = {ntsyncIoctl(context.thread, device, IOC_CREATE_SEM, SEM_ARGS), ntsyncIoctl(context.thread, device, IOC_CREATE_SEM, SEM_ARGS)};
    KFileDescriptorPtr sems[2] = {process->getFileDescriptor(fds[0]), process->getFileDescriptor(fds[1])};
    if (!sems[0] || !sems[1]) {
        testFail("create ntsync semaphores: %d %d", (S32)fds[0], (S32)fds[1]);
        delete device;
        memory->unmap(PAGE, K_PAGE_SIZE);
        return;
    }
    auto release = [&](int i) {
        memory->writed(RELEASE, 1);
        ntsyncIoctl(context.thread, sems[i]->kobject.get(), IOC_SEM_RELEASE, RELEASE);
    };
    auto semCount = [&](int i) {
        ntsyncIoctl(context.thread, sems[i]->kobject.get(), IOC_SEM_READ, READ);
        return memory->readd(READ);
    };
    memory->writed(OBJS, fds[0]);
    memory->writed(OBJS + 4, fds[1]);
    writeNtsyncWaitArgs(memory, WAIT, ~0ULL, OBJS, 2);
    KThread* waiter = process->createThread();

    U32 result = ntsyncIoctl(waiter, device, IOC_WAIT_ALL, WAIT);
    if (result != (U32)-K_WAIT) {
        testFail("WAIT_ALL on two unset semaphores must block: %d", (S32)result);
    }
    release(0);
    if (semCount(0) != 1) {
        testFail("WAIT_ALL must not take the one released semaphore: count %d", semCount(0));
    }
    wakeBlockedThread(waiter);
    result = ntsyncIoctl(waiter, device, IOC_WAIT_ALL, WAIT);
    if (result != (U32)-K_WAIT) {
        testFail("the rerun with one semaphore released must still block: %d", (S32)result);
    }
    release(1);
    result = ntsyncIoctl(waiter, device, IOC_WAIT_ALL, WAIT);
    if (result != 0 || memory->readd(WAIT + NTSYNC_INDEX_OFFSET) != 0) {
        testFail("the rerun with both released must return 0 and index 0: result %d, index 0x%X", (S32)result, memory->readd(WAIT + NTSYNC_INDEX_OFFSET));
    }
    if (semCount(0) != 0 || semCount(1) != 0) {
        testFail("WAIT_ALL must take both semaphores: counts %d %d", semCount(0), semCount(1));
    }
    process->deleteThread(waiter);
    process->close(fds[0]);
    process->close(fds[1]);
    delete device;
    memory->unmap(PAGE, K_PAGE_SIZE);
}

// Catches: a wait whose absolute timeout has passed not returning ETIMEDOUT (a timed wait hangs), or leaving its record
// queued, so a later wait from the same args is resumed instead of starting anew or loses the event to the dead record.
void testNtsyncWaitTimeoutLeavesNoWait() {
    TestContext& context = testContext();
    constexpr U32 PAGE = NTSYNC_TEST_PAGE;
    constexpr U32 EVENT_ARGS = PAGE;
    constexpr U32 OBJS = PAGE + 0x10;
    constexpr U32 WAIT = PAGE + 0x40;
    KMemory* memory = context.memory;
    if (memory->mmap(context.thread, PAGE, K_PAGE_SIZE, K_PROT_READ | K_PROT_WRITE, K_MAP_FIXED | K_MAP_PRIVATE, -1, 0) != PAGE) {
        testFail("map ntsync test page");
        return;
    }
    KProcess* process = context.process.get();
    FsOpenNode* device = openTestNtsync();
    // auto-reset, not signaled
    memory->writed(EVENT_ARGS, 0);
    memory->writed(EVENT_ARGS + 4, 0);
    const U32 eventFd = ntsyncIoctl(context.thread, device, IOC_CREATE_EVENT, EVENT_ARGS);
    KFileDescriptorPtr event = process->getFileDescriptor(eventFd);
    if (!event) {
        testFail("create ntsync event: %d", (S32)eventFd);
        delete device;
        memory->unmap(PAGE, K_PAGE_SIZE);
        return;
    }
    memory->writed(OBJS, eventFd);
    KThread* waiter = process->createThread();
    const U64 nowNs = KSystem::getMicroCounter() * 1000;

    writeNtsyncWaitArgs(memory, WAIT, nowNs - 1000000, OBJS, 1); // 1 ms ago
    U32 result = ntsyncIoctl(waiter, device, IOC_WAIT_ANY, WAIT);
    if (result != (U32)-K_ETIMEDOUT || memory->readd(WAIT + NTSYNC_INDEX_OFFSET) != NTSYNC_NO_INDEX) {
        testFail("a wait past its monotonic timeout must return ETIMEDOUT: result %d, index 0x%X", (S32)result, memory->readd(WAIT + NTSYNC_INDEX_OFFSET));
    }

    writeNtsyncWaitArgs(memory, WAIT, nowNs + 3600000000000ULL, OBJS, 1); // in an hour
    result = ntsyncIoctl(waiter, device, IOC_WAIT_ANY, WAIT);
    if (result != (U32)-K_WAIT) {
        testFail("the next wait from the same args must block anew until its own timeout: %d", (S32)result);
    }
    ntsyncIoctl(context.thread, event->kobject.get(), IOC_EVENT_SET, PAGE + 0x20);
    result = ntsyncIoctl(waiter, device, IOC_WAIT_ANY, WAIT);
    if (result != 0 || memory->readd(WAIT + NTSYNC_INDEX_OFFSET) != 0) {
        testFail("the new wait must get the event: result %d, index 0x%X", (S32)result, memory->readd(WAIT + NTSYNC_INDEX_OFFSET));
    }
    ntsyncIoctl(context.thread, event->kobject.get(), IOC_EVENT_READ, PAGE + 0x28);
    if (memory->readd(PAGE + 0x2c) != 0) {
        testFail("the auto-reset event must be taken by the new wait");
    }
    process->deleteThread(waiter);
    process->close(eventFd);
    delete device;
    memory->unmap(PAGE, K_PAGE_SIZE);
}
#endif

#endif
