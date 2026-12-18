// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <cstring>
#include <cstddef>
#include <deque>
#include <functional>
#include <memory>
#include <thread>
#include <type_traits>
#include <unordered_map>
#include <vector>

#include "common/common_types.h"
#include "video_core/split_write_tracker.h"

namespace Core {
class System;
}

namespace Tegra {
class MemoryManager;
}

namespace Tegra::Engines {
class EngineInterface;
}

namespace VideoCommon {

enum class DrainSite : u32 {
    Other,
    FetchDrain,
    Acquire,
    AcquireTrigger,
    AcquirePoll,
    SemaphoreFlush,
    FenceRelease,
    ListWriters,
    ListSync,
    ListFlush,
    MacroDmaRead,
    MacroDmaWrites,
    MacroDmaFlush,
    GpSyncFence,
    Map,
    FrontStart,
    FrontVerify,
    Count,
};

inline constexpr std::array<const char*, static_cast<size_t>(DrainSite::Count)> drain_site_names{
    "other",       "fetch drain",     "acquire",    "acquire trigger", "acquire poll",
    "semaphore flush", "fence release",
    "list writers", "list sync",      "list flush", "macro dma read",  "macro dma writes",
    "macro dma flush",
    "gp sync fence", "map",           "front start", "front verify",
};

class GpuSplit {
public:
    static GpuSplit& Get() {
        return instance;
    }

    [[nodiscard]] bool Active() const {
        return active;
    }
    [[nodiscard]] bool FrontMacros() const {
        return front_macros;
    }

    [[nodiscard]] static bool OnBackThread() {
        return on_back_thread;
    }
    static void MarkGpuThread() {
        on_gpu_thread = true;
    }
    [[nodiscard]] static bool OwnsScheduler() {
        return Get().BackRunning() ? on_back_thread : on_gpu_thread;
    }
    void SetIdleHook(void (*hook)(void*), void* argument) {
        idle_hook = hook;
        idle_argument = argument;
    }
    [[nodiscard]] bool BackRunning() const {
        return back_running.load(std::memory_order_acquire);
    }
    void RequestIdleHook();
    [[nodiscard]] bool FrontWaitsForBack() const {
        return wait_target.load(std::memory_order_relaxed) != ~u64{0} ||
               hook_requested.load(std::memory_order_relaxed) ||
               front_waiting.load(std::memory_order_relaxed);
    }

    void MaybeStart(Core::System& system);
    void Stop();

    using Effect = SplitWriteTracker::Effect;
    using WriteKind = SplitWriteTracker::WriteKind;
    static constexpr u64 FastDrawNeutral = u64{1} << 63;
    static bool WritePipeEnabled();
    void StateMethodRun(Tegra::Engines::EngineInterface* engine, u32 method, const u32* arguments,
                        u32 count, Effect effect);
    static bool AcquireKnownReleaseEnabled();
    static bool PayloadReleaseSynchronous(bool is_fence);
    static constexpr u64 AutoMethodKind = ~u64{0};
    static u64 FrontMethodKind(const Tegra::Engines::EngineInterface *engine, u32 method) {
        return static_cast<u64>(MethodKind(engine, method, false));
    }
    void Method(Tegra::Engines::EngineInterface *engine, u32 method, u32 argument, bool is_last,
                const GPUVAddr *segment, Effect effect = Effect::Unknown,
                u64 kind = AutoMethodKind) {
        SelectEngine(engine);
        const size_t words = segment != nullptr ? 2 : 1;
        u64* const entry = Reserve(words);
        entry[0] = (kind == AutoMethodKind
                        ? static_cast<u64>(MethodKind(engine, method, segment != nullptr))
                        : kind) |
                   (is_last ? IsLast : 0) | (segment != nullptr ? HasSegment : 0) |
                   (u64{method & 0xffff} << 8) | (u64{argument} << 32);
        if (segment != nullptr) {
            entry[1] = *segment;
        }
        Commit(words, effect);
    }
    void MultiMethod(Tegra::Engines::EngineInterface* engine, u32 method, const u32* words,
                     u32 amount, u32 methods_pending, const GPUVAddr* segment,
                     Effect effect = Effect::Unknown);
    void MacroWrite(Tegra::Engines::EngineInterface *engine, u32 method, u32 argument,
                    Effect effect = Effect::Unknown, u64 kind = AutoMethodKind) {
        SelectEngine(engine);
        u64* const entry = Reserve(1);
        entry[0] =
            (kind == AutoMethodKind ? static_cast<u64>(MethodKind(engine, method, false)) : kind) |
            IsLast | Direct | (u64{method & 0xffff} << 8) | (u64{argument} << 32);
        Commit(1, effect);
    }

    void MacroStateWrites(Tegra::Engines::EngineInterface *engine, const u32 *pairs, size_t count,
                          Effect effect, u64 method_kind = AutoMethodKind) {
        if (count == 0) {
            return;
        }
        SelectEngine(engine);
        u64* const entries = Reserve(count);
        const u64 kind = method_kind == AutoMethodKind
                             ? static_cast<u64>(MethodKind(engine, pairs[0], false))
                             : method_kind;
        for (size_t i = 0; i < count; ++i) {
            entries[i] = static_cast<u64>(kind) | IsLast | Direct |
                         (u64{pairs[i * 2] & 0xffff} << 8) | (u64{pairs[i * 2 + 1]} << 32);
        }
        Commit(count, effect);
    }

    bool RepeatableMethod(Tegra::Engines::EngineInterface *engine, u32 method, u32 argument,
                          bool is_last, bool direct, Effect effect, bool verify,
                          bool instance_pairs = false) {
        const u64 word = static_cast<u64>(Kind::Method) |
                         (direct ? IsLast | Direct : (is_last ? IsLast : 0)) |
                         (u64{method & 0xffff} << 8) | (u64{argument} << 32);
        const bool pair = instance_pairs && !verify && method == 0x586 &&
                          repeat_end + 1 == write_position && repeat_end != 0 &&
                          engine == front_engine && published_local < repeat_end &&
                          IsInstanceCountWord(ring[(write_position - 1) & RingMask]);
        const u64 position = write_position - (pair ? 2 : 1);
        const bool repeat = (repeat_end == write_position || pair) && engine == front_engine &&
                            published_local < write_position &&
                            (ring[position & RingMask] & ~(Repeatable | RepeatMask)) == word &&
                            (ring[position & RingMask] & RepeatMask) != RepeatMask;
        if (repeat && !verify) {
            ring[position & RingMask] += RepeatOne;
            instance_pair_end = pair ? write_position : ~u64{0};
            writes.Entry(effect, write_position);
            if (eager_publish && ++eager_repeats >= EagerWords) {
                eager_repeats = 0;
                if (back_idle.load(std::memory_order_relaxed)) {
                    Publish();
                }
            }
            return true;
        }
        SelectEngine(engine);
        u64* const entry = Reserve(1);
        const bool flagged = repeat && write_position == repeat_end;
        entry[0] = word | (flagged ? Repeatable : 0);
        Commit(1, effect);
        repeat_end = write_position;
        return flagged;
    }

    bool RepeatInstanceCount(Tegra::Engines::EngineInterface *engine, u32 argument, bool is_last,
                             bool direct, Effect effect) {
        if (instance_pair_end != write_position || engine != front_engine ||
            published_local >= write_position) {
            return false;
        }
        instance_pair_end = ~u64{0};
        const u64 previous = ring[(write_position - 1) & RingMask];
        const u64 word = (direct ? IsLast | Direct : (is_last ? IsLast : 0)) | (u64{0x5f8} << 8) |
                         (u64{argument} << 32);
        if (!IsInstanceCountWord(previous) || (previous & ~u64{0xf}) != word) {
            return false;
        }
        writes.Entry(effect, write_position);
        return true;
    }

    template <typename Func>
    void Defer(const Func& func, Effect effect = Effect::Unknown, u64 flags = 0) {
        static_assert(std::is_trivially_copyable_v<Func> && alignof(Func) <= alignof(u64));
        constexpr size_t payload = (sizeof(Func) + sizeof(u64) - 1) / sizeof(u64);
        u64* const entry = Reserve(2 + payload);
        entry[0] = static_cast<u64>(Kind::Call) | flags | (u64{payload} << 8);
        entry[1] = reinterpret_cast<u64>(&CallThunk<Func>);
        std::memcpy(entry + 2, &func, sizeof(Func));
        Commit(2 + payload, effect);
    }
    void DeferFunction(std::function<void()>&& func, bool touches_mappings = false);

    template <typename Func>
    void Run(const Func& func, DrainSite site = DrainSite::Other, u64 flags = 0) {
        if (on_back_thread || !active) {
            func();
            return;
        }
        Defer(func, Effect::Unknown, flags);
        WaitForPending(site);
    }

    static inline bool check_owner{};
    static void CheckOwner(const char* where);

    void Publish();
    void Drain(DrainSite site = DrainSite::Other);
    void WaitForPending(DrainSite site = DrainSite::Other);

    void NoteWriter() {
        last_writer_position = write_position;
        if (eager_publish) {
            Publish();
        }
    }
    bool WaitForWriters();
    void NoteSync() {
        last_sync_position = write_position;
    }
    bool WaitForSync();
    bool NoteWrite(const Tegra::MemoryManager& memory, GPUVAddr address, u64 size,
                   WriteKind kind = WriteKind::Other);
    void NoteRelease(const Tegra::MemoryManager& memory, GPUVAddr address, u64 size, u32 value,
                     bool synchronous);
    void NoteConstBufferWrite(const Tegra::MemoryManager& memory, GPUVAddr address,
                              const u32* words, u32 count, u32 stored);
    [[nodiscard]] bool ConstBufferWordsKept(u64 consumed_position) const {
        return cb_words_lost <= consumed_position;
    }
    void OverlayConstBufferWords(u64 consumed_position, u64 begin, u64 size, u8* out) const;
    void DrawEpoch(u64 epoch) {
        writes.DrawEpoch(epoch);
    }
    void NoteDeviceRange(u64 begin, u64 size) {
        if (size != 0) {
            writes.Write(begin, begin + size, write_position, WriteKind::Other);
        }
    }
    u64 SettleWrites();
    u64 RetireWrites();
    void NoteAsyncWrite(u64 begin, u64 size) {
        for (u64 slot = begin >> 4; slot <= (begin + size - 1) >> 4; ++slot) {
            async_writes[AsyncWriteBucket(slot)] = write_position;
        }
        any_async_write = true;
    }
    [[nodiscard]] u64 HasAsyncWrite(u64 begin, u64 size) const {
        u64 newest = 0;
        if (!any_async_write) {
            return newest;
        }
        for (u64 slot = begin >> 4; slot <= (begin + size - 1) >> 4; ++slot) {
            newest = (std::max)(newest, async_writes[AsyncWriteBucket(slot)]);
        }
        return newest;
    }
    [[nodiscard]] u64 WritePosition() const {
        return write_position;
    }
    [[nodiscard]] u64 ConsumedNow() const {
        return consumed.load(std::memory_order_acquire);
    }
    [[nodiscard]] bool MappingsSettled(u64 consumed_position) const {
        return last_function_position <= consumed_position;
    }
    [[nodiscard]] u64 ReadTarget(u64 begin, u64 end) const {
        return writes.ReadTarget(begin, end);
    }
    [[nodiscard]] const SplitWriteTracker& Writes() const {
        return writes;
    }
    bool WaitUntil(u64 position, DrainSite site) {
        return WaitFor((std::min)(position, write_position), site);
    }

private:
    friend struct GpuSplitTestAccess;

    enum class Kind : u64 {
        Wrap,
        Engine,
        Method,
        Multi,
        Call,
        StateMethod,
        MaxwellMethod,
        StateBlock,
    };
    static Kind MethodKind(const Tegra::Engines::EngineInterface* engine, u32 method,
                           bool has_segment);
    static constexpr u64 IsLast = 1 << 4;
    static constexpr u64 HasSegment = 1 << 5;
    static constexpr u64 Direct = 1 << 6;
    static constexpr u64 Repeatable = 1 << 7;
    static constexpr u64 RepeatOne = u64{1} << 24;
    static constexpr u64 RepeatMask = u64{0xff} << 24;
    static_assert(((u64{0xf} | IsLast | HasSegment | Direct) & Repeatable) == 0 &&
                  ((u64{0xffff} << 8) & RepeatMask) == 0);

    static constexpr size_t RingWords = size_t{1} << 20;
    static constexpr size_t RingMask = RingWords - 1;
    static constexpr u32 MaxMultiWords = 8192;
    static constexpr size_t PublishEvery = 256;

    template <typename Func>
    static void CallThunk(const u64* payload) {
        (*reinterpret_cast<const Func*>(payload))();
    }

    u64* Reserve(size_t words) {
        const size_t index = write_position & RingMask;
        if (index + words <= RingWords && write_position + words - consumed_cache <= RingWords)
            [[likely]] {
            return &ring[index];
        }
        return ReserveSlow(words);
    }
    u64* ReserveSlow(size_t words);
    void Commit(size_t words, Effect effect) {
        write_position += words;
        writes.Entry(effect, write_position);
        const u64 pending = write_position - published_local;
        if (pending >= publish_every ||
            (eager_publish && pending >= EagerWords &&
             back_idle.load(std::memory_order_relaxed))) {
            Publish();
        }
    }
    static bool IsInstanceCountWord(u64 word) {
        const auto kind = static_cast<Kind>(word & 0xf);
        return (kind == Kind::Method || kind == Kind::MaxwellMethod) &&
               ((word >> 8) & 0xffff) == 0x5f8 &&
               (word & (HasSegment | Repeatable | RepeatMask)) == 0;
    }
    static void CheckLayout();
    void WaitForSpace(size_t words);
    void SelectEngine(Tegra::Engines::EngineInterface* engine) {
        if (engine != front_engine) [[unlikely]] {
            SwitchEngine(engine);
        }
    }
    void SwitchEngine(Tegra::Engines::EngineInterface* engine);
    bool WaitFor(u64 target, DrainSite site);

    void Backoff(u32 spins, u64 target);
    void SleepForBack(u64 target, bool wait_for_idle = false);
    void RunIdleHook();
    void NotifyBack();
    void NotifyFront() {
        if (front_waiting.load(std::memory_order_seq_cst)) {
            front_wake.fetch_add(1, std::memory_order_seq_cst);
            front_wake.notify_one();
        }
    }

    void BackLoop(std::stop_token stop_token);
    size_t Execute(const u64* entry, size_t words);
    size_t ExecuteImpl(const u64* entry, size_t words);
    void ExecuteRepeated(u64 head);
    void VerifyRepeat(u64 head);

    Core::System* system{};
    bool active{};
    bool eager_publish{};
    static constexpr u64 EagerWords = 16;
    bool verify_repeats{};
    bool front_macros{};
    std::unique_ptr<u64[]> ring;

    alignas(128) u64 write_position{};
    u32 eager_repeats{};
    u64 last_writer_position{};
    u64 last_sync_position{};
    u64 last_function_position{};
    SplitWriteTracker writes;
    struct ConstBufferWord {
        u64 device;
        u64 position;
        u32 value;
    };
    static constexpr size_t MaxConstBufferWords = 4096;
    std::deque<ConstBufferWord> cb_words;
    u64 cb_words_lost{};
    const Tegra::MemoryManager* note_memory{};
    GPUVAddr note_page{~GPUVAddr{0}};
    u64 note_device{};
    u64 note_function{};
    u64 published_local{};
    u64 consumed_cache{};
    u64 repeat_end{~u64{0}};
    u64 instance_pair_end{~u64{0}};
    size_t publish_every{PublishEvery};
    Tegra::Engines::EngineInterface* front_engine{};

    alignas(128) Tegra::Engines::EngineInterface *back_engine{};
    u64 verify_previous{};
    u64 verify_mergeable{};
    u64 verify_mismatches{};
    u64 verify_report_ns{};

    [[nodiscard]] bool BackQuiet() const {
        return back_quiet.load(std::memory_order_acquire) ||
               !back_running.load(std::memory_order_acquire);
    }

    static GpuSplit instance;
    static inline thread_local bool on_back_thread{};
    static inline thread_local bool on_gpu_thread{};
    alignas(128) void (*idle_hook)(void *){};
    void* idle_argument{};
    alignas(128) std::atomic<bool> hook_requested{};
    alignas(128) std::atomic<bool> back_running{};
    std::atomic<bool> back_quiet{true};

    alignas(128) std::atomic<u64> published{};
    alignas(128) std::atomic<u64> consumed{};
    static constexpr size_t AsyncWriteBuckets = size_t{1} << 16;
    [[nodiscard]] static size_t AsyncWriteBucket(u64 slot) {
        return static_cast<size_t>((slot ^ (slot >> 16) ^ (slot >> 32)) & (AsyncWriteBuckets - 1));
    }
    alignas(128) std::vector<u64> async_writes = std::vector<u64>(AsyncWriteBuckets);
    bool any_async_write{};
    alignas(128) std::atomic<u64> wait_target{~u64{0}};
    alignas(128) std::atomic<bool> back_waiting{};
    std::atomic<bool> back_idle{};
    std::atomic<u32> wake{};
    alignas(128) std::atomic<bool> front_waiting{};
    std::atomic<u32> front_wake{};
    std::jthread back_thread;
};

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Winvalid-offsetof"
#endif
inline void GpuSplit::CheckLayout() {
    static_assert(offsetof(GpuSplit, write_position) % 128 == 0);
    static_assert(offsetof(GpuSplit, write_position) >= offsetof(GpuSplit, ring) + sizeof(ring));
    static_assert(offsetof(GpuSplit, back_engine) % 128 == 0);
    static_assert(offsetof(GpuSplit, front_engine) / 128 < offsetof(GpuSplit, back_engine) / 128);
    static_assert(offsetof(GpuSplit, idle_hook) / 128 > offsetof(GpuSplit, verify_report_ns) / 128);
    static_assert(offsetof(GpuSplit, hook_requested) / 128 >
                  offsetof(GpuSplit, idle_argument) / 128);
    static_assert(offsetof(GpuSplit, back_running) / 128 >
                  offsetof(GpuSplit, hook_requested) / 128);
    static_assert(offsetof(GpuSplit, published) % 128 == 0);
    static_assert(offsetof(GpuSplit, consumed) >= offsetof(GpuSplit, published) + 128);
    static_assert(offsetof(GpuSplit, async_writes) >= offsetof(GpuSplit, consumed) + 128);
    static_assert(offsetof(GpuSplit, wait_target) % 128 == 0);
    static_assert(offsetof(GpuSplit, back_waiting) >= offsetof(GpuSplit, wait_target) + 128);
    static_assert(offsetof(GpuSplit, front_waiting) >= offsetof(GpuSplit, back_waiting) + 128);
}

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic pop
#endif

}
