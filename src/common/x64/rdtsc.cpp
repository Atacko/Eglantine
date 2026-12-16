// SPDX-FileCopyrightText: Copyright 2023 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include <atomic>
#include <chrono>
#include <thread>

#if defined(_WIN32)
#include <windows.h>
#elif defined(__linux__)
#include <linux/perf_event.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <unistd.h>
#endif
#if !defined(_WIN32)
#include <time.h>
#endif

#include "common/uint128.h"
#include "common/x64/rdtsc.h"

namespace Common::X64 {

namespace {

constexpr u64 NsPerSecond = 1'000'000'000;

u64 RawNanoseconds() {
#if defined(_WIN32)
    static const u64 frequency = [] {
        LARGE_INTEGER value{};
        QueryPerformanceFrequency(&value);
        return static_cast<u64>(value.QuadPart);
    }();
    LARGE_INTEGER counter{};
    QueryPerformanceCounter(&counter);
    return MultiplyAndDivide64(static_cast<u64>(counter.QuadPart), NsPerSecond, frequency);
#elif defined(__APPLE__)
    return clock_gettime_nsec_np(CLOCK_MONOTONIC_RAW);
#else
#if defined(CLOCK_MONOTONIC_RAW)
    constexpr clockid_t clock = CLOCK_MONOTONIC_RAW;
#else
    constexpr clockid_t clock = CLOCK_MONOTONIC;
#endif
    timespec ts{};
    clock_gettime(clock, &ts);
    return static_cast<u64>(ts.tv_sec) * NsPerSecond + static_cast<u64>(ts.tv_nsec);
#endif
}

struct ClockSample {
    u64 tsc;
    u64 ns;
};

ClockSample PairedSample() {
    ClockSample best{};
    u64 best_width = ~u64{0};
    for (int i = 0; i < 16; ++i) {
        const u64 before = FencedRDTSC();
        const u64 ns = RawNanoseconds();
        const u64 after = FencedRDTSC();
        if (after - before < best_width) {
            best_width = after - before;
            best = {before + best_width / 2, ns};
        }
    }
    return best;
}

u64 CalibrateRDTSCFrequency(std::chrono::milliseconds window) {
    const ClockSample start = PairedSample();
    std::this_thread::sleep_for(window);
    const ClockSample end = PairedSample();
    if (end.ns <= start.ns || end.tsc <= start.tsc) {
        return 0;
    }
    return MultiplyAndDivide64(end.tsc - start.tsc, NsPerSecond, end.ns - start.ns);
}

u64 KernelRDTSCFrequency() {
#if defined(__linux__)
    perf_event_attr attr{};
    attr.type = PERF_TYPE_SOFTWARE;
    attr.size = sizeof(attr);
    attr.config = PERF_COUNT_SW_DUMMY;
    attr.disabled = 1;
    attr.exclude_kernel = 1;
    attr.exclude_hv = 1;
    const int fd = static_cast<int>(
        syscall(SYS_perf_event_open, &attr, 0, -1, -1, PERF_FLAG_FD_CLOEXEC));
    if (fd < 0) {
        return 0;
    }
    u64 frequency = 0;
    const long page_size = sysconf(_SC_PAGESIZE);
    void* const mapping = mmap(nullptr, page_size, PROT_READ, MAP_SHARED, fd, 0);
    if (mapping != MAP_FAILED) {
        const auto* page = static_cast<const volatile perf_event_mmap_page*>(mapping);
        u32 sequence;
        bool has_time;
        u32 mult;
        u16 shift;
        do {
            sequence = page->lock;
            std::atomic_signal_fence(std::memory_order_seq_cst);
            has_time = page->cap_user_time;
            mult = page->time_mult;
            shift = page->time_shift;
            std::atomic_signal_fence(std::memory_order_seq_cst);
        } while (page->lock != sequence);
        if (has_time && mult != 0 && shift < 64) {
            frequency = MultiplyAndDivide64(NsPerSecond, u64{1} << shift, mult);
        }
        munmap(mapping, page_size);
    }
    close(fd);
    return frequency;
#elif defined(_WIN32)
    using NtQuerySystemInformationFn = LONG(WINAPI*)(ULONG, PVOID, ULONG, PULONG);
    constexpr ULONG SystemHypervisorSharedPageInformation = 0xc5;
    const HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    if (!ntdll) {
        return 0;
    }
    const auto query = reinterpret_cast<NtQuerySystemInformationFn>(
        reinterpret_cast<void*>(GetProcAddress(ntdll, "NtQuerySystemInformation")));
    if (!query) {
        return 0;
    }
    const volatile u64* page = nullptr;
    ULONG size = 0;
    if (query(SystemHypervisorSharedPageInformation, &page, sizeof(page), &size) < 0 ||
        size != sizeof(page) || !page) {
        return 0;
    }
    const u32 sequence = static_cast<u32>(page[0]);
    const u64 scale = page[1];
    if (sequence == 0 || scale <= 10'000'000) {
        return 0;
    }
    const u64 frequency = GetFixedPoint64Factor(10'000'000, scale);
    const u64 measured = CalibrateRDTSCFrequency(std::chrono::milliseconds{2});
    const u64 difference = frequency > measured ? frequency - measured : measured - frequency;
    return measured != 0 && difference <= measured / 1000 ? frequency : 0;
#else
    return 0;
#endif
}

} // namespace

u64 EstimateRDTSCFrequency() {
    if (const u64 frequency = KernelRDTSCFrequency(); frequency != 0) {
        return frequency;
    }
    return CalibrateRDTSCFrequency(std::chrono::milliseconds{10});
}

} // namespace Common::X64
