/*
 *  Copyright (C) 2012-2026  The BoxedWine Team
 *
 *  This program is free software; you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation; either version 2 of the License, or
 *  (at your option) any later version.
 */

#ifndef __TEST_CPU_H__
#define __TEST_CPU_H__

#include <string>
#include <vector>

#define TEST_STACK_ADDRESS 0xE0000000
#define TEST_HEAP_ADDRESS 0xF0000000
#define TEST_CODE_ADDRESS 0xD0000000
#define TEST_HEAP_SEG 0x213
#define TEST_CODE_SEG 0x223
#define TEST_STACK_SEG 0x233
#define TEST_CODE_SEG_16 0x243

struct TestContext {
    KProcessPtr process;
    KMemory* memory = nullptr;
    KThread* thread = nullptr;
    CPU* cpu = nullptr;
    U32 codeIp = TEST_CODE_ADDRESS;
    bool failed = false;
    std::vector<std::string> failures;
};

// A guest process of its own, current until the end of the scope.
class ScopedTestProcess {
public:
    ScopedTestProcess();
    ~ScopedTestProcess();
    ScopedTestProcess(const ScopedTestProcess&) = delete;
    ScopedTestProcess& operator=(const ScopedTestProcess&) = delete;

    KProcessPtr process;
    KMemory* memory;
    KThread* thread;

private:
    KThread* hostThread;
};

struct TestEntry {
    void (*function)();
    const char* name;
    U32 flags = 0;
};

constexpr U32 TEST_ENTRY_SERIAL = 1u << 0;

TestContext& testContext();
void testNewInstruction(int flags);
void testPushCode8(int value);
void testPushCode16(int value);
void testPushCode32(int value);
void testRunCPU();
// Joins a guest thread started with scheduleThread and removes it from its process. A thread that stops at TestEnd
// stays in the process, so without this kill() and other process-wide signals could pick it in a later test.
#ifdef BOXEDWINE_MULTI_THREADED
void testJoinAndDeleteThread(KThread* thread);
#endif
void testCloneVmCompiledEntryHelpers();
void testSingleThreadSchedulerTimeSlice();
void testSingleThreadSchedulerTimers();
void testSingleThreadSchedulerWakeChain();
void testFail(const char* msg, ...);
void testRunParallel(const TestEntry* entries, size_t entryCount, U32 workerCount = 0);
void testJitSignalPendingReset();
void testArmJitPollExitState();
void testJitSignalPendingQueuedSignal();
void testJitSignalPendingDispatch();
void testX87ExceptionSummaryState();
void testDefaultUserSegmentsUseGdtSelectors();
void testSignalHandlerSegmentsUseGdtSelectors();
void testWasmWin16PointerArithmetic();
void testJitSegmentFaultLeavesCompiledBlock();
void testSignalReturnRefreshesCodeSegmentSize();
void testSignalAlternateStackDeliverySemantics();
void testSignalOnStackWithoutConfiguredAlternateStack();
void testSigaltstackReportsActualStackState();
void testSignalReturnPreservesLoadedInvalidTlsSelector();
void testSignalReturnDiscardsHandlerLazyFlags();
void testSignalHandlerClearsTraceFlagUntilReturn();
bool testIsFastMode();
void testSetFastMode(bool fast);
void testWasmJitOnlyBlockEntryIsCallable();
void testWasmJitMaterializedConditions();
void testWasmJitLoopRegisterState();
void testWasmJitLoopRegisterFaults();
void testWasmJitLoopRegisterCodeWrite();
void testWasmJitForwardLoopBranches();
void testWasmJitForwardBranches();
void testWasmJitLoopReachability();
void testWasmJitRepMovsdState();
void testWasmJitMultipleLoops();
void testWasmJitConditionalSideExits();
#ifndef BOXEDWINE_MULTI_THREADED
void testWasmJitSideExitTargetRewritten();
#endif
void testWasmJitSseCompareConditions();
void testWasmJitFpuCache();
void testWasmJitFpuMemory();
void testWasmJitFpuIntegerStores();
void testWasmJitFpuInt64();
void testWasmJitFpuRawInt64();
void testWasmJitFpuIntegerFaults();
void testWasmJitFpuExtended();
void testWasmJitFpuBcd();
void testWasmJitFpuExtendedStore();
void testWasmJitFpuExtendedStoreLoops();
void testWasmJitFpuBcdDecode();
void testWasmJitFpuBcdStore();
void testWasmJitFpuBcdStoreLoops();
void testWasmJitFpu80Faults();
void testWasmJitFpuExamine();
void testWasmJitFpuMath();
void testWasmJitFpuMathSequences();
void testWasmJitFpuMathRepresentations();
void testWasmJitFpuMathRepresentationLoops();
void testWasmJitFpuMathRepresentationFaults();
void testWasmJitFpuMathLoops();
void testWasmJitFpuMathFaults();
void testWasmJitFpuRemainder();
void testWasmJitFpuRemainderInputs();
void testWasmJitFpuRemainderConversionLoops();
void testWasmJitFpuRemainderConversionFaults();
void testWasmJitFpuRemainderQuotientLimits();
void testWasmJitFpuRemainderExtendedSpecial();
void testWasmJitFpuRemainderSpecialLoops();
void testWasmJitFpuRemainderSpecialFaults();
void testWasmJitFpuRemainderExact();
void testWasmJitFpuRemainderExactInputs();
void testWasmJitFpuRemainderExactLoops();
void testWasmJitFpuRemainderExactFaults();
void testWasmJitFpuRemainderSmallQuotients();
void testWasmJitFpuRemainderPowerDivisors();
void testWasmJitFpuRemainderPowerLoops();
void testWasmJitFpuRemainderPowerFaults();
void testWasmJitFpuRemainderDyadic();
void testWasmJitFpuRemainderDyadicInputs();
void testWasmJitFpuRemainderDyadicLoops();
void testWasmJitFpuRemainderDyadicFaults();
void testWasmJitFpuScaleExtract();
void testWasmJitFpuExtractAll();
void testWasmJitFpuScaleRange();
void testWasmJitFpuScaleNonfinite();
void testWasmJitFpuScaleNonfiniteLoops();
void testWasmJitFpuScaleNonfiniteFaults();
void testWasmJitFpuScaleExtendedRounding();
void testWasmJitFpuScaleExtendedSpecial();
void testWasmJitFpuScaleExtendedLoops();
void testWasmJitFpuScaleExtendedFaults();
void testWasmJitFpuExtractScaleRangeLoops();
void testWasmJitFpuSpecialLoops();
void testWasmJitFpuSpecialFaults();
void testWasmJitFpuConvert();
void testWasmJitFpuConvertLoops();
void testWasmJitFpuConvertFaults();
void testWasmJitFpuEnvironment();
void testWasmJitFpuEnvironmentLoops();
void testWasmJitFpuEnvironmentFaults();
void testWasmJitFpuSaveRestore();
void testWasmJitFpuSaveConversion();
void testWasmJitFpuSaveRestoreLoops();
void testWasmJitFpuSaveRestoreFaults();
void testWasmJitFpuBoundaries();
void testWasmJitFpuCompare();
void testWasmJitFpuRegisters();
void testWasmJitFpuConditional();
void testWasmJitFpuDivRound();
void testWasmJitFpuDivRoundFaults();
void testWasmJitFpuFaultState();
void testWasmJitXmmCache();
void testWasmJitXmmFaultState();
void testWasmJitOomRetryAfterRelease();
void testFlagsAcrossIndirectJitBlockBoundary();
void testWasmJitIndirectCacheState();
void testJitIndirectTargetProfile();
void testJitIndirectTargetFlags();
void testJitOverlappingDirectJumpTarget();
void testDecodeBlockExecPageEnd();
void testJitBranchTargetBoundaries();
void testJitOpenGLCallStateAndInvalidation();
void testJitOpenGLCallBoundaries();
void testVulkanDirectStackABI();
void testArmJitEntryInvalidatedBeforeDispatch();
void testJitEntryCacheInvalidation();
void testJitDirectTargetInvalidation();
void testNativeJitConditionalSideExits();
void testJitDecodedChainBoundary();
void testNativeJitRunCountWraps();
void testNativeJitCooperativeScheduling();
void testJitDirectArithmeticFlags();
void testNativeKnownLazyFlagType();
void testNativeKnownLazyFlagFaults();
void testJitDirectIncDecFlags();
void testJitDirectNegFlags();
void testJitDirectAdcSbbFlags();
void testJitDirectShiftFlags();
void testJitDirectDoubleShiftFlags();
void testJitDirectBitTestCarry();
void testJitDirectRotateOneFlags();
bool testShouldRunRegister(bool fast, int reg);
bool testShouldRunRegisterPair(bool fast, int dst, int src);
bool testShouldRunMemoryBase(bool fast, int base);
bool testShouldRunMemoryBaseDisplacement(bool fast, int base, int displacementIndex);
bool testShouldRunMemorySib(bool fast, int base, int index, int shift);
bool testRunRegister(int reg);
bool testRunRegisterPair(int dst, int src);
bool testRunMemoryBase(int base);
bool testRunMemoryBaseDisplacement(int base, int displacementIndex);
bool testRunMemorySib(int base, int index, int shift);
void testFastModeSelectionHelpers();

#endif

void testNativeAdaptiveReturnFirstCsChange();
void testNativeJitPerformancePolicy();
void testNativeX64MemoryPolicies();
void testArmLinearReadAddress();
void testNativeX64CarryPolicies();
void testNativeX64AddressPolicies();
void testNativeX64FpuPolicies();

void testJitScalarSseRegions();
void testJitDivideFallbackRunsOnce();
void testJitFallbackEipUsesLiveCsBase();
void testNativePureFpuHelpers();
