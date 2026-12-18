// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#include <algorithm>
#include <array>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <mutex>
#include <stop_token>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <fmt/format.h>

#ifdef _WIN32
#include <windows.h>
#include <psapi.h>
#else
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

#include "common/cityhash.h"
#include "common/logging.h"
#include "core/arm/arm_interface.h"
#include "core/core.h"
#include "core/core_timing.h"
#include "core/debugger/det_log.h"
#include "core/det_mode.h"
#include "core/hle/kernel/k_light_lock.h"
#include "core/hle/kernel/k_memory_block.h"
#include "core/hle/kernel/k_process.h"
#include "core/hle/kernel/k_thread.h"
#include "core/hle/kernel/k_scheduler.h"
#include "core/hle/kernel/kernel.h"
#include "core/memory.h"

namespace Core::Det {

extern const bool g_slices_requested = std::getenv("EDEN_NX2_DET_TRACE_SLICES") != nullptr &&
                                       std::getenv("EDEN_NX2_DET_TRACE") != nullptr;
extern const bool g_enabled = std::getenv("EDEN_NX2_DET_LOG") != nullptr ||
                              std::getenv("EDEN_NX2_DET_TRACE") != nullptr;

std::atomic<u64> g_exclusive_fails{0};
std::atomic<u64> g_exclusive_fail_addr{0};

namespace {

constexpr u64 PageSize = 0x1000;
constexpr u64 ChunkShift = 16;
constexpr size_t IpcWords = 16;

enum class MemMode { None, Sampled, Full };

u64 Mix(u64 hash, u64 value) {
    return Common::Hash128to64({hash, value});
}

template <typename T>
u64 HashBytes(const T& value, u64 seed) {
    return Common::CityHash64WithSeed(reinterpret_cast<const char*>(&value), sizeof(T), seed);
}

struct PendingIpc {
    u64 thread_id;
    std::string service;
    u32 command;
    u32 type;
    u32 result;
    std::array<u32, IpcWords> request;
    std::array<u32, IpcWords> response;
    u64 buffers;
    std::string note;
};

thread_local std::string t_ipc_note;

struct MemHashes {
    u64 map = 0;
    u64 data = 0;
    u64 heap = 0;
    u64 gpu = 0;
    u64 bytes = 0;
};

std::FILE* OpenPrivate(const char* path) {
#ifdef _WIN32
    return std::fopen(path, "w");
#else
    const int fd = ::open(path, O_WRONLY | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0600);
    if (fd < 0) {
        return nullptr;
    }
    if (::fchmod(fd, 0600) != 0 || ::ftruncate(fd, 0) != 0) {
        ::close(fd);
        return nullptr;
    }
    std::FILE* file = ::fdopen(fd, "w");
    if (file == nullptr) {
        ::close(fd);
    }
    return file;
#endif
}

struct State {
    std::mutex mutex;
    std::FILE* log = nullptr;
    std::FILE* trace = nullptr;
    MemMode mem_mode = MemMode::Sampled;
    u64 slices = 256;
    u64 trace_first = 0;
    u64 trace_last = ~u64{};
    u64 trace_max = 5'000'000;
    std::atomic<u64> trace_records{0};
    bool trace_host = false;
    s64 slice_from = -1;
    s64 slice_to = -1;
    std::chrono::steady_clock::time_point last_flush{};
    u64 svc_hash = 0;
    u64 ipc_hash = 0;
    u64 svc_count = 0;
    u64 ipc_count = 0;
    u64 ipc_dropped = 0;
    std::vector<PendingIpc> pending;
    bool header_written = false;

    State() {
        if (const char* path = std::getenv("EDEN_NX2_DET_LOG")) {
            log = OpenPrivate(path);
            if (log == nullptr) {
                LOG_ERROR(Core, "EDEN_NX2_DET_LOG: cannot open {}", path);
            }
        }
        if (const char* path = std::getenv("EDEN_NX2_DET_TRACE")) {
            trace = OpenPrivate(path);
            if (trace == nullptr) {
                LOG_ERROR(Core, "EDEN_NX2_DET_TRACE: cannot open {}", path);
            } else {
                std::setvbuf(trace, nullptr, _IOFBF, 1 << 20);
                const char* host = std::getenv("EDEN_NX2_DET_TRACE_HOST");
                trace_host = host != nullptr && *host != '\0' && std::strcmp(host, "0") != 0;
            }
        }
        if (const char* text = std::getenv("EDEN_NX2_DET_LOG_MEM")) {
            const std::string_view mode{text};
            if (mode == "none") {
                mem_mode = MemMode::None;
            } else if (mode == "full") {
                mem_mode = MemMode::Full;
            } else if (mode.starts_with("sampled")) {
                if (mode.size() > 8 && mode[7] == ':') {
                    slices = std::clamp<u64>(std::strtoull(text + 8, nullptr, 10), 1, 1 << 16);
                }
            } else {
                LOG_WARNING(Core, "EDEN_NX2_DET_LOG_MEM={} unknown, using sampled", text);
            }
        }
        if (const char* text = std::getenv("EDEN_NX2_DET_TRACE_RANGE")) {
            char* end = nullptr;
            trace_first = std::strtoull(text, &end, 10);
            trace_last = end != nullptr && *end == '-' ? std::strtoull(end + 1, nullptr, 10)
                                                       : trace_first;
        }
        if (const char* text = std::getenv("EDEN_NX2_DET_TRACE_SLICES")) {
            char* end = nullptr;
            slice_from = std::strtoll(text, &end, 10);
            slice_to = end != nullptr && *end == '-' ? std::strtoll(end + 1, nullptr, 10)
                                                     : slice_from;
        }
        if (const char* text = std::getenv("EDEN_NX2_DET_TRACE_MAX")) {
            trace_max = std::strtoull(text, nullptr, 10);
        }
        if (trace != nullptr) {
            flusher = std::jthread([this](std::stop_token stop) {
                std::mutex wait_mutex;
                std::condition_variable_any wait_cv;
                while (!stop.stop_requested()) {
                    {
                        std::unique_lock wait_lk{wait_mutex};
                        wait_cv.wait_for(wait_lk, stop, std::chrono::milliseconds{500},
                                         [] { return false; });
                    }
                    std::scoped_lock lk{mutex};
                    std::fflush(trace);
                }
            });
        }
    }

    void WriteTraceHeader(bool deterministic) {
        std::fputs(fmt::format("# eglantine det-trace v1 deterministic={}{}\n",
                               deterministic ? 1 : 0, trace_host ? " host=1" : "")
                       .c_str(),
                   trace);
    }

    std::jthread flusher;
    u64 runs = 0;
};

State& GetState() {
    static State state;
    return state;
}

bool IsApplicationThread(Core::System& system, const Kernel::KThread& thread) {
    const auto* process = system.ApplicationProcess();
    return process != nullptr && thread.GetOwnerProcess() == process;
}

void MaybeFlushTrace(State& state) {
    const auto now = std::chrono::steady_clock::now();
    if ((state.trace_records.load(std::memory_order_relaxed) & 4095) == 0 || now - state.last_flush >= std::chrono::seconds{1}) {
        state.last_flush = now;
        std::fflush(state.trace);
    }
}

bool TraceActive(const State& state, u64 present) {
    return state.trace != nullptr && present >= state.trace_first && present <= state.trace_last &&
           state.trace_records.load(std::memory_order_relaxed) < state.trace_max;
}

template <typename Words>
void AppendWords(fmt::memory_buffer& out, const Words& words) {
    for (size_t i = 0; i < words.size(); ++i) {
        fmt::format_to(std::back_inserter(out), "{}{:x}", i == 0 ? "" : ",", words[i]);
    }
}

void EmitIpc(State& state, const PendingIpc& ipc, u64 present, u64 tick, s64 ns, u64 rem) {
    u64 hash = Common::CityHash64(ipc.service.data(), ipc.service.size());
    hash = Mix(hash, (u64{ipc.command} << 32) | ipc.type);
    hash = Mix(hash, ipc.result);
    hash = HashBytes(ipc.request, hash);
    hash = HashBytes(ipc.response, hash);
    if (ipc.buffers != 0) {
        hash = Mix(hash, ipc.buffers);
    }
    state.ipc_hash = Mix(state.ipc_hash, hash);
    ++state.ipc_count;
    if (TraceActive(state, present)) {
        fmt::memory_buffer line;
        fmt::format_to(std::back_inserter(line),
                       "p={} tick={} ns={} rem={} ipc={}:{} type={} t={} res={:x} req=", present,
                       tick, ns, rem, ipc.service, ipc.command, ipc.type, ipc.thread_id,
                       ipc.result);
        AppendWords(line, ipc.request);
        fmt::format_to(std::back_inserter(line), " rsp=");
        AppendWords(line, ipc.response);
        if (ipc.buffers != 0) {
            fmt::format_to(std::back_inserter(line), " buf={:016x}", ipc.buffers);
        }
        if (!ipc.note.empty()) {
            fmt::format_to(std::back_inserter(line), " note={}", ipc.note);
        }
        line.push_back('\n');
        std::fwrite(line.data(), 1, line.size(), state.trace);
        ++state.trace_records;
        MaybeFlushTrace(state);
    }
}

u64 HashThreads(Kernel::KernelCore& kernel, Kernel::KProcess& process, u32& count) {
    const Kernel::KThread* current = Kernel::GetCurrentThreadPointer(kernel);
    Kernel::KScopedLightLock lk{process.GetListLock()};
    std::vector<std::pair<u64, const Kernel::KThread*>> threads;
    for (const auto& thread : process.GetThreadList()) {
        threads.emplace_back(thread.GetThreadId(), &thread);
    }
    std::sort(threads.begin(), threads.end(),
              [](const auto& a, const auto& b) { return a.first < b.first; });
    u64 hash = 0;
    for (const auto& [id, thread] : threads) {
        Kernel::Svc::ThreadContext context = thread->GetContext();
        if (thread == current) {
            context = {};
            process.GetArmInterface(kernel.CurrentPhysicalCoreIndex())->GetContext(context);
        }
        hash = Mix(hash, id);
        hash = Mix(hash, (u64{static_cast<u16>(thread->GetState())} << 32) |
                             static_cast<u32>(thread->GetPriority()));
        hash = HashBytes(context, hash);
    }
    count = static_cast<u32>(threads.size());
    return hash;
}

bool Resident(const u8* pointer) {
#ifdef _WIN32
    PSAPI_WORKING_SET_EX_INFORMATION info{};
    info.VirtualAddress = const_cast<u8*>(pointer);
    if (!K32QueryWorkingSetEx(GetCurrentProcess(), &info, sizeof(info))) {
        return true;
    }
    return info.VirtualAttributes.Valid != 0;
#else
    (void)pointer;
    return true;
#endif
}

u64 HashPages(Core::Memory::Memory& memory, u64 begin, u64 end, u64 hash, u64& bytes,
              bool skip_paged_out) {
    for (u64 page = begin; page < end; page += PageSize) {
        const u8* pointer = memory.GetPointerSilent(page);
        if (pointer == nullptr) {
            hash = Mix(hash, page ^ 0xdead'0000'0000'0000ULL);
            continue;
        }
        if (skip_paged_out && !Resident(pointer)) {
            hash = Mix(hash, page ^ 0x2e70'0000'0000'0000ULL);
            continue;
        }
        hash = Common::CityHash64WithSeeds(reinterpret_cast<const char*>(pointer), PageSize,
                                           hash, page);
        bytes += PageSize;
    }
    return hash;
}

u64 HashRange(Core::Memory::Memory& memory, u64 begin, u64 end, bool sampled, u64 slices,
              u64 phase, u64 hash, u64& bytes) {
    if (!sampled || slices <= 1) {
        return HashPages(memory, begin, end, hash, bytes, sampled);
    }
    if (end <= begin) {
        return hash;
    }
    const u64 chunk_size = u64{1} << ChunkShift;
    const u64 last = (end - 1) >> ChunkShift;
    u64 chunk = begin >> ChunkShift;
    const u64 offset = (phase + slices - chunk % slices) % slices;
    if (offset > last - chunk) {
        return hash;
    }
    for (chunk += offset;; chunk += slices) {
        const u64 from = std::max(begin, chunk << ChunkShift);
        const u64 to = std::min(end, (chunk << ChunkShift) + chunk_size);
        hash = HashPages(memory, from, to, hash, bytes, true);
        if (slices > last - chunk) {
            break;
        }
    }
    return hash;
}

MemHashes HashMemory(Kernel::KProcess& process, MemMode mode, u64 slices, u64 present) {
    using Kernel::Svc::MemoryAttribute;
    using Kernel::Svc::MemoryPermission;
    using Kernel::Svc::MemoryState;
    MemHashes out;
    auto& page_table = process.GetPageTable();
    auto& memory = process.GetMemory();
    const bool sampled = mode == MemMode::Sampled;
    const u64 phase = present % slices;
    u64 address = 0;
    while (true) {
        Kernel::KMemoryInfo info{};
        Kernel::Svc::PageInfo page_info{};
        if (page_table.QueryInfo(&info, &page_info, address).IsError()) {
            break;
        }
        const auto block = info.GetSvcMemoryInfo();
        const u64 begin = block.base_address;
        const u64 end = block.base_address + block.size;
        if (block.state != MemoryState::Free && block.state != MemoryState::Inaccessible) {
            out.map = Mix(out.map, begin);
            out.map = Mix(out.map, block.size);
            out.map = Mix(out.map, (u64{static_cast<u32>(block.state)} << 32) |
                                       static_cast<u32>(block.permission));
            out.map = Mix(out.map, static_cast<u32>(block.attribute));
        }
        bool hashed = True(block.permission & MemoryPermission::Read);
        switch (block.state) {
        case MemoryState::Free:
        case MemoryState::Io:
        case MemoryState::Static:
        case MemoryState::Code:
        case MemoryState::AliasCode:
        case MemoryState::Inaccessible:
        case MemoryState::Kernel:
            hashed = false;
            break;
        default:
            break;
        }
        if (hashed) {
            if (block.state == MemoryState::CodeData || block.state == MemoryState::AliasCodeData) {
                out.data = HashPages(memory, begin, end, out.data, out.bytes, sampled);
            } else if (True(block.attribute &
                            (MemoryAttribute::DeviceShared | MemoryAttribute::GpuAccessible))) {
                out.gpu = HashRange(memory, begin, end, sampled, slices, phase, out.gpu, out.bytes);
            } else {
                out.heap =
                    HashRange(memory, begin, end, sampled, slices, phase, out.heap, out.bytes);
            }
        }
        if (end <= address) {
            break;
        }
        address = end;
    }
    return out;
}

void DumpChunks(Kernel::KProcess& process, u64 present) {
    static const char* const spec = std::getenv("EDEN_NX2_DET_MEM_DUMP");
    if (spec == nullptr) {
        return;
    }
    char* path = nullptr;
    const u64 want = std::strtoull(spec, &path, 10);
    if (want != present || path == nullptr || *path != ':') {
        return;
    }
    std::FILE* file = std::fopen(path + 1, "w");
    if (file == nullptr) {
        LOG_ERROR(Core, "EDEN_NX2_DET_MEM_DUMP: cannot open {}", path + 1);
        return;
    }
    using Kernel::Svc::MemoryPermission;
    using Kernel::Svc::MemoryState;
    auto& page_table = process.GetPageTable();
    auto& memory = process.GetMemory();
    const u64 chunk_size = u64{1} << ChunkShift;
    u64 address = 0;
    while (true) {
        Kernel::KMemoryInfo info{};
        Kernel::Svc::PageInfo page_info{};
        if (page_table.QueryInfo(&info, &page_info, address).IsError()) {
            break;
        }
        const auto block = info.GetSvcMemoryInfo();
        const u64 begin = block.base_address;
        const u64 end = block.base_address + block.size;
        bool hashed = True(block.permission & MemoryPermission::Read);
        switch (block.state) {
        case MemoryState::Free:
        case MemoryState::Io:
        case MemoryState::Static:
        case MemoryState::Code:
        case MemoryState::AliasCode:
        case MemoryState::Inaccessible:
        case MemoryState::Kernel:
            hashed = false;
            break;
        default:
            break;
        }
        if (hashed) {
            for (u64 from = begin; from < end;) {
                const u64 to = std::min(end, (from & ~(chunk_size - 1)) + chunk_size);
                u64 bytes = 0;
                const u64 hash = HashPages(memory, from, to, 0, bytes, false);
                std::fputs(fmt::format("{:x} {:x} {:x} {:016x}\n", from,
                                       static_cast<u32>(block.state),
                                       static_cast<u32>(block.attribute), hash)
                               .c_str(),
                           file);
                from = to;
            }
        }
        if (end <= address) {
            break;
        }
        address = end;
    }
    std::fclose(file);
    LOG_INFO(Core, "EDEN_NX2_DET_MEM_DUMP: present {} chunks written to {}", present, path + 1);
}

}

void OnSvc(Core::System& system, const Kernel::KThread& thread, u32 imm,
           std::span<const u64, 8> in, std::span<const u64, 8> out) {
    if (!IsApplicationThread(system, thread)) {
        return;
    }
    State& state = GetState();
    const u64 thread_id = thread.GetThreadId();
    const u64 present = Core::g_nx2_present_count.load(std::memory_order_relaxed);
    const u64 tick = system.CoreTiming().GetClockTicks();
    const s64 ns = system.CoreTiming().GetGlobalTimeNs().count();
    const u64 rem = system.CoreTiming().CycleRemainder();
    std::scoped_lock lk{state.mutex};
    for (auto it = state.pending.begin(); it != state.pending.end();) {
        if (it->thread_id == thread_id) {
            EmitIpc(state, *it, present, tick, ns, rem);
            it = state.pending.erase(it);
        } else {
            ++it;
        }
    }
    u64 hash = Mix(u64{imm}, thread_id);
    for (size_t i = 0; i < 8; ++i) {
        hash = Mix(hash, in[i]);
    }
    for (size_t i = 0; i < 8; ++i) {
        hash = Mix(hash, out[i]);
    }
    state.svc_hash = Mix(state.svc_hash, hash);
    ++state.svc_count;
    if (TraceActive(state, present)) {
        fmt::memory_buffer line;
        fmt::format_to(std::back_inserter(line), "p={} tick={} ns={} rem={} svc={:x} t={} in=",
                       present, tick, ns, rem, imm, thread_id);
        AppendWords(line, in);
        fmt::format_to(std::back_inserter(line), " out=");
        AppendWords(line, out);
        line.push_back('\n');
        std::fwrite(line.data(), 1, line.size(), state.trace);
        ++state.trace_records;
        MaybeFlushTrace(state);
    }
}

void OnIpc(Core::System& system, const Kernel::KThread& requester, std::string_view service,
           u32 command, u32 type, u32 result, std::span<const u32> request,
           std::span<const u32> response, u64 buffers) {
    if (!IsApplicationThread(system, requester)) {
        return;
    }
    PendingIpc ipc{
        .thread_id = requester.GetThreadId(),
        .service = std::string{service},
        .command = command,
        .type = type,
        .result = result,
        .request = {},
        .response = {},
        .buffers = buffers,
        .note = std::exchange(t_ipc_note, {}),
    };
    const auto used = [](std::span<const u32> words) -> size_t {
        if (words.size() < 2) {
            return words.size();
        }
        const u32 h0 = words[0];
        const u32 h1 = words[1];
        size_t n = 2;
        if ((h1 >> 31) != 0 && words.size() > 2) {
            const u32 special = words[2];
            n += 1 + ((special & 1) != 0 ? 2 : 0) + ((special >> 1) & 0xf) + ((special >> 5) & 0xf);
        }
        n += 2 * ((h0 >> 16) & 0xf);
        n += 3 * (((h0 >> 20) & 0xf) + ((h0 >> 24) & 0xf) + ((h0 >> 28) & 0xf));
        n += h1 & 0x3ff;
        return std::min(n, words.size());
    };
    const size_t request_words = type == 2 ? std::min<size_t>(request.size(), 1) : used(request);
    std::copy_n(request.begin(), std::min(request_words, IpcWords), ipc.request.begin());
    std::copy_n(response.begin(), std::min(used(response), IpcWords), ipc.response.begin());
    State& state = GetState();
    std::scoped_lock lk{state.mutex};
    if (state.pending.size() >= 256) {
        state.pending.erase(state.pending.begin());
        ++state.ipc_dropped;
    }
    state.pending.push_back(std::move(ipc));
}

void NoteIpc(std::string&& text) {
    t_ipc_note = std::move(text);
}

void OnPresent(Core::System& system) {
    State& state = GetState();
    const u64 present = Core::g_nx2_present_count.load(std::memory_order_relaxed);
    const u64 tick = system.CoreTiming().GetClockTicks();
    auto& kernel = system.Kernel();
    auto* process = system.ApplicationProcess();
    const auto* current = Kernel::GetCurrentThreadPointer(kernel);
    const bool on_core = !kernel.IsMulticore() && current != nullptr && !current->IsDummyThread();
    u32 thread_count = 0;
    u64 regs = 0;
    MemHashes mem;
    if (state.log != nullptr && process != nullptr) {
        regs = HashThreads(kernel, *process, thread_count);
        if (state.mem_mode != MemMode::None) {
            mem = HashMemory(*process, state.mem_mode, state.slices, present);
        }
        if (on_core) {
            DumpChunks(*process, present);
        }
    }
    std::scoped_lock lk{state.mutex};
    if (state.log != nullptr) {
        std::string text;
        if (!state.header_written) {
            state.header_written = true;
            const char* mode = state.mem_mode == MemMode::None   ? "none"
                               : state.mem_mode == MemMode::Full ? "full"
                                                                 : "sampled";
            text = fmt::format(
                "# eglantine det-log v1 mem={} slices={} multicore={} deterministic={}\n", mode,
                state.slices, kernel.IsMulticore() ? 1 : 0, Core::Det::ModeActive() ? 1 : 0);
            if (kernel.IsMulticore()) {
                text += "# multicore: SVC/IPC order and thread contexts are not deterministic\n";
            } else if (!Core::Det::ModeActive()) {
                text += "# EDEN_NX2_DETERMINISTIC unset: host-thread service latency moves guest "
                        "time\n";
            }
        }
        text += fmt::format(
            "present={} tick={} on_core={} threads={} regs={:016x} map={:016x} data={:016x} "
            "heap={:016x} gpu={:016x} svc={:016x} nsvc={} ipc={:016x} nipc={} pending={} "
            "dropped={} mem_bytes={}{}\n",
            present, tick, on_core ? 1 : 0, thread_count, regs, mem.map, mem.data, mem.heap,
            mem.gpu, state.svc_hash, state.svc_count, state.ipc_hash, state.ipc_count,
            state.pending.size(), state.ipc_dropped, mem.bytes,
            Core::Det::ModeActive()
                ? fmt::format(" stalls={}", Core::Det::GetWaitStats().stalls)
                : std::string{});
        std::fputs(text.c_str(), state.log);
        std::fflush(state.log);
    }
    if (TraceActive(state, present)) {
        std::fputs(fmt::format("p={} tick={} ns={} present\n", present, tick,
                               system.CoreTiming().GetGlobalTimeNs().count())
                       .c_str(),
                   state.trace);
        ++state.trace_records;
    }
    if (state.trace != nullptr) {
        std::fflush(state.trace);
    }
    state.svc_hash = 0;
    state.ipc_hash = 0;
    state.svc_count = 0;
    state.ipc_count = 0;
}

void OnGpuPublish(Core::System& system, u64 window, std::string_view site, u64 work,
                  std::span<const std::pair<u32, u32>> changed, bool pending) {
    if (work == 0 && changed.empty()) {
        return;
    }
    State& state = GetState();
    const u64 present = Core::g_nx2_present_count.load(std::memory_order_relaxed);
    const u64 tick = system.CoreTiming().GetClockTicks();
    std::scoped_lock lk{state.mutex};
    if (!TraceActive(state, present)) {
        return;
    }
    fmt::memory_buffer line;
    fmt::format_to(std::back_inserter(line), "p={} tick={} ns={} gpub={} win={} work={} pend={} sp=",
                   present, tick, system.CoreTiming().GetGlobalTimeNs().count(), site, window,
                   work, pending ? 1 : 0);
    for (size_t i = 0; i < changed.size(); ++i) {
        fmt::format_to(std::back_inserter(line), "{}{}:{:x}", i == 0 ? "" : ",", changed[i].first,
                       changed[i].second);
    }
    line.push_back('\n');
    std::fwrite(line.data(), 1, line.size(), state.trace);
    ++state.trace_records;
    MaybeFlushTrace(state);
}

void OnHostWake(Core::System& system, std::size_t core, const char* from) {
    State& state = GetState();
    if (!state.trace_host) {
        return;
    }
    const u64 present = Core::g_nx2_present_count.load(std::memory_order_relaxed);
    const u64 tick = system.CoreTiming().GetClockTicks();
    const s64 ns = system.CoreTiming().GetGlobalTimeNs().count();
    u32 running = 0;
    auto& kernel = system.Kernel();
    for (std::size_t i = 0; i < Core::Hardware::NUM_CPU_CORES; ++i) {
        running |= kernel.Scheduler(i).IsIdle() ? 0U : 1U << i;
    }
    std::scoped_lock lk{state.mutex};
    if (!TraceActive(state, present)) {
        return;
    }
    std::fputs(fmt::format("p={} tick={} ns={} hostwake core={} from={} running={:x}\n", present,
                           tick, ns, core, from, running)
                   .c_str(),
               state.trace);
    ++state.trace_records;
    MaybeFlushTrace(state);
}

namespace {

void WriteTimeRecord(Core::System& system, std::string_view what, bool host_record = true) {
    State& state = GetState();
    if (host_record && !state.trace_host) {
        return;
    }
    const u64 present = Core::g_nx2_present_count.load(std::memory_order_relaxed);
    const u64 tick = system.CoreTiming().GetClockTicks();
    const s64 ns = system.CoreTiming().GetGlobalTimeNs().count();
    std::scoped_lock lk{state.mutex};
    if (!TraceActive(state, present)) {
        return;
    }
    std::fputs(fmt::format("p={} tick={} ns={} {}\n", present, tick, ns, what).c_str(),
               state.trace);
    ++state.trace_records;
    MaybeFlushTrace(state);
}

}

bool SliceTraceWanted(s64 now_ns) {
    if (!g_slices_requested) {
        return false;
    }
    const State& state = GetState();
    return now_ns >= state.slice_from && now_ns <= state.slice_to &&
           TraceActive(state, Core::g_nx2_present_count.load(std::memory_order_relaxed));
}

void OnSlice(Core::System& system, std::size_t core, u64 thread_id, u64 cycles, u64 pc, u64 lr,
             u64 halt, s64 downcount) {
    State& state = GetState();
    const u64 present = Core::g_nx2_present_count.load(std::memory_order_relaxed);
    const u64 tick = system.CoreTiming().GetClockTicks();
    const s64 ns = system.CoreTiming().GetGlobalTimeNs().count();
    const u64 rem = system.CoreTiming().CycleRemainder();
    std::scoped_lock lk{state.mutex};
    if (!TraceActive(state, present)) {
        return;
    }
    std::fputs(fmt::format("p={} tick={} ns={} rem={} slice core={} t={} cyc={} pc={:x} lr={:x} "
                           "hr={:x} dc={} xf={} xa={:x}\n",
                           present, tick, ns, rem, core, thread_id, cycles, pc, lr, halt,
                           downcount, g_exclusive_fails.load(std::memory_order_relaxed),
                           g_exclusive_fail_addr.load(std::memory_order_relaxed))
                   .c_str(),
               state.trace);
    ++state.trace_records;
    MaybeFlushTrace(state);
}

void OnHostSchedule(Core::System& system, std::string_view name, s64 at_ns, const char* from) {
    WriteTimeRecord(system, fmt::format("hostwake sched={} at={} from={}", name, at_ns, from));
}

void OnSkip(Core::System& system, std::string_view name, s64 to_ns) {
    WriteTimeRecord(system, fmt::format("skip to={} event={}", to_ns, name));
}

void OnHostGpuWindow(Core::System& system, std::string&& text) {
    WriteTimeRecord(system, "hostwake " + text);
}

void OnSched(Core::System& system, std::string&& text) {
    if (!SliceTraceWanted(system.CoreTiming().GetGlobalTimeNs().count())) {
        return;
    }
    WriteTimeRecord(system, fmt::format("sched {}{}", text, OnCpuThread() ? "" : " host=1"), false);
}

void BeginLogRun(bool deterministic) {
    State& state = GetState();
    std::scoped_lock lk{state.mutex};
    if (state.runs++ == 0) {
        if (state.trace != nullptr) {
            state.WriteTraceHeader(deterministic);
        }
        return;
    }
    state.pending.clear();
    state.header_written = false;
    state.trace_records.store(0, std::memory_order_relaxed);
    state.svc_hash = 0;
    state.ipc_hash = 0;
    state.svc_count = 0;
    state.ipc_count = 0;
    state.ipc_dropped = 0;
    if (state.trace != nullptr) {
        state.WriteTraceHeader(deterministic);
        std::fflush(state.trace);
    }
}

}
