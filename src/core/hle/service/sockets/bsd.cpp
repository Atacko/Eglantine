// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2018 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <limits>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>
#include <tuple>
#include <unordered_map>
#include <utility>
#include <vector>

#include <fmt/ranges.h>

#include <common/settings.h>
#include "common/logging.h"
#include "common/polyfill_thread.h"
#include "common/socket_types.h"
#include "common/zstd_compression.h"
#include "core/core.h"
#include "core/hle/kernel/k_event.h"
#include "core/hle/kernel/k_thread.h"
#include "core/hle/kernel/kernel.h"
#include "core/hle/service/ipc_helpers.h"
#include "core/hle/service/server_manager.h"
#include "core/hle/service/sockets/bsd.h"
#include "core/hle/service/sockets/sockets_translate.h"
#include "core/internal_network/network.h"
#include "core/internal_network/socket_proxy.h"
#include "core/internal_network/sockets.h"
#include "core/memory.h"
#include "network/network.h"

namespace Service::Sockets {

namespace {

constexpr u64 MarioKartWorldProgramId = 0x0400C3F00006E000ULL;

bool IsConnectionBased(Type type) {
    switch (type) {
    case Type::STREAM:
        return true;
    case Type::DGRAM:
    case Type::RAW:
        return false;
    default:
        UNIMPLEMENTED_MSG("Unimplemented type={}", type);
        return false;
    }
}

template <typename T>
T GetValue(std::span<const u8> buffer) {
    T t{};
    std::memcpy(&t, buffer.data(), (std::min)(sizeof(T), buffer.size()));
    return t;
}

template <typename T>
void PutValue(std::span<u8> buffer, const T& t) {
    std::memcpy(buffer.data(), &t, (std::min)(sizeof(T), buffer.size()));
}

void PutSockAddr(std::vector<u8>& buffer, const SockAddrIn& addr) {
    buffer.resize((std::min)(buffer.size(), static_cast<size_t>(addr.len)));
    PutValue(buffer, addr);
}

bool FdIsSet(std::span<const u8> set, size_t fd) {
    return fd / 8 < set.size() && ((set[fd / 8] >> (fd % 8)) & 1) != 0;
}

constexpr u32 FLAG_MSG_WAITFORONE = 0x80000;
constexpr u32 FLAG_MSG_NOSIGNAL = 0x20000;

using SelectClock = std::chrono::steady_clock;

SelectClock::time_point TimeoutDeadline(u32 timeout_ms) {
    if (timeout_ms == 0) {
        return SelectClock::time_point::max();
    }
    return SelectClock::now() + std::chrono::milliseconds{timeout_ms};
}

Network::Errno OpenSignalSocket(Network::Socket& socket) {
    Network::Errno host_errno =
        socket.Initialize(Network::Domain::INET, Network::Type::DGRAM, Network::Protocol::UDP);
    if (host_errno != Network::Errno::SUCCESS) {
        return host_errno;
    }
    host_errno = socket.Bind(Network::SockAddrIn{
        .family = Network::Domain::INET,
        .ip = {127, 0, 0, 1},
        .portno = 0,
    });
    if (host_errno != Network::Errno::SUCCESS) {
        return host_errno;
    }
    const auto [address, name_errno] = socket.GetSockName();
    if (name_errno != Network::Errno::SUCCESS) {
        return name_errno;
    }
    host_errno = socket.Connect(address);
    if (host_errno != Network::Errno::SUCCESS) {
        return host_errno;
    }
    return socket.SetNonBlock(true);
}

std::vector<u8> ReadMessages(HLERequestContext& ctx) {
    std::vector<u8> messages;
    if (!ctx.BufferDescriptorB().empty()) {
        const auto& buffer = ctx.BufferDescriptorB()[0];
        messages.resize(buffer.Size());
        if (!ctx.GetMemory().ReadBlock(buffer.Address(), messages.data(), messages.size())) {
            messages.clear();
        }
    }
    return messages;
}

struct SerializedMessage {
    std::span<u8> name;
    std::span<u8> control;
    std::span<u8> msg_flags;
    std::span<u8> msg_len;
};

class MessageParser {
public:
    explicit MessageParser(std::span<u8> buffer_) : buffer{buffer_} {}

    std::optional<std::span<u8>> Take(u64 size) {
        if (buffer.size() - offset < size) {
            return std::nullopt;
        }
        const std::span<u8> field = buffer.subspan(offset, static_cast<size_t>(size));
        offset += static_cast<size_t>(size);
        return field;
    }

    std::optional<std::span<u8>> TakeSized(size_t size_width) {
        const auto size_field = Take(size_width);
        if (!size_field) {
            return std::nullopt;
        }
        return Take(size_width == sizeof(u64) ? GetValue<u64>(*size_field)
                                              : GetValue<u32>(*size_field));
    }

    std::optional<SerializedMessage> TakeMessage(std::vector<std::span<u8>>& iovs) {
        iovs.clear();
        const auto name = TakeSized(sizeof(u32));
        const auto iov_count = name ? Take(sizeof(u32)) : std::nullopt;
        if (!iov_count) {
            return std::nullopt;
        }
        const u32 count = GetValue<u32>(*iov_count);
        for (u32 index = 0; index < count; ++index) {
            const auto iov = TakeSized(sizeof(u64));
            if (!iov) {
                return std::nullopt;
            }
            iovs.push_back(*iov);
        }
        const auto control = TakeSized(sizeof(u32));
        const auto msg_flags = control ? Take(sizeof(u32)) : std::nullopt;
        const auto msg_len = msg_flags ? Take(sizeof(u32)) : std::nullopt;
        if (!msg_len) {
            return std::nullopt;
        }
        return SerializedMessage{
            .name = *name,
            .control = *control,
            .msg_flags = *msg_flags,
            .msg_len = *msg_len,
        };
    }

private:
    std::span<u8> buffer;
    size_t offset = 0;
};

}

struct BSD_USA::EventFdState {
    static constexpr u32 FLAG_SEMAPHORE = 1;
    static constexpr u32 FLAG_NONBLOCK = 4;
    static constexpr u64 MAX_COUNTER = 0xFFFF'FFFF'FFFF'FFFE;

    std::mutex mutex;
    u64 counter = 0;
    std::atomic<u64> version{0};
    std::atomic<s32> status_flags{0};
    bool semaphore = false;
    bool closed = false;

    bool IsNonBlocking() const {
        return (status_flags.load(std::memory_order_relaxed) & Network::FLAG_O_NONBLOCK) != 0;
    }

    std::pair<s32, Errno> Read(std::span<u8> message, u64& blocked_version) {
        if (message.size() < sizeof(u64)) {
            return {-1, Errno::INVAL};
        }
        std::scoped_lock lock{mutex};
        if (closed) {
            return {-1, Errno::BADF};
        }
        if (counter == 0) {
            blocked_version = version.load(std::memory_order_relaxed);
            return {-1, Errno::AGAIN};
        }
        const u64 value = semaphore ? 1 : counter;
        counter -= value;
        version.fetch_add(1, std::memory_order_relaxed);
        std::memcpy(message.data(), &value, sizeof(value));
        return {static_cast<s32>(sizeof(value)), Errno::SUCCESS};
    }

    std::pair<s32, Errno> Write(std::span<const u8> message, u64& blocked_version) {
        if (message.size() < sizeof(u64)) {
            return {-1, Errno::INVAL};
        }
        u64 value;
        std::memcpy(&value, message.data(), sizeof(value));
        if (value == (std::numeric_limits<u64>::max)()) {
            return {-1, Errno::INVAL};
        }
        std::scoped_lock lock{mutex};
        if (closed) {
            return {-1, Errno::BADF};
        }
        if (value > MAX_COUNTER - counter) {
            blocked_version = version.load(std::memory_order_relaxed);
            return {-1, Errno::AGAIN};
        }
        counter += value;
        version.fetch_add(1, std::memory_order_relaxed);
        return {static_cast<s32>(sizeof(value)), Errno::SUCCESS};
    }

    std::tuple<u64, bool, bool> Readiness() {
        std::scoped_lock lock{mutex};
        return {version.load(std::memory_order_relaxed), counter != 0, counter < MAX_COUNTER};
    }

    void DescriptorClosed() {
        std::scoped_lock lock{mutex};
        version.fetch_add(1, std::memory_order_relaxed);
    }

    void Close() {
        std::scoped_lock lock{mutex};
        closed = true;
    }
};

struct BSD_USA::SelectRequest {
    size_t nfds = 0;
    std::array<std::vector<u8>, 3> fd_sets;
    std::vector<PollFD> pollfds;
    SelectClock::time_point deadline = SelectClock::time_point::max();
    u64 file_descriptor_generation = 0;
    u32 messages_done = 0;
    size_t message_offset = 0;
    std::vector<u8> reply;
};

struct BSD_USA::SelectWait {
    struct Entry {
        s32 fd;
        std::shared_ptr<Network::SocketBase> socket;
        std::shared_ptr<EventFdState> event_fd;
        u64 event_fd_version = 0;
        std::optional<u64> generation;
        Network::PollEvents events{};
        bool emulated = false;
    };

    std::vector<Entry> entries;
    SelectClock::time_point recheck = SelectClock::time_point::max();
};

class BSD_USA::SelectNotifier {
public:
    SelectNotifier(Core::System& system, Kernel::KEvent* deferral_event_)
        : kernel{system.Kernel()}, deferral_event{deferral_event_} {
        if (const Network::Errno host_errno = OpenSignalSocket(wake_socket);
            host_errno != Network::Errno::SUCCESS) {
            LOG_ERROR(Service, "Failed to open the wake socket of Select, which cannot wait: {}",
                      static_cast<int>(host_errno));
            stopped = true;
            return;
        }
        thread = kernel.RunOnHostCoreThread("bsdsocket:select", [this] { Run(); });
    }

    ~SelectNotifier() {
        {
            std::scoped_lock lock{mutex};
            stopped = true;
            Wake();
        }
        if (thread.joinable()) {
            thread.join();
        }
        deferral_event->Close(kernel);
    }

    std::optional<SelectRequest> Take(const HLERequestContext& ctx) {
        std::scoped_lock lock{mutex};
        const auto it = requests.find(&ctx);
        if (it == requests.end()) {
            return std::nullopt;
        }
        SelectRequest request = std::move(it->second.request);
        requests.erase(it);
        return request;
    }

    bool Defer(const HLERequestContext& ctx, SelectRequest& request, SelectWait& wait) {
        std::scoped_lock lock{mutex};
        if (stopped) {
            return false;
        }
        requests.insert_or_assign(&ctx, Deferred{
                                            .request = std::move(request),
                                            .wait = std::move(wait),
                                            .id = ++last_id,
                                            .armed = true,
                                        });
        Wake();
        return true;
    }

    void Cancel(const HLERequestContext& ctx) {
        std::scoped_lock lock{mutex};
        const auto it = requests.find(&ctx);
        if (it == requests.end()) {
            return;
        }
        const bool armed = it->second.armed;
        requests.erase(it);
        if (armed) {
            Wake();
        }
    }

    void NotifyChange(const Network::SocketBase* closing = nullptr) {
        std::unique_lock lock{mutex};
        if (!polling) {
            return;
        }
        const bool polls_closing =
            closing != nullptr &&
            std::any_of(polled_sockets.begin(), polled_sockets.end(),
                        [closing](const auto& socket) { return socket.get() == closing; });
        if (!polls_closing && std::none_of(requests.begin(), requests.end(),
                                           [](const auto& item) { return item.second.armed; })) {
            return;
        }
        const u64 epoch = poll_epoch;
        Wake();
        while (polls_closing && poll_epoch == epoch) {
            poll_done.wait_for(lock, std::chrono::milliseconds{50});
            Wake();
        }
    }

private:
    struct Deferred {
        SelectRequest request;
        SelectWait wait;
        u64 id;
        bool armed;
    };

    void Wake() {
        if (!polling || wake_pending) {
            return;
        }
        constexpr std::array<u8, 1> token{};
        const Network::Errno host_errno = wake_socket.Send(token, 0).second;
        wake_pending = host_errno == Network::Errno::SUCCESS || host_errno == Network::Errno::AGAIN;
        if (!wake_pending) {
            LOG_ERROR(Service, "Failed to wake Select's host poll: {}",
                      static_cast<int>(host_errno));
        }
    }

    static bool IsCurrent(const SelectWait& wait) {
        return std::all_of(
            wait.entries.begin(), wait.entries.end(), [](const SelectWait::Entry& entry) {
                const FileDescriptor* const descriptor = FindOpenDescriptor(entry.fd);
                return descriptor != nullptr && descriptor->socket == entry.socket &&
                       descriptor->event_fd == entry.event_fd &&
                       (!entry.generation ||
                        file_descriptor_generations[entry.fd] == *entry.generation) &&
                       (!entry.event_fd ||
                        entry.event_fd->version.load(std::memory_order_relaxed) ==
                                               entry.event_fd_version);
            });
    }

    static bool HasEmulatedReady(const SelectWait& wait) {
        return std::any_of(wait.entries.begin(), wait.entries.end(),
                           [](const SelectWait::Entry& entry) {
                return entry.emulated && True(entry.events) &&
                                      True(entry.socket->EmulatedPoll(entry.events)
                                               .value_or(Network::PollEvents{}));
            });
    }

    void Run() {
        constexpr auto failure_backoff = std::chrono::milliseconds{50};

        std::vector<Network::PollFD> pollfds;
        std::vector<std::pair<const HLERequestContext*, u64>> polled_for;
        std::unique_lock lock{mutex};
        while (true) {
            if (Network::SocketOperationsCancelled()) {
                stopped = true;
            }
            const auto now = SelectClock::now();
            auto wake_at = SelectClock::time_point::max();
            bool retry = false;
            pollfds.clear();
            polled_for.clear();
            polled_sockets.clear();
            {
                std::scoped_lock table_lock{file_descriptors_mutex};
                for (auto& [ctx, deferred] : requests) {
                    if (!deferred.armed) {
                        continue;
                    }
                    if (stopped || now >= deferred.request.deadline ||
                        now >= deferred.wait.recheck || !IsCurrent(deferred.wait) ||
                        HasEmulatedReady(deferred.wait)) {
                        deferred.armed = false;
                        retry = true;
                        continue;
                    }
                    wake_at =
                        (std::min)({wake_at, deferred.request.deadline, deferred.wait.recheck});
                    for (const SelectWait::Entry& entry : deferred.wait.entries) {
                        if (entry.emulated || False(entry.events)) {
                            continue;
                        }
                        pollfds.push_back(Network::PollFD{
                            .socket = entry.socket.get(),
                            .events = entry.events,
                            .revents = Network::PollEvents{},
                        });
                        polled_for.emplace_back(ctx, deferred.id);
                        polled_sockets.push_back(entry.socket);
                    }
                }
            }
            if (retry) {
                polled_sockets.clear();
                lock.unlock();
                deferral_event->Signal(kernel);
                lock.lock();
                continue;
            }
            if (stopped) {
                return;
            }

            pollfds.push_back(Network::PollFD{
                .socket = &wake_socket,
                .events = Network::PollEvents::In,
                .revents = Network::PollEvents{},
            });
            s32 timeout = -1;
            if (wake_at != SelectClock::time_point::max()) {
                const auto remaining =
                    std::chrono::ceil<std::chrono::milliseconds>(wake_at - now).count();
                timeout = static_cast<s32>(std::clamp<std::chrono::milliseconds::rep>(
                    remaining, 0, (std::numeric_limits<s32>::max)()));
            }
            polling = true;
            lock.unlock();
            const auto [polled, poll_errno] = Network::Poll(pollfds, timeout);
            lock.lock();
            polling = false;
            ++poll_epoch;
            polled_sockets.clear();
            poll_done.notify_all();

            const Network::PollEvents wake_revents = pollfds.back().revents;
            if (True(wake_revents & Network::PollEvents::In)) {
                std::array<u8, 16> sink;
                while (wake_socket.Recv(0, sink).first > 0) {
                }
            }
            wake_pending = false;

            const bool failed = polled < 0 || True(wake_revents & (Network::PollEvents::Err |
                                                   Network::PollEvents::Hup |
                                                   Network::PollEvents::Nval));
            if (failed) {
                LOG_ERROR(Service, "Select's host poll failed: {}", static_cast<int>(poll_errno));
            }
            for (size_t i = 0; i < polled_for.size(); ++i) {
                if (!failed && False(pollfds[i].revents)) {
                    continue;
                }
                const auto it = requests.find(polled_for[i].first);
                if (it != requests.end() && it->second.armed &&
                    it->second.id == polled_for[i].second) {
                    it->second.armed = false;
                    retry = true;
                }
            }
            if (retry || failed) {
                lock.unlock();
                if (retry) {
                    deferral_event->Signal(kernel);
                }
                if (failed) {
                    std::this_thread::sleep_for(failure_backoff);
                }
                lock.lock();
            }
        }
    }

    Kernel::KernelCore& kernel;
    Kernel::KEvent* const deferral_event;
    Network::Socket wake_socket;

    std::mutex mutex;
    std::condition_variable poll_done;
    std::unordered_map<const HLERequestContext*, Deferred> requests;
    u64 last_id = 0;
    std::vector<std::shared_ptr<Network::SocketBase>> polled_sockets;
    u64 poll_epoch = 0;
    bool polling = false;
    bool wake_pending = false;
    bool stopped = false;

    std::jthread thread;
};

std::shared_ptr<BSD_USA::SelectNotifier> BSD_USA::CreateSelectNotifier(
    Core::System& system, ServerManager& server_manager) {
    Kernel::KEvent* deferral_event{};
    server_manager.ManageDeferral(&deferral_event);
    auto notifier = std::make_shared<SelectNotifier>(system, deferral_event);
    server_manager.SetDeferralCancelHandler(
        [weak_notifier = std::weak_ptr{notifier}](const HLERequestContext& ctx) {
            if (const auto locked_notifier = weak_notifier.lock()) {
                locked_notifier->Cancel(ctx);
            }
        });
    return notifier;
}

bool BSD_USA::DeferSocketWait(HLERequestContext& ctx, s32 fd, const FileDescriptor& descriptor,
                              u64 generation, bool send, SelectRequest& request) {
    if (Network::SocketOperationsCancelled()) {
        return false;
    }
    const Network::PollEvents events =
        send ? Network::PollEvents::Out : Network::PollEvents::RdNorm;
    request.file_descriptor_generation = generation;
    SelectWait wait{
        .entries = {SelectWait::Entry{
            .fd = fd,
            .socket = descriptor.socket,
            .generation = generation,
            .events = events,
            .emulated = descriptor.socket->EmulatedPoll(events).has_value(),
        }},
    };
    if (!select_notifier->Defer(ctx, request, wait)) {
        return false;
    }
    ctx.SetIsDeferred();
    return true;
}

void BSD_USA::AcceptWork::Execute(BSD_USA* bsd) {
    std::tie(ret, bsd_errno) = bsd->AcceptImpl(fd, write_buffer);
}

void BSD_USA::AcceptWork::Response(HLERequestContext& ctx) {
    if (write_buffer.size() > 0) {
        ctx.WriteBuffer(write_buffer);
    }

    IPC::ResponseBuilder rb{ctx, 5};
    rb.Push(ResultSuccess);
    rb.Push<s32>(ret);
    rb.PushEnum(bsd_errno);
    rb.Push<u32>(static_cast<u32>(write_buffer.size()));
}

void BSD_USA::ConnectWork::Execute(BSD_USA* bsd) {
    bsd_errno = bsd->ConnectImpl(fd, addr);
}

void BSD_USA::ConnectWork::Response(HLERequestContext& ctx) {
    IPC::ResponseBuilder rb{ctx, 4};
    rb.Push(ResultSuccess);
    rb.Push<s32>(bsd_errno == Errno::SUCCESS ? 0 : -1);
    rb.PushEnum(bsd_errno);
}

void BSD_USA::RecvWork::Execute(BSD_USA* bsd) {
    std::tie(ret, bsd_errno) = bsd->RecvImpl(fd, flags, message);
}

void BSD_USA::RecvWork::Response(HLERequestContext& ctx) {
    ctx.WriteBuffer(message);

    IPC::ResponseBuilder rb{ctx, 4};
    rb.Push(ResultSuccess);
    rb.Push<s32>(ret);
    rb.PushEnum(bsd_errno);
}

void BSD_USA::RecvFromWork::Execute(BSD_USA* bsd) {
    std::tie(ret, bsd_errno) = bsd->RecvFromImpl(fd, flags, message, addr);
}

void BSD_USA::RecvFromWork::Response(HLERequestContext& ctx) {
    ctx.WriteBuffer(message, 0);
    if (!addr.empty()) {
        ctx.WriteBuffer(addr, 1);
    }

    IPC::ResponseBuilder rb{ctx, 5};
    rb.Push(ResultSuccess);
    rb.Push<s32>(ret);
    rb.PushEnum(bsd_errno);
    rb.Push<u32>(static_cast<u32>(addr.size()));
}

void BSD_USA::SendWork::Execute(BSD_USA* bsd) {
    std::tie(ret, bsd_errno) = bsd->SendImpl(fd, flags, message);
}

void BSD_USA::SendWork::Response(HLERequestContext& ctx) {
    IPC::ResponseBuilder rb{ctx, 4};
    rb.Push(ResultSuccess);
    rb.Push<s32>(ret);
    rb.PushEnum(bsd_errno);
}

void BSD_USA::SendToWork::Execute(BSD_USA* bsd) {
    std::tie(ret, bsd_errno) = bsd->SendToImpl(fd, flags, message, addr);
}

void BSD_USA::SendToWork::Response(HLERequestContext& ctx) {
    IPC::ResponseBuilder rb{ctx, 4};
    rb.Push(ResultSuccess);
    rb.Push<s32>(ret);
    rb.PushEnum(bsd_errno);
}

void BSD_USA::RegisterClient(HLERequestContext& ctx) {
    LOG_WARNING(Service, "(STUBBED) called");

    IPC::ResponseBuilder rb{ctx, 3};

    rb.Push(ResultSuccess);
    rb.Push<s32>(0);
}

void BSD_USA::StartMonitoring(HLERequestContext& ctx) {
    LOG_WARNING(Service, "(STUBBED) called");

    IPC::ResponseBuilder rb{ctx, 2};

    rb.Push(ResultSuccess);
}

void BSD_USA::Socket(HLERequestContext& ctx) {
    IPC::RequestParser rp{ctx};
    const u32 domain = rp.Pop<u32>();
    const u32 type = rp.Pop<u32>();
    const u32 protocol = rp.Pop<u32>();

    LOG_DEBUG(Service, "called. domain={} type={} protocol={}", domain, type, protocol);

    const auto [fd, bsd_errno] = SocketImpl(Domain(domain), Type(type), Protocol(protocol));

    IPC::ResponseBuilder rb{ctx, 4};
    rb.Push(ResultSuccess);
    rb.Push<s32>(fd);
    rb.PushEnum(bsd_errno);
}

void BSD_USA::SocketExempt(HLERequestContext& ctx) {
    IPC::RequestParser rp{ctx};
    const u32 domain = rp.Pop<u32>();
    const u32 type = rp.Pop<u32>();
    const u32 protocol = rp.Pop<u32>();

    LOG_DEBUG(Service, "called. domain={} type={} protocol={}", domain, type, protocol);

    auto [fd, bsd_errno] = SocketImpl(Domain(domain), Type(type), Protocol(protocol));
    if (bsd_errno == Errno::SUCCESS) {
        bsd_errno = ShutdownImpl(fd, 0);
    }

    IPC::ResponseBuilder rb{ctx, 4};
    rb.Push(ResultSuccess);
    rb.Push<s32>(fd);
    rb.PushEnum(bsd_errno);
}

void BSD_USA::Select(HLERequestContext& ctx) {
    struct InputParameters {
        s32 nfds;
        u32 reserved;
        s64 timeout_seconds;
        s64 timeout_microseconds;
        u8 timeout_is_null;
    };
    static_assert(sizeof(InputParameters) == 0x20);

    const auto reply = [&ctx](s32 ret, Errno bsd_errno) {
        IPC::ResponseBuilder rb{ctx, 4};
        rb.Push(ResultSuccess);
        rb.Push<s32>(ret);
        rb.PushEnum(bsd_errno);
    };

    std::optional<SelectRequest> request = select_notifier->Take(ctx);
    if (!request) {
        IPC::RequestParser rp{ctx};
        const auto input = rp.PopRaw<InputParameters>();
        const bool timeout_is_null = input.timeout_is_null != 0;

        LOG_DEBUG(Service, "called. nfds={} timeout={}s+{}us null={}", input.nfds,
                  input.timeout_seconds, input.timeout_microseconds, timeout_is_null);

        if (input.nfds < 0) {
            reply(-1, Errno::INVAL);
            return;
        }
        request.emplace();
        request->nfds = (std::min)(static_cast<size_t>(input.nfds), MAX_FD);
        const size_t set_size = (request->nfds + 63) / 64 * 8;
        bool bad_descriptor = false;
        for (size_t set = 0; set < request->fd_sets.size(); ++set) {
            if (!ctx.CanReadBuffer(set)) {
                continue;
            }
            const std::span<const u8> buffer = ctx.ReadBuffer(set);
            const std::span<const u8> copied = buffer.first((std::min)(set_size, buffer.size()));
            request->fd_sets[set].assign(copied.begin(), copied.end());
            const size_t end = (std::min)(static_cast<size_t>(input.nfds), buffer.size() * 8);
            for (size_t fd = MAX_FD; fd < end && !bad_descriptor; ++fd) {
                bad_descriptor = FdIsSet(buffer, fd);
            }
        }
        if (bad_descriptor) {
            reply(-1, Errno::BADF);
            return;
        }
        if (!timeout_is_null) {
            if (input.timeout_seconds < 0 || input.timeout_microseconds < 0 ||
                input.timeout_microseconds >= 1'000'000) {
                reply(-1, Errno::INVAL);
                return;
            }
            if (input.timeout_seconds <= (std::numeric_limits<s32>::max)()) {
                request->deadline = SelectClock::now() +
                                    std::chrono::seconds{input.timeout_seconds} +
                                    std::chrono::microseconds{input.timeout_microseconds};
            }
        }
    }

    std::array<std::vector<u8>, 3> ready_sets;
    SelectWait wait;
    std::optional<std::pair<s32, Errno>> result = SelectImpl(*request, ready_sets, wait);
    if (!result) {
        if (select_notifier->Defer(ctx, *request, wait)) {
            ctx.SetIsDeferred();
            return;
        }
        result.emplace(-1, Errno::INTR);
    }
    const auto [ret, bsd_errno] = *result;

    if (ret >= 0) {
        for (size_t set = 0; set < ready_sets.size(); ++set) {
            const size_t size = ctx.CanWriteBuffer(set) ? (std::min)(ready_sets[set].size(),
                                                                     ctx.GetWriteBufferSize(set))
                    : 0;
            if (size > 0) {
                ctx.WriteBuffer(ready_sets[set].data(), size, set);
            }
        }
    }
    reply(ret, bsd_errno);
}

void BSD_USA::Poll(HLERequestContext& ctx) {
    IPC::RequestParser rp{ctx};
    const s32 nfds = rp.Pop<s32>();
    const s32 timeout = rp.Pop<s32>();

    std::vector<u8> write_buffer(ctx.GetWriteBufferSize());
    const auto result = PollImpl(ctx, write_buffer, nfds, timeout);
    if (!result) {
        return;
    }
    const auto [ret, bsd_errno] = *result;
    if (ret >= 0) {
        ctx.WriteBuffer(write_buffer);
    }

    IPC::ResponseBuilder rb{ctx, 4};
    rb.Push(ResultSuccess);
    rb.Push<s32>(ret);
    rb.PushEnum(bsd_errno);
}

void BSD_USA::Accept(HLERequestContext& ctx) {
    IPC::RequestParser rp{ctx};
    const s32 fd = rp.Pop<s32>();

    LOG_DEBUG(Service, "called. fd={}", fd);

    ExecuteWork(ctx, AcceptWork{
                         .fd = fd,
                         .write_buffer = std::vector<u8>(ctx.GetWriteBufferSize()),
                     });
}

void BSD_USA::Bind(HLERequestContext& ctx) {
    IPC::RequestParser rp{ctx};
    const s32 fd = rp.Pop<s32>();

    LOG_DEBUG(Service, "called. fd={} addrlen={}", fd, ctx.GetReadBufferSize());
    BuildErrnoResponse(ctx, BindImpl(fd, ctx.ReadBuffer()));
}

void BSD_USA::Connect(HLERequestContext& ctx) {
    IPC::RequestParser rp{ctx};
    const s32 fd = rp.Pop<s32>();

    LOG_DEBUG(Service, "called. fd={} addrlen={}", fd, ctx.GetReadBufferSize());

    ExecuteWork(ctx, ConnectWork{
                         .fd = fd,
                         .addr = ctx.ReadBuffer(),
                     });
}

void BSD_USA::GetPeerName(HLERequestContext& ctx) {
    IPC::RequestParser rp{ctx};
    const s32 fd = rp.Pop<s32>();

    LOG_DEBUG(Service, "called. fd={}", fd);

    std::vector<u8> write_buffer(ctx.GetWriteBufferSize());
    const Errno bsd_errno = GetPeerNameImpl(fd, write_buffer);
    if (bsd_errno == Errno::SUCCESS && !write_buffer.empty()) {
        ctx.WriteBuffer(write_buffer);
    }

    IPC::ResponseBuilder rb{ctx, 5};
    rb.Push(ResultSuccess);
    rb.Push<s32>(bsd_errno != Errno::SUCCESS ? -1 : 0);
    rb.PushEnum(bsd_errno);
    rb.Push<u32>(static_cast<u32>(write_buffer.size()));
}

void BSD_USA::GetSockName(HLERequestContext& ctx) {
    IPC::RequestParser rp{ctx};
    const s32 fd = rp.Pop<s32>();

    LOG_DEBUG(Service, "called. fd={}", fd);

    std::vector<u8> write_buffer(ctx.GetWriteBufferSize());
    const Errno bsd_errno = GetSockNameImpl(fd, write_buffer);
    if (bsd_errno == Errno::SUCCESS && !write_buffer.empty()) {
        ctx.WriteBuffer(write_buffer);
    }

    IPC::ResponseBuilder rb{ctx, 5};
    rb.Push(ResultSuccess);
    rb.Push<s32>(bsd_errno != Errno::SUCCESS ? -1 : 0);
    rb.PushEnum(bsd_errno);
    rb.Push<u32>(static_cast<u32>(write_buffer.size()));
}

void BSD_USA::GetSockOpt(HLERequestContext& ctx) {
    IPC::RequestParser rp{ctx};
    const s32 fd = rp.Pop<s32>();
    const u32 level = rp.Pop<u32>();
    const auto optname = static_cast<OptName>(rp.Pop<u32>());

    std::vector<u8> optval(ctx.GetWriteBufferSize());

    LOG_DEBUG(Service, "called. fd={} level={} optname={:#x} len={:#x}", fd, level, optname,
              optval.size());

    const Errno err = GetSockOptImpl(fd, level, optname, optval);

    if (err == Errno::SUCCESS && !optval.empty()) {
        ctx.WriteBuffer(optval);
    }

    IPC::ResponseBuilder rb{ctx, 5};
    rb.Push(ResultSuccess);
    rb.Push<s32>(err == Errno::SUCCESS ? 0 : -1);
    rb.PushEnum(err);
    rb.Push<u32>(static_cast<u32>(optval.size()));
}

void BSD_USA::Listen(HLERequestContext& ctx) {
    IPC::RequestParser rp{ctx};
    const s32 fd = rp.Pop<s32>();
    const s32 backlog = rp.Pop<s32>();

    LOG_DEBUG(Service, "called. fd={} backlog={}", fd, backlog);

    BuildErrnoResponse(ctx, ListenImpl(fd, backlog));
}

void BSD_USA::Fcntl(HLERequestContext& ctx) {
    IPC::RequestParser rp{ctx};
    const s32 fd = rp.Pop<s32>();
    const s32 cmd = rp.Pop<s32>();
    const s32 arg = rp.Pop<s32>();

    LOG_DEBUG(Service, "called. fd={} cmd={} arg={}", fd, cmd, arg);

    const auto [ret, bsd_errno] = FcntlImpl(fd, static_cast<FcntlCmd>(cmd), arg);

    IPC::ResponseBuilder rb{ctx, 4};
    rb.Push(ResultSuccess);
    rb.Push<s32>(ret);
    rb.PushEnum(bsd_errno);
}

void BSD_USA::SetSockOpt(HLERequestContext& ctx) {
    IPC::RequestParser rp{ctx};

    const s32 fd = rp.Pop<s32>();
    const u32 level = rp.Pop<u32>();
    const OptName optname = static_cast<OptName>(rp.Pop<u32>());
    const auto optval = ctx.ReadBuffer();

    LOG_DEBUG(Service, "called. fd={} level={} optname={:#x} optlen={}", fd, level,
              static_cast<u32>(optname), optval.size());

    BuildErrnoResponse(ctx, SetSockOptImpl(fd, level, optname, optval));
}

void BSD_USA::Shutdown(HLERequestContext& ctx) {
    IPC::RequestParser rp{ctx};

    const s32 fd = rp.Pop<s32>();
    const s32 how = rp.Pop<s32>();

    LOG_DEBUG(Service, "called. fd={} how={}", fd, how);

    BuildErrnoResponse(ctx, ShutdownImpl(fd, how));
}

void BSD_USA::Recv(HLERequestContext& ctx) {
    IPC::RequestParser rp{ctx};

    const s32 fd = rp.Pop<s32>();
    const u32 flags = rp.Pop<u32>();

    LOG_DEBUG(Service, "called. fd={} flags={:#x} len={}", fd, flags, ctx.GetWriteBufferSize());

    ExecuteWork(ctx, RecvWork{
                         .fd = fd,
                         .flags = flags,
                         .message = std::vector<u8>(ctx.GetWriteBufferSize()),
                     });
}

void BSD_USA::RecvFrom(HLERequestContext& ctx) {
    IPC::RequestParser rp{ctx};

    const s32 fd = rp.Pop<s32>();
    const u32 flags = rp.Pop<u32>();

    LOG_DEBUG(Service, "called. fd={} flags={:#x} len={} addrlen={}", fd, flags,
              ctx.GetWriteBufferSize(0), ctx.GetWriteBufferSize(1));

    ExecuteWork(ctx, RecvFromWork{
                         .fd = fd,
                         .flags = flags,
                         .message = std::vector<u8>(ctx.GetWriteBufferSize(0)),
                         .addr = std::vector<u8>(ctx.GetWriteBufferSize(1)),
                     });
}

void BSD_USA::Send(HLERequestContext& ctx) {
    IPC::RequestParser rp{ctx};

    const s32 fd = rp.Pop<s32>();
    const u32 flags = rp.Pop<u32>();

    LOG_DEBUG(Service, "called. fd={} flags={:#x} len={}", fd, flags, ctx.GetReadBufferSize());

    ExecuteWork(ctx, SendWork{
                         .fd = fd,
                         .flags = flags,
                         .message = ctx.ReadBuffer(),
                     });
}

void BSD_USA::SendTo(HLERequestContext& ctx) {
    IPC::RequestParser rp{ctx};
    const s32 fd = rp.Pop<s32>();
    const u32 flags = rp.Pop<u32>();

    LOG_DEBUG(Service, "called. fd={} flags=0x{} len={} addrlen={}", fd, flags,
              ctx.GetReadBufferSize(0), ctx.GetReadBufferSize(1));

    ExecuteWork(ctx, SendToWork{
                         .fd = fd,
                         .flags = flags,
                         .message = ctx.ReadBuffer(0),
                         .addr = ctx.ReadBuffer(1),
                     });
}

void BSD_USA::RecvMMsg(HLERequestContext& ctx) {
    struct InputParameters {
        s32 fd;
        u32 vlen;
        u32 flags;
        u32 reserved;
        s64 timeout_seconds;
        s64 timeout_nanoseconds;
    };
    static_assert(sizeof(InputParameters) == 0x20);

    IPC::RequestParser rp{ctx};
    const auto input = rp.PopRaw<InputParameters>();

    std::vector<u8> messages = ReadMessages(ctx);

    LOG_DEBUG(Service, "called. fd={} vlen={} flags={:#x} timeout={}s+{}ns len={}", input.fd,
              input.vlen, input.flags, input.timeout_seconds, input.timeout_nanoseconds,
              messages.size());

    const auto result = RecvMMsgImpl(ctx, input.fd, input.vlen, input.flags, input.timeout_seconds,
                                     input.timeout_nanoseconds, messages);
    if (!result) {
        return;
    }
    const auto [ret, bsd_errno] = *result;
    if (ret > 0) {
        ctx.WriteBuffer(messages);
    }

    IPC::ResponseBuilder rb{ctx, 4};
    rb.Push(ResultSuccess);
    rb.Push<s32>(ret);
    rb.PushEnum(bsd_errno);
}

void BSD_USA::SendMMsg(HLERequestContext& ctx) {
    IPC::RequestParser rp{ctx};
    const s32 fd = rp.Pop<s32>();
    const u32 vlen = rp.Pop<u32>();
    const u32 flags = rp.Pop<u32>();

    std::vector<u8> messages = ReadMessages(ctx);

    LOG_DEBUG(Service, "called. fd={} vlen={} flags={:#x} len={}", fd, vlen, flags,
              messages.size());

    const auto result = SendMMsgImpl(ctx, fd, vlen, flags, messages);
    if (!result) {
        return;
    }
    const auto [ret, bsd_errno] = *result;
    if (ret > 0) {
        ctx.WriteBuffer(messages);
    }

    IPC::ResponseBuilder rb{ctx, 4};
    rb.Push(ResultSuccess);
    rb.Push<s32>(ret);
    rb.PushEnum(bsd_errno);
}

void BSD_USA::Write(HLERequestContext& ctx) {
    IPC::RequestParser rp{ctx};
    const s32 fd = rp.Pop<s32>();

    LOG_DEBUG(Service, "called. fd={} len={}", fd, ctx.GetReadBufferSize());

    const auto result = WriteImpl(ctx, fd, ctx.ReadBuffer());
    if (!result) {
        return;
    }
    const auto [ret, bsd_errno] = *result;

    IPC::ResponseBuilder rb{ctx, 4};
    rb.Push(ResultSuccess);
    rb.Push<s32>(ret);
    rb.PushEnum(bsd_errno);
}

void BSD_USA::Read(HLERequestContext& ctx) {
    IPC::RequestParser rp{ctx};
    const s32 fd = rp.Pop<s32>();

    LOG_DEBUG(Service, "called. fd={} len={}", fd, ctx.GetWriteBufferSize());

    std::vector<u8> message(ctx.GetWriteBufferSize());
    const auto result = ReadImpl(ctx, fd, message);
    if (!result) {
        return;
    }
    const auto [ret, bsd_errno] = *result;
    if (ret > 0) {
        ctx.WriteBuffer(message.data(), static_cast<size_t>(ret));
    }

    IPC::ResponseBuilder rb{ctx, 4};
    rb.Push(ResultSuccess);
    rb.Push<s32>(ret);
    rb.PushEnum(bsd_errno);
}

void BSD_USA::Close(HLERequestContext& ctx) {
    IPC::RequestParser rp{ctx};
    const s32 fd = rp.Pop<s32>();

    LOG_DEBUG(Service, "called. fd={}", fd);

    BuildErrnoResponse(ctx, CloseImpl(fd));
}

void BSD_USA::DuplicateSocket(HLERequestContext& ctx) {
    struct InputParameters {
        s32 fd;
        u64 reserved;
    };
    static_assert(sizeof(InputParameters) == 0x10);

    struct OutputParameters {
        s32 ret;
        Errno bsd_errno;
    };
    static_assert(sizeof(OutputParameters) == 0x8);

    IPC::RequestParser rp{ctx};
    auto input = rp.PopRaw<InputParameters>();

    IPC::ResponseBuilder rb{ctx, 4};
    rb.Push(ResultSuccess);
    if (is_user) {
        rb.PushRaw(OutputParameters{
            .ret = 0,
            .bsd_errno = Errno::INVAL,
        });
        return;
    }

    auto const res_v = DuplicateSocketImpl(input.fd);
    if (auto* res = std::get_if<s32>(&res_v)) {
        rb.PushRaw(OutputParameters{
            .ret = *res,
            .bsd_errno = Errno::SUCCESS,
        });
    } else {
        auto* err = std::get_if<Errno>(&res_v);
        rb.PushRaw(OutputParameters{
            .ret = 0,
            .bsd_errno = *err,
        });
    }
}

void BSD_USA::EventFd(HLERequestContext& ctx) {
    struct InputParameters {
        u32 flags;
        u64 initval;
    };
    static_assert(sizeof(InputParameters) == 0x10);

    IPC::RequestParser rp{ctx};
    const auto input = rp.PopRaw<InputParameters>();

    LOG_DEBUG(Service, "called. initval={} flags={:#x}", input.initval, input.flags);

    const auto [fd, bsd_errno] = EventFdImpl(input.initval, input.flags);

    IPC::ResponseBuilder rb{ctx, 4};
    rb.Push(ResultSuccess);
    rb.Push<s32>(fd);
    rb.PushEnum(bsd_errno);
}

template <typename Work>
void BSD_USA::ExecuteWork(HLERequestContext& ctx, Work work) {
    work.Execute(this);
    work.Response(ctx);
}

std::pair<s32, Errno> BSD_USA::SocketImpl(Domain domain, Type type, Protocol protocol) {
    if (domain != Domain::Unspecified && domain != Domain::INET) {
        return {-1, Errno::AFNOSUPPORT};
    }

    if (is_user && (type == Type::SEQPACKET || type == Type::RAW)) {
        if (type == Type::RAW && domain == Domain::INET && protocol == Protocol::ICMP) {
        } else {
            return {-1, Errno::INVAL};
        }
    }

    [[maybe_unused]] const bool unk_flag = (static_cast<u32>(type) & 0x20000000) != 0;
    UNIMPLEMENTED_IF_MSG(unk_flag, "Unknown flag in type");
    type = static_cast<Type>(static_cast<u32>(type) & ~0x20000000);

    if (Settings::values.airplane_mode.GetValue() && IsConnectionBased(type)) {
        LOG_ERROR(Service, "Airplane mode is enabled, cannot create socket");
        return {-1, Errno::NOTCONN};
    }

    std::shared_ptr<Network::SocketBase> socket;
    if (system.GetApplicationProcessProgramID() == MarioKartWorldProgramId &&
        domain == Domain::INET && type == Type::RAW && protocol == Protocol::ICMP) {
        socket = std::make_shared<Network::ProxySocket>();
    } else {
        socket = std::make_shared<Network::Socket>();
    }
    const auto initialize_error =
    socket->Initialize(Translate(domain), Translate(type), Translate(protocol));
    if (initialize_error != Network::Errno::SUCCESS) {
        return {-1, Translate(initialize_error)};
    }

    std::scoped_lock lock{file_descriptors_mutex};
    const s32 fd = FindFreeFileDescriptorHandle();
    if (fd < 0) {
        LOG_ERROR(Service, "No more file descriptors available");
        return {-1, Errno::MFILE};
    }

    file_descriptors[fd] = FileDescriptor{
        .socket = std::move(socket),
        .is_connection_based = IsConnectionBased(type),
        .domain = domain,
        .type = type,
        .protocol = protocol,
    };

    LOG_INFO(Service, "New socket fd={}", fd);

    return {fd, Errno::SUCCESS};
}

std::optional<std::pair<s32, Errno>> BSD_USA::PollImpl(HLERequestContext& ctx,
                                                       std::vector<u8>& write_buffer, s32 nfds,
                                                       s32 timeout) {
    using Outcome = std::pair<s32, Errno>;
    constexpr auto recheck_interval = std::chrono::milliseconds{50};
    constexpr PollEvents always_reported = PollEvents::Err | PollEvents::Hup | PollEvents::Nval;

    std::optional<SelectRequest> request = select_notifier->Take(ctx);
    if (!request) {
        LOG_DEBUG(Service, "called. nfds={} timeout={}", nfds, timeout);
        if (nfds <= 0) {
            return Outcome{-1, Errno::SUCCESS};
        }
        const size_t size = static_cast<size_t>(nfds) * sizeof(PollFD);
        const std::span<const u8> read_buffer = ctx.ReadBuffer();
        if (read_buffer.size() < size || write_buffer.size() < size) {
            return Outcome{-1, Errno::INVAL};
        }
        if (timeout < -1) {
            return Outcome{-1, Errno::INVAL};
        }
        request.emplace();
        request->pollfds.resize(static_cast<size_t>(nfds));
        std::memcpy(request->pollfds.data(), read_buffer.data(), size);
        if (timeout >= 0) {
            request->deadline = SelectClock::now() + std::chrono::milliseconds{timeout};
        }
    }
    std::vector<PollFD> fds = request->pollfds;

    SelectWait wait;
    bool recheck = false;
    std::vector<Network::PollFD> host_pollfds;
    std::vector<size_t> host_entries;
    std::vector<size_t> host_wait_entries;
    {
        std::scoped_lock lock{file_descriptors_mutex};
        for (size_t i = 0; i < fds.size(); ++i) {
            PollFD& pollfd = fds[i];
            pollfd.revents = PollEvents{};
            if (pollfd.fd < 0) {
                continue;
            }
            const FileDescriptor* const descriptor = FindOpenDescriptor(pollfd.fd);
            if (descriptor == nullptr) {
                LOG_TRACE(Service, "File descriptor handle={} is not open", pollfd.fd);
                pollfd.revents = PollEvents::Nval;
                continue;
            }
            const Network::PollEvents events = Translate(pollfd.events);
            SelectWait::Entry entry{
                .fd = pollfd.fd,
                .socket = descriptor->socket,
                .event_fd = descriptor->event_fd,
            };
            if (descriptor->event_fd) {
                const auto [version, readable, writable] = descriptor->event_fd->Readiness();
                entry.event_fd_version = version;
                Network::PollEvents revents{};
                if (readable) {
                    revents |= events & (Network::PollEvents::In | Network::PollEvents::RdNorm);
                }
                if (writable) {
                    revents |= events & Network::PollEvents::Out;
                }
                pollfd.revents = Translate(revents);
            } else if (const auto emulated = descriptor->socket->EmulatedPoll(events)) {
                entry.events = events;
                entry.emulated = true;
                pollfd.revents = Translate(*emulated);
            } else if (!descriptor->socket->IsOpened()) {
                LOG_TRACE(Service, "File descriptor handle={} has no host socket", pollfd.fd);
                pollfd.revents = PollEvents::Nval;
                continue;
            } else {
                entry.events = events;
                recheck |= False(events);
                host_entries.push_back(i);
                host_wait_entries.push_back(wait.entries.size());
                host_pollfds.push_back(Network::PollFD{
                    .socket = descriptor->socket.get(),
                    .events = events,
                    .revents = Network::PollEvents{},
                });
            }
            wait.entries.push_back(std::move(entry));
        }
        if (!host_pollfds.empty()) {
            const auto [polled, poll_errno] = Network::Poll(host_pollfds, 0);
            if (polled < 0) {
                return Outcome{-1, Network::SocketOperationsCancelled() ? Errno::INTR
                                                                         : Translate(poll_errno)};
            }
        }
    }
    for (size_t i = 0; i < host_pollfds.size(); ++i) {
        PollFD& pollfd = fds[host_entries[i]];
        const PollEvents reported = Translate(host_pollfds[i].revents);
        pollfd.revents = reported & (pollfd.events | always_reported);
        if (True(reported) && False(pollfd.revents)) {
            wait.entries[host_wait_entries[i]].events = Network::PollEvents{};
            recheck = true;
        }
    }

    const s32 count = static_cast<s32>(std::count_if(
        fds.begin(), fds.end(), [](const PollFD& pollfd) { return True(pollfd.revents); }));
    const auto now = SelectClock::now();
    if (count == 0 && now < request->deadline) {
        if (Network::SocketOperationsCancelled()) {
            return Outcome{-1, Errno::INTR};
        }
        if (recheck) {
            wait.recheck = now + recheck_interval;
        }
        if (!select_notifier->Defer(ctx, *request, wait)) {
            return Outcome{-1, Errno::INTR};
        }
        ctx.SetIsDeferred();
        return std::nullopt;
    }

    write_buffer.resize(fds.size() * sizeof(PollFD));
    std::memcpy(write_buffer.data(), fds.data(), write_buffer.size());
    return Outcome{count, Errno::SUCCESS};
}

std::optional<std::pair<s32, Errno>> BSD_USA::SelectImpl(const SelectRequest& request,
                                                         std::array<std::vector<u8>, 3>& ready_sets,
                                                         SelectWait& wait) {
    using Outcome = std::pair<s32, Errno>;
    constexpr size_t read_set = 0;
    constexpr size_t write_set = 1;
    constexpr size_t except_set = 2;

    constexpr Network::PollEvents read_events =
        Network::PollEvents::RdNorm | Network::PollEvents::Hup | Network::PollEvents::Err;
    constexpr Network::PollEvents write_events =
        Network::PollEvents::Out | Network::PollEvents::Hup | Network::PollEvents::Err;
    constexpr Network::PollEvents except_events =
        Network::PollEvents::Pri | Network::PollEvents::Err;
    constexpr auto recheck_interval = std::chrono::milliseconds{50};

    std::vector<std::array<bool, 3>> wanted;
    std::vector<std::array<bool, 3>> ready;
    std::vector<Network::PollFD> host_pollfds;
    std::vector<size_t> host_entries;
    wait.entries.clear();
    {
        std::scoped_lock lock{file_descriptors_mutex};
        for (size_t fd = 0; fd < request.nfds; ++fd) {
            std::array<bool, 3> asked{};
            for (size_t set = 0; set < asked.size(); ++set) {
                asked[set] = FdIsSet(request.fd_sets[set], fd);
            }
            if (asked == std::array<bool, 3>{}) {
                continue;
            }
            const FileDescriptor* const descriptor = FindOpenDescriptor(static_cast<s32>(fd));
            if (descriptor == nullptr) {
                LOG_DEBUG(Service, "File descriptor handle={} is not open", fd);
                return Outcome{-1, Errno::BADF};
            }
            SelectWait::Entry entry{
                .fd = static_cast<s32>(fd),
                .socket = descriptor->socket,
                .event_fd = descriptor->event_fd,
            };
            std::array<bool, 3> found{};
            if (descriptor->event_fd) {
                const auto [version, readable, writable] = descriptor->event_fd->Readiness();
                entry.event_fd_version = version;
                found = {asked[read_set] && readable, asked[write_set] && writable, false};
            } else {
                if (asked[read_set]) {
                    entry.events |= Network::PollEvents::RdNorm;
                }
                if (asked[write_set]) {
                    entry.events |= Network::PollEvents::Out;
                }
                if (asked[except_set]) {
                    entry.events |= Network::PollEvents::Pri;
                }
                if (const auto emulated = descriptor->socket->EmulatedPoll(entry.events)) {
                    entry.emulated = true;
                    found = {True(*emulated & Network::PollEvents::RdNorm),
                             True(*emulated & Network::PollEvents::Out),
                             True(*emulated & Network::PollEvents::Pri)};
                } else if (!descriptor->socket->IsOpened()) {
                    LOG_DEBUG(Service, "File descriptor handle={} has no host socket", fd);
                    return Outcome{-1, Errno::BADF};
                } else {
                    host_entries.push_back(wait.entries.size());
                    host_pollfds.push_back(Network::PollFD{
                        .socket = descriptor->socket.get(),
                        .events = entry.events,
                        .revents = Network::PollEvents{},
                    });
                }
            }
            wanted.push_back(asked);
            ready.push_back(found);
            wait.entries.push_back(std::move(entry));
        }
        if (!host_pollfds.empty()) {
            const auto [polled, poll_errno] = Network::Poll(host_pollfds, 0);
            if (polled < 0) {
                return Outcome{-1, Network::SocketOperationsCancelled() ? Errno::INTR
                                                                         : Translate(poll_errno)};
            }
        }
    }

    const auto now = SelectClock::now();
    wait.recheck = SelectClock::time_point::max();
    for (size_t i = 0; i < host_pollfds.size(); ++i) {
        const size_t index = host_entries[i];
        const Network::PollEvents revents = host_pollfds[i].revents;
        if (True(revents & Network::PollEvents::Nval)) {
            return Outcome{-1, Errno::BADF};
        }
        ready[index] = {wanted[index][read_set] && True(revents & read_events),
                        wanted[index][write_set] && True(revents & write_events),
                        wanted[index][except_set] && True(revents & except_events)};
        if (True(revents) && ready[index] == std::array<bool, 3>{}) {
            wait.entries[index].events = Network::PollEvents{};
            wait.recheck = now + recheck_interval;
        }
    }

    s32 count = 0;
    for (const std::array<bool, 3>& found : ready) {
        count += static_cast<s32>(std::count(found.begin(), found.end(), true));
    }
    if (count == 0 && now < request.deadline) {
        if (Network::SocketOperationsCancelled()) {
            return Outcome{-1, Errno::INTR};
        }
        return std::nullopt;
    }

    for (size_t set = 0; set < ready_sets.size(); ++set) {
        ready_sets[set].assign(request.fd_sets[set].size(), 0);
    }
    for (size_t index = 0; index < wait.entries.size(); ++index) {
        const size_t byte = static_cast<size_t>(wait.entries[index].fd) / 8;
        const u8 bit = static_cast<u8>(1U << (wait.entries[index].fd % 8));
        for (size_t set = 0; set < ready_sets.size(); ++set) {
            if (ready[index][set]) {
                ready_sets[set][byte] = static_cast<u8>(ready_sets[set][byte] | bit);
            }
        }
    }
    return Outcome{count, Errno::SUCCESS};
}

std::pair<s32, Errno> BSD_USA::AcceptImpl(s32 fd, std::vector<u8>& write_buffer) {
    auto descriptor = CopyDescriptor(fd);
    if (!descriptor) {
        return {-1, Errno::BADF};
    }

    auto [result, bsd_errno] = descriptor->socket->Accept();
    if (bsd_errno != Network::Errno::SUCCESS) {
        return {-1, Translate(bsd_errno)};
    }

    s32 new_fd;
    {
        std::scoped_lock lock{file_descriptors_mutex};
        new_fd = FindFreeFileDescriptorHandle();
        if (new_fd < 0) {
            LOG_ERROR(Service, "No more file descriptors available");
            return {-1, Errno::MFILE};
        }
        file_descriptors[new_fd] = FileDescriptor{
            .socket = std::move(result.socket),
            .is_connection_based = descriptor->is_connection_based,
            .domain = descriptor->domain,
            .type = descriptor->type,
            .protocol = descriptor->protocol,
            .receive_timeout = descriptor->receive_timeout,
            .send_timeout = descriptor->send_timeout,
        };
    }

    const SockAddrIn guest_addr_in = Translate(result.sockaddr_in);
    PutSockAddr(write_buffer, guest_addr_in);

    return {new_fd, Errno::SUCCESS};
}

Errno BSD_USA::BindImpl(s32 fd, std::span<const u8> addr) {
    const auto descriptor = CopyDescriptor(fd);
    if (!descriptor) {
        return Errno::BADF;
    }
    ASSERT(addr.size() >= 16);

    const auto addr_in = GetValue<SockAddrIn>(addr);
    const auto translated_addr = Translate(addr_in);
    auto socket = descriptor->socket;

    if (descriptor->domain == Domain::INET && descriptor->type == Type::DGRAM &&
        (descriptor->protocol == Protocol::IP || descriptor->protocol == Protocol::UDP) &&
        translated_addr.portno == 12345 && translated_addr.ip[0] != 127 &&
        descriptor->socket->GetFD() != static_cast<decltype(descriptor->socket->GetFD())>(-1) &&
        Network::GetRoomIPv4Address()) {
        auto proxy = std::make_shared<Network::ProxySocket>();
        const auto error =
            proxy->Initialize(Network::Domain::INET, Network::Type::DGRAM, Network::Protocol::UDP);
        if (error != Network::Errno::SUCCESS) {
            return Translate(error);
        }
        proxy->SetReuseAddr(descriptor->reuse_addr);
        proxy->SetReusePort(descriptor->reuse_port);
        proxy->SetBroadcast(descriptor->broadcast);
        proxy->SetRcvTimeo(descriptor->receive_timeout);
        proxy->SetSndTimeo(descriptor->send_timeout);
        proxy->SetNonBlock((descriptor->flags & Network::FLAG_O_NONBLOCK) != 0);
        {
            std::scoped_lock lock{file_descriptors_mutex};
            for (auto& entry : file_descriptors) {
                if (entry && entry->socket == descriptor->socket) {
                    entry->socket = proxy;
                }
            }
        }
        select_notifier->NotifyChange(descriptor->socket.get());
        descriptor->socket->Close();
        socket = std::move(proxy);
    }

    return Translate(socket->Bind(translated_addr));
}

Errno BSD_USA::ConnectImpl(s32 fd, std::span<const u8> addr) {
    const auto descriptor = CopyDescriptor(fd);
    if (!descriptor) {
        return Errno::BADF;
    }

    ASSERT(addr.size() >= 16);

    auto addr_in = GetValue<SockAddrIn>(addr);

    const Errno result = Translate(descriptor->socket->Connect(Translate(addr_in)));

    if (result == Errno::ISCONN) {
        LOG_DEBUG(Service, "returned ISCONN - socket already connected");
        return Errno::SUCCESS;
    }

    return result;
}

Errno BSD_USA::GetPeerNameImpl(s32 fd, std::vector<u8>& write_buffer) {
    const auto descriptor = CopyDescriptor(fd);
    if (!descriptor) {
        return Errno::BADF;
    }

    const auto [addr_in, bsd_errno] = descriptor->socket->GetPeerName();
    if (bsd_errno != Network::Errno::SUCCESS) {
        return Translate(bsd_errno);
    }
    PutSockAddr(write_buffer, Translate(addr_in));
    return Errno::SUCCESS;
}

Errno BSD_USA::GetSockNameImpl(s32 fd, std::vector<u8>& write_buffer) {
    const auto descriptor = CopyDescriptor(fd);
    if (!descriptor) {
        return Errno::BADF;
    }

    const auto [addr_in, bsd_errno] = descriptor->socket->GetSockName();
    if (bsd_errno != Network::Errno::SUCCESS) {
        return Translate(bsd_errno);
    }
    PutSockAddr(write_buffer, Translate(addr_in));
    return Errno::SUCCESS;
}

Errno BSD_USA::ListenImpl(s32 fd, s32 backlog) {
    const auto descriptor = CopyDescriptor(fd);
    if (!descriptor) {
        return Errno::BADF;
    }
    return Translate(descriptor->socket->Listen(backlog));
}

std::pair<s32, Errno> BSD_USA::FcntlImpl(s32 fd, FcntlCmd cmd, s32 arg) {
    const auto descriptor = CopyFileDescriptor(fd);
    if (!descriptor) {
        return {-1, Errno::BADF};
    }

    switch (cmd) {
    case FcntlCmd::GETFL:
        ASSERT(arg == 0);
        if (descriptor->event_fd) {
            return {descriptor->event_fd->status_flags.load(std::memory_order_relaxed),
                    Errno::SUCCESS};
        }
        return {descriptor->flags, Errno::SUCCESS};
    case FcntlCmd::SETFL: {
        if (descriptor->event_fd) {
            descriptor->event_fd->status_flags.store(arg, std::memory_order_relaxed);
            return {0, Errno::SUCCESS};
        }
        const bool enable = (arg & Network::FLAG_O_NONBLOCK) != 0;
        std::scoped_lock lock{file_descriptors_mutex};
        const Errno bsd_errno = Translate(descriptor->socket->SetNonBlock(enable));
        if (bsd_errno != Errno::SUCCESS) {
            return {-1, bsd_errno};
        }
        for (auto& entry : file_descriptors) {
            if (entry && entry->socket == descriptor->socket) {
                entry->flags = arg;
            }
        }
        return {0, Errno::SUCCESS};
    }
    default:
        UNIMPLEMENTED_MSG("Unimplemented cmd={}", cmd);
        return {-1, Errno::SUCCESS};
    }
}

Errno BSD_USA::GetSockOptImpl(s32 fd, u32 level, OptName optname, std::vector<u8>& optval) {
    const auto descriptor = CopyDescriptor(fd);
    if (!descriptor) {
        return Errno::BADF;
    }

    Network::SocketBase* const socket = descriptor->socket.get();

    const auto put_value = [&optval](const auto& value) {
        optval.resize((std::min)(optval.size(), sizeof(value)));
        PutValue(optval, value);
    };
    const auto put_flag = [&put_value](std::pair<bool, Network::Errno> result) {
        const auto [enabled, getsockopt_err] = result;
        if (getsockopt_err != Network::Errno::SUCCESS) {
            return Translate(getsockopt_err);
        }
        put_value(u32{enabled ? 1U : 0U});
        return Errno::SUCCESS;
    };

    if (level == static_cast<u32>(SocketLevel::TCP)) {
        switch (static_cast<TcpOptName>(optname)) {
        case TcpOptName::NODELAY:
            return put_flag(socket->GetNoDelay());
        default:
            UNIMPLEMENTED_MSG("Unimplemented TCP getsockopt optname={:#x}",
                              static_cast<u32>(optname));
            return Errno::SUCCESS;
        }
    }

    if (level != static_cast<u32>(SocketLevel::SOCKET)) {
        UNIMPLEMENTED_MSG("Unknown getsockopt level");
        return Errno::SUCCESS;
    }

    switch (optname) {
    case OptName::REUSEADDR:
        return put_flag(socket->GetReuseAddr());
    case OptName::ERROR_: {
        auto [pending_err, getsockopt_err] = socket->GetPendingError();
        if (getsockopt_err == Network::Errno::SUCCESS) {
            put_value(Translate(pending_err));
        }
        return Translate(getsockopt_err);
    }
    default:
        UNIMPLEMENTED_MSG("Unimplemented optname={}", optname);
        return Errno::SUCCESS;
    }
}

Errno BSD_USA::SetSockOptImpl(s32 fd, u32 level, OptName optname, std::span<const u8> optval) {
    auto descriptor = CopyDescriptor(fd);
    if (!descriptor) {
        return Errno::BADF;
    }

    Network::SocketBase* const socket = descriptor->socket.get();

    if (level == static_cast<u32>(SocketLevel::TCP) &&
        static_cast<TcpOptName>(optname) == TcpOptName::NODELAY) {
        if (optval.size() < sizeof(u32)) {
            return Errno::INVAL;
        }
        return Translate(socket->SetNoDelay(GetValue<u32>(optval) != 0));
    }

    if (level != static_cast<u32>(SocketLevel::SOCKET)) {
        LOG_WARNING(Service, "(STUBBED) setsockopt with level={}, optname={}", level, optname);
        return Errno::SUCCESS;
    }

    if (optname == OptName::LINGER) {
        if (optval.size() < sizeof(Linger)) {
            return Errno::INVAL;
        }
        auto linger = GetValue<Linger>(optval);
        ASSERT(linger.onoff == 0 || linger.onoff == 1);

        return Translate(socket->SetLinger(linger.onoff != 0, linger.linger));
    }

    if (optval.size() < sizeof(u32)) {
        return Errno::INVAL;
    }
    auto value = GetValue<u32>(optval);

    switch (optname) {
    case OptName::REUSEADDR:
        ASSERT(value == 0 || value == 1);
        descriptor->reuse_addr = value != 0;
        if (const auto error = Translate(socket->SetReuseAddr(descriptor->reuse_addr));
            error != Errno::SUCCESS) {
            return error;
        }
        break;
    case OptName::REUSEPORT:
        ASSERT(value == 0 || value == 1);
        descriptor->reuse_port = value != 0;
        if (const auto error = Translate(socket->SetReusePort(descriptor->reuse_port));
            error != Errno::SUCCESS) {
            const bool pending_room_socket =
                error == Errno::OPNOTSUPP &&
                system.GetApplicationProcessProgramID() == MarioKartWorldProgramId &&
                descriptor->domain == Domain::INET && descriptor->type == Type::DGRAM &&
                (descriptor->protocol == Protocol::IP || descriptor->protocol == Protocol::UDP) &&
                Network::GetRoomIPv4Address();
            if (!pending_room_socket) {
                return error;
            }
        }
        break;
    case OptName::KEEPALIVE:
        ASSERT(value == 0 || value == 1);
        return Translate(socket->SetKeepAlive(value != 0));
    case OptName::BROADCAST:
        ASSERT(value == 0 || value == 1);
        descriptor->broadcast = value != 0;
        if (const auto error = Translate(socket->SetBroadcast(descriptor->broadcast));
            error != Errno::SUCCESS) {
            return error;
        }
        break;
    case OptName::SNDBUF:
        return Translate(socket->SetSndBuf(value));
    case OptName::RCVBUF:
        return Translate(socket->SetRcvBuf(value));
    case OptName::SNDTIMEO:
    case OptName::RCVTIMEO: {
        if (optval.size() < 2 * sizeof(s64)) {
            return Errno::INVAL;
        }
        const s64 seconds = GetValue<s64>(optval);
        const s64 microseconds = GetValue<s64>(optval.subspan(sizeof(s64)));
        if (seconds < 0 || microseconds < 0 || microseconds >= 1'000'000) {
            return Errno::DOM;
        }
        constexpr s64 max_timeout_ms = (std::numeric_limits<u32>::max)();
        const u32 timeout_ms = static_cast<u32>(
            seconds >= max_timeout_ms / 1000
                ? max_timeout_ms
                : (std::min)(max_timeout_ms, seconds * 1000 + (microseconds + 999) / 1000));
        const bool receive = optname == OptName::RCVTIMEO;
        const Errno result =
            Translate(receive ? socket->SetRcvTimeo(timeout_ms) : socket->SetSndTimeo(timeout_ms));
        if (result == Errno::SUCCESS) {
            std::scoped_lock lock{file_descriptors_mutex};
            for (std::optional<FileDescriptor>& entry : file_descriptors) {
                if (entry && entry->socket == descriptor->socket) {
                    (receive ? entry->receive_timeout : entry->send_timeout) = timeout_ms;
                }
            }
        }
        return result;
    }
    case OptName::NOSIGPIPE:
        LOG_WARNING(Service, "(STUBBED) setting NOSIGPIPE to {}", value);
        return Errno::SUCCESS;
    default:
        UNIMPLEMENTED_MSG("Unimplemented optname={}", optname);
        return Errno::SUCCESS;
    }

    std::scoped_lock lock{file_descriptors_mutex};
    for (auto& entry : file_descriptors) {
        if (entry && entry->socket.get() == socket) {
            entry->reuse_addr = descriptor->reuse_addr;
            entry->reuse_port = descriptor->reuse_port;
            entry->broadcast = descriptor->broadcast;
        }
    }
    return Errno::SUCCESS;
}

Errno BSD_USA::ShutdownImpl(s32 fd, s32 how) {
    const auto descriptor = CopyDescriptor(fd);
    if (!descriptor) {
        return Errno::BADF;
    }
    const Network::ShutdownHow host_how = Translate(static_cast<ShutdownHow>(how));
    return Translate(descriptor->socket->Shutdown(host_how));
}

std::pair<s32, Errno> BSD_USA::RecvImpl(s32 fd, u32 flags, std::vector<u8>& message) {
    const auto descriptor = CopyDescriptor(fd);
    if (!descriptor) {
        return {-1, Errno::BADF};
    }

    return Translate(descriptor->socket->Recv(flags, message));
}

std::pair<s32, Errno> BSD_USA::RecvFromImpl(s32 fd, u32 flags, std::vector<u8>& message,
                                        std::vector<u8>& addr) {
    const auto descriptor = CopyDescriptor(fd);
    if (!descriptor) {
        return {-1, Errno::BADF};
    }

    Network::SockAddrIn addr_in{};
    Network::SockAddrIn* p_addr_in = nullptr;
    if (descriptor->is_connection_based) {
        addr.clear();
    } else {
        p_addr_in = &addr_in;
    }

    const auto [ret, bsd_errno] =
        Translate(descriptor->socket->RecvFrom(flags, message, p_addr_in));

    if (p_addr_in) {
        if (ret < 0) {
            addr.clear();
        } else {
            PutSockAddr(addr, Translate(addr_in));
        }
    }

    return {ret, bsd_errno};
}

std::pair<s32, Errno> BSD_USA::SendImpl(s32 fd, u32 flags, std::span<const u8> message) {
    const auto descriptor = CopyDescriptor(fd);
    if (!descriptor) {
        return {-1, Errno::BADF};
    }
    return Translate(descriptor->socket->Send(message, flags));
}

std::pair<s32, Errno> BSD_USA::SendToImpl(s32 fd, u32 flags, std::span<const u8> message,
                                      std::span<const u8> addr) {
    const auto descriptor = CopyDescriptor(fd);
    if (!descriptor) {
        return {-1, Errno::BADF};
    }

    Network::SockAddrIn addr_in;
    Network::SockAddrIn* p_addr_in = nullptr;
    if (!addr.empty()) {
        ASSERT(addr.size() >= 16);
        auto guest_addr_in = GetValue<SockAddrIn>(addr);
        addr_in = Translate(guest_addr_in);
        p_addr_in = &addr_in;
    }

    return Translate(descriptor->socket->SendTo(flags, message, p_addr_in));
}

std::optional<std::pair<s32, Errno>> BSD_USA::RecvMMsgImpl(HLERequestContext& ctx, s32 fd, u32 vlen,
                                                           u32 flags, s64 timeout_seconds,
                                                           s64 timeout_nanoseconds,
                                                           std::vector<u8>& messages) {
    std::optional<SelectRequest> retried = select_notifier->Take(ctx);
    if (vlen == 0) {
        return std::pair<s32, Errno>{0, Errno::SUCCESS};
    }
    if (timeout_seconds < 0 || timeout_nanoseconds < 0 || timeout_nanoseconds > 999'999'999) {
        return std::pair<s32, Errno>{-1, Errno::INVAL};
    }

    u32 received = retried ? retried->messages_done : 0;
    std::vector<u8> reply = retried ? std::move(retried->reply) : std::vector<u8>{};
    const auto finish = [&received, &reply, &messages](Errno bsd_errno) -> std::pair<s32, Errno> {
        if (received == 0) {
            return {-1, bsd_errno};
        }
        messages = std::move(reply);
        return {static_cast<s32>(received), Errno::SUCCESS};
    };

    u64 generation = 0;
    const auto descriptor = CopyFileDescriptor(fd, &generation);
    if (!descriptor || !descriptor->socket ||
        (retried && generation != retried->file_descriptor_generation)) {
        return finish(Errno::BADF);
    }

    using Network::FLAG_MSG_DONTWAIT;
    using Network::FLAG_MSG_PEEK;
    if ((flags & ~(FLAG_MSG_PEEK | FLAG_MSG_DONTWAIT | FLAG_MSG_WAITFORONE)) != 0) {
        LOG_WARNING(Service, "RecvMMsg flags={:#x} are not supported, fd={}", flags, fd);
        return finish(Errno::OPNOTSUPP);
    }

    struct Message {
        SerializedMessage fields;
        std::vector<std::span<u8>> iovs;
        size_t capacity = 0;
    };
    MessageParser parser{messages};
    if (!parser.Take(1)) {
        return finish(Errno::INVAL);
    }
    std::vector<Message> parsed;
    for (u32 index = 0; index < vlen; ++index) {
        Message& message = parsed.emplace_back();
        const auto fields = parser.TakeMessage(message.iovs);
        if (!fields) {
            return finish(Errno::INVAL);
        }
        message.fields = *fields;
        for (const std::span<u8> iov : message.iovs) {
            message.capacity += iov.size();
        }
    }

    if (reply.empty()) {
        reply.reserve(messages.size());
        reply.push_back(messages.front());
    }
    const auto append = [&reply](const void* bytes, size_t size) {
        const u8* const begin = static_cast<const u8*>(bytes);
        reply.insert(reply.end(), begin, begin + size);
    };

    const int receive_flags = static_cast<int>((flags & FLAG_MSG_PEEK) | FLAG_MSG_DONTWAIT);
    const bool blocking = IsBlocking(fd, *descriptor);
    std::vector<u8> scattered;
    const std::pair<s32, Errno> result = [&]() -> std::pair<s32, Errno> {
        for (; received < vlen; ++received) {
            const Message& message = parsed[received];
            std::span<u8> data;
            if (message.iovs.size() == 1) {
                data = message.iovs.front();
            } else {
                scattered.resize(message.capacity);
                data = scattered;
            }

            Network::SockAddrIn source{};
            u32 msg_flags = 0;
            const auto [ret, recv_errno] = Translate(descriptor->socket->RecvMsg(
                receive_flags, data, descriptor->is_connection_based ? nullptr : &source,
                msg_flags));
            if (ret < 0) {
                return {-1, recv_errno};
            }

            if (message.iovs.size() > 1) {
                size_t copied = 0;
                for (const std::span<u8> iov : message.iovs) {
                    if (copied == static_cast<size_t>(ret)) {
                        break;
                    }
                    const size_t count = (std::min)(iov.size(), static_cast<size_t>(ret) - copied);
                    std::memcpy(iov.data(), scattered.data() + copied, count);
                    copied += count;
                }
            }

            SockAddrIn guest_source{};
            u32 name_size = 0;
            if (!descriptor->is_connection_based) {
                guest_source = Translate(source);
                name_size = static_cast<u32>(
                    (std::min)(message.fields.name.size(), static_cast<size_t>(guest_source.len)));
            }
            append(&name_size, sizeof(name_size));
            append(&guest_source, name_size);

            const u32 iov_count = static_cast<u32>(message.iovs.size());
            append(&iov_count, sizeof(iov_count));
            for (const std::span<u8> iov : message.iovs) {
                const u64 iov_size = iov.size();
                append(&iov_size, sizeof(iov_size));
                append(iov.data(), iov.size());
            }

            const std::array<u32, 3> trailer{0, msg_flags, static_cast<u32>(ret)};
            append(trailer.data(), sizeof(trailer));
        }
        return {static_cast<s32>(received), Errno::SUCCESS};
    }();
    if (result.second != Errno::AGAIN) {
        return finish(result.second);
    }

    const bool timed = timeout_seconds != 0 || timeout_nanoseconds != 0;
    const bool socket_waits = blocking && (flags & FLAG_MSG_DONTWAIT) == 0;
    const bool may_wait =
        received == 0 ? timed || socket_waits : socket_waits && (flags & FLAG_MSG_WAITFORONE) == 0;
    if (!may_wait) {
        return finish(Errno::AGAIN);
    }
    SelectClock::time_point deadline;
    if (retried && retried->messages_done == received) {
        deadline = retried->deadline;
    } else if (received == 0 && timed) {
        const auto now = SelectClock::now();
        const auto max_seconds =
            std::chrono::duration_cast<std::chrono::seconds>(SelectClock::time_point::max() - now)
                                     .count() -
                                 1;
        deadline = timeout_seconds >= max_seconds
                       ? SelectClock::time_point::max()
                       : now + std::chrono::duration_cast<SelectClock::duration>(
                                   std::chrono::seconds{timeout_seconds} +
                                   std::chrono::nanoseconds{timeout_nanoseconds});
    } else {
        deadline = TimeoutDeadline(descriptor->receive_timeout);
    }
    if (SelectClock::now() >= deadline) {
        if (received == 0 && timed) {
            return std::pair<s32, Errno>{0, Errno::SUCCESS};
        }
        return finish(Errno::AGAIN);
    }
    SelectRequest request{
        .deadline = deadline,
        .messages_done = received,
        .reply = std::move(reply),
    };
    if (!DeferSocketWait(ctx, fd, *descriptor, generation, false, request)) {
        reply = std::move(request.reply);
        return finish(Errno::INTR);
    }
    return std::nullopt;
}

std::optional<std::pair<s32, Errno>> BSD_USA::SendMMsgImpl(HLERequestContext& ctx, s32 fd, u32 vlen,
                                                           u32 flags, std::vector<u8>& messages) {
    const std::optional<SelectRequest> retried = select_notifier->Take(ctx);
    if (vlen == 0) {
        return std::pair<s32, Errno>{0, Errno::SUCCESS};
    }
    const u32 done = retried ? retried->messages_done : 0;
    size_t offset = retried ? retried->message_offset : 0;

    u64 generation = 0;
    const auto descriptor = CopyFileDescriptor(fd, &generation);
    const bool closed = !descriptor || !descriptor->socket ||
                        (retried && generation != retried->file_descriptor_generation);
    if (closed && done == 0) {
        return std::pair<s32, Errno>{-1, Errno::BADF};
    }

    using Network::FLAG_MSG_DONTWAIT;
    if ((flags & ~(FLAG_MSG_DONTWAIT | FLAG_MSG_NOSIGNAL)) != 0) {
        LOG_WARNING(Service, "SendMMsg flags={:#x} are not supported, fd={}", flags, fd);
        return std::pair<s32, Errno>{-1, Errno::OPNOTSUPP};
    }

    u32 sent = 0;
    const auto fail = [&sent](Errno bsd_errno) -> std::pair<s32, Errno> {
        if (sent > 0) {
            return {static_cast<s32>(sent), Errno::SUCCESS};
        }
        return {-1, bsd_errno};
    };

    MessageParser parser{messages};
    if (!parser.Take(1)) {
        return fail(Errno::INVAL);
    }
    std::vector<std::span<u8>> iovs;
    for (; sent < done; ++sent) {
        const auto fields = parser.TakeMessage(iovs);
        if (!fields) {
            return fail(Errno::INVAL);
        }
        size_t size = 0;
        for (const std::span<u8> iov : iovs) {
            size += iov.size();
        }
        PutValue(fields->msg_len, static_cast<u32>(size));
    }
    if (closed) {
        return fail(Errno::BADF);
    }

    const auto check = [](const SerializedMessage& message) {
        if (!message.control.empty()) {
            return Errno::OPNOTSUPP;
        }
        if (message.name.empty()) {
            return Errno::SUCCESS;
        }
        if (message.name.size() < 16 || message.name.size() > sizeof(SockAddrIn)) {
            return Errno::INVAL;
        }
        if (static_cast<Domain>(GetValue<SockAddrIn>(message.name).family) != Domain::INET) {
            return Errno::AFNOSUPPORT;
        }
        return Errno::SUCCESS;
    };

    const bool blocking = IsBlocking(fd, *descriptor);
    std::vector<u8> gathered;
    std::span<u8> msg_len;
    const std::pair<s32, Errno> result = [&]() -> std::pair<s32, Errno> {
        for (; sent < vlen; ++sent, offset = 0) {
            const auto fields = parser.TakeMessage(iovs);
            if (!fields) {
                return {-1, Errno::INVAL};
            }
            if (const Errno check_errno = check(*fields); check_errno != Errno::SUCCESS) {
                if (check_errno == Errno::OPNOTSUPP) {
                    LOG_WARNING(Service, "SendMMsg control data is not supported, fd={} size={}",
                                fd, fields->control.size());
                }
                return {-1, check_errno};
            }
            msg_len = fields->msg_len;

            std::span<const u8> data;
            if (iovs.size() == 1) {
                data = iovs.front();
            } else {
                gathered.clear();
                for (const std::span<u8> iov : iovs) {
                    gathered.insert(gathered.end(), iov.begin(), iov.end());
                }
                data = gathered;
            }
            offset = (std::min)(offset, data.size());
            const std::span<const u8> rest = data.subspan(offset);
            const auto [ret, send_errno] = [&] {
                if (fields->name.empty()) {
                    return Translate(descriptor->socket->Send(rest, FLAG_MSG_DONTWAIT));
                }
                const Network::SockAddrIn addr_in = Translate(GetValue<SockAddrIn>(fields->name));
                return Translate(descriptor->socket->SendTo(FLAG_MSG_DONTWAIT, rest, &addr_in));
            }();
            if (ret < 0) {
                return {-1, send_errno};
            }
            offset += static_cast<size_t>(ret);
            PutValue(msg_len, static_cast<u32>(offset));
            if (offset < data.size()) {
                if (ret > 0 && descriptor->is_connection_based) {
                    return {-1, Errno::AGAIN};
                }
                ++sent;
                return {static_cast<s32>(sent), Errno::SUCCESS};
            }
        }
        return {static_cast<s32>(sent), Errno::SUCCESS};
    }();
    if (result.second != Errno::AGAIN) {
        return result.second == Errno::SUCCESS ? result : fail(result.second);
    }

    const auto end_wait = [&](Errno bsd_errno) -> std::pair<s32, Errno> {
        if (offset > 0) {
            PutValue(msg_len, static_cast<u32>(offset));
            ++sent;
        }
        return fail(bsd_errno);
    };
    if (!blocking || (flags & FLAG_MSG_DONTWAIT) != 0) {
        return end_wait(Errno::AGAIN);
    }
    const SelectClock::time_point deadline =
        retried && retried->messages_done == sent && retried->message_offset == offset
            ? retried->deadline
            : TimeoutDeadline(descriptor->send_timeout);
    if (SelectClock::now() >= deadline) {
        return end_wait(Errno::AGAIN);
    }
    SelectRequest request{
        .deadline = deadline,
        .messages_done = sent,
        .message_offset = offset,
    };
    if (!DeferSocketWait(ctx, fd, *descriptor, generation, true, request)) {
        return end_wait(Errno::INTR);
    }
    return std::nullopt;
}

template <typename Operation>
std::optional<std::pair<s32, Errno>> BSD_USA::EventFdIoImpl(HLERequestContext& ctx, s32 fd,
                                                            const FileDescriptor& descriptor,
                                                            u64 generation, Operation operation) {
    u64 blocked_version = 0;
    const std::pair<s32, Errno> result = operation(blocked_version);
    if (result.second == Errno::SUCCESS) {
        select_notifier->NotifyChange();
        return result;
    }
    if (result.second != Errno::AGAIN || descriptor.event_fd->IsNonBlocking()) {
        return result;
    }
    SelectRequest request{
        .file_descriptor_generation = generation,
    };
    SelectWait wait{
        .entries = {SelectWait::Entry{
            .fd = fd,
            .socket = descriptor.socket,
            .event_fd = descriptor.event_fd,
            .event_fd_version = blocked_version,
            .generation = generation,
        }},
    };
    if (!select_notifier->Defer(ctx, request, wait)) {
        return std::pair<s32, Errno>{-1, Errno::INTR};
    }
    ctx.SetIsDeferred();
    return std::nullopt;
}

std::optional<std::pair<s32, Errno>> BSD_USA::ReadImpl(HLERequestContext& ctx, s32 fd,
                                                       std::vector<u8>& message) {
    const std::optional<SelectRequest> retried = select_notifier->Take(ctx);
    u64 generation = 0;
    const auto descriptor = CopyFileDescriptor(fd, &generation);
    if (!descriptor || (retried && generation != retried->file_descriptor_generation)) {
        return std::pair<s32, Errno>{-1, Errno::BADF};
    }
    if (descriptor->event_fd) {
        return EventFdIoImpl(ctx, fd, *descriptor, generation, [&](u64& blocked_version) {
            return descriptor->event_fd->Read(message, blocked_version);
        });
    }
    const bool blocking = IsBlocking(fd, *descriptor);
    const std::pair<s32, Errno> result =
        Translate(descriptor->socket->Recv(Network::FLAG_MSG_DONTWAIT, message));
    if (!blocking || result.second != Errno::AGAIN) {
        return result;
    }
    SelectRequest request{
        .deadline = retried ? retried->deadline : TimeoutDeadline(descriptor->receive_timeout),
    };
    if (SelectClock::now() >= request.deadline) {
        return result;
    }
    if (!DeferSocketWait(ctx, fd, *descriptor, generation, false, request)) {
        return std::pair<s32, Errno>{-1, Errno::INTR};
    }
    return std::nullopt;
}

std::optional<std::pair<s32, Errno>> BSD_USA::WriteImpl(HLERequestContext& ctx, s32 fd,
                                                        std::span<const u8> message) {
    const std::optional<SelectRequest> retried = select_notifier->Take(ctx);
    u64 generation = 0;
    const auto descriptor = CopyFileDescriptor(fd, &generation);
    if (!descriptor || (retried && generation != retried->file_descriptor_generation)) {
        return std::pair<s32, Errno>{-1, Errno::BADF};
    }
    if (descriptor->event_fd) {
        return EventFdIoImpl(ctx, fd, *descriptor, generation, [&](u64& blocked_version) {
            return descriptor->event_fd->Write(message, blocked_version);
        });
    }
    return Translate(descriptor->socket->Send(message, 0));
}

std::pair<s32, Errno> BSD_USA::EventFdImpl(u64 initval, u32 flags) {
    if (initval > EventFdState::MAX_COUNTER) {
        return {-1, Errno::INVAL};
    }
    constexpr u32 known_flags = EventFdState::FLAG_SEMAPHORE | EventFdState::FLAG_NONBLOCK;
    if ((flags & ~known_flags) != 0) {
        LOG_WARNING(Service, "Ignoring unknown eventfd flags={:#x}", flags & ~known_flags);
    }

    auto state = std::make_shared<EventFdState>();
    state->counter = initval;
    state->semaphore = (flags & EventFdState::FLAG_SEMAPHORE) != 0;
    if ((flags & EventFdState::FLAG_NONBLOCK) != 0) {
        state->status_flags.store(static_cast<s32>(Network::FLAG_O_NONBLOCK),
                                  std::memory_order_relaxed);
    }

    std::scoped_lock lock{file_descriptors_mutex};
    const s32 fd = FindFreeFileDescriptorHandle();
    if (fd < 0) {
        LOG_ERROR(Service, "No more file descriptors available");
        return {-1, Errno::MFILE};
    }
    file_descriptors[fd] = FileDescriptor{
        .event_fd = std::move(state),
    };

    LOG_INFO(Service, "New eventfd fd={}", fd);
    return {fd, Errno::SUCCESS};
}

Errno BSD_USA::CloseImpl(s32 fd) {
    FileDescriptor descriptor;
    bool event_fd_shared = false;
    {
        std::scoped_lock lock{file_descriptors_mutex};
        if (!IsFileDescriptorValid(fd)) {
            return Errno::BADF;
        }
        descriptor = std::move(*file_descriptors[fd]);
        file_descriptors[fd].reset();
        ++file_descriptor_generations[fd];
        if (descriptor.event_fd) {
            descriptor.event_fd->DescriptorClosed();
        }
        for (std::optional<FileDescriptor>& other : file_descriptors) {
            if (!other) {
                continue;
            }
            if (descriptor.event_fd) {
                event_fd_shared |= other->event_fd == descriptor.event_fd;
            } else if (descriptor.socket && other->socket == descriptor.socket) {
                other->socket_closed = true;
            }
        }
    }

    if (descriptor.event_fd) {
        LOG_INFO(Service, "Close eventfd fd={}", fd);
        select_notifier->NotifyChange();
        if (!event_fd_shared) {
            descriptor.event_fd->Close();
        }
        return Errno::SUCCESS;
    }
    if (!descriptor.socket) {
        LOG_WARNING(Service, "Close fd={}, which had no socket", fd);
        return Errno::SUCCESS;
    }

    LOG_INFO(Service, "Close socket fd={}", fd);
    select_notifier->NotifyChange(descriptor.socket.get());
    if (descriptor.socket_closed) {
        return Errno::SUCCESS;
    }
    return Translate(descriptor.socket->Close());
}

std::variant<s32, Errno> BSD_USA::DuplicateSocketImpl(s32 fd) {
    std::scoped_lock lock{file_descriptors_mutex};
    const FileDescriptor* const descriptor = FindOpenDescriptor(fd);
    if (descriptor == nullptr) {
        return Errno::BADF;
    }

    const s32 new_fd = FindFreeFileDescriptorHandle();
    if (new_fd < 0) {
        LOG_ERROR(Service, "No more file descriptors available");
        return Errno::MFILE;
    }

    file_descriptors[new_fd] = *descriptor;
    return new_fd;
}

std::optional<std::shared_ptr<Network::SocketBase>> BSD_USA::GetSocket(s32 fd) {
    if (auto descriptor = CopyDescriptor(fd)) {
        return std::move(descriptor->socket);
    }
    return std::nullopt;
}

const BSD_USA::FileDescriptor* BSD_USA::FindOpenDescriptor(s32 fd) noexcept {
    if (fd < 0 || fd >= static_cast<s32>(MAX_FD) || !file_descriptors[fd]) {
        return nullptr;
    }
    const FileDescriptor& descriptor = *file_descriptors[fd];
    const bool open = descriptor.event_fd || (descriptor.socket && !descriptor.socket_closed);
    return open ? &descriptor : nullptr;
}

std::optional<BSD_USA::FileDescriptor> BSD_USA::CopyFileDescriptor(s32 fd, u64* generation) {
    std::scoped_lock lock{file_descriptors_mutex};
    if (!IsFileDescriptorValid(fd)) {
        return std::nullopt;
    }
    const FileDescriptor* const descriptor = FindOpenDescriptor(fd);
    if (descriptor == nullptr) {
        LOG_WARNING(Service, "File descriptor handle={} is not open", fd);
        return std::nullopt;
    }
    if (generation != nullptr) {
        *generation = file_descriptor_generations[fd];
    }
    return *descriptor;
}

std::optional<BSD_USA::FileDescriptor> BSD_USA::CopyDescriptor(s32 fd) {
    auto descriptor = CopyFileDescriptor(fd);
    if (descriptor && !descriptor->socket) {
        LOG_ERROR(Service, "File descriptor handle={} is an eventfd, not a socket", fd);
        return std::nullopt;
    }
    return descriptor;
}

s32 BSD_USA::FindFreeFileDescriptorHandle() noexcept {
    for (s32 fd = 0; fd < static_cast<s32>(file_descriptors.size()); ++fd) {
        if (!file_descriptors[fd]) {
            return fd;
        }
    }
    return -1;
}

bool BSD_USA::IsBlocking(s32 fd, const FileDescriptor& descriptor) {
    std::scoped_lock lock{file_descriptors_mutex};
    const auto& entry = file_descriptors[fd];
    const s32 current_flags =
        entry && entry->socket == descriptor.socket ? entry->flags : descriptor.flags;
    return (current_flags & Network::FLAG_O_NONBLOCK) == 0;
}

bool BSD_USA::IsFileDescriptorValid(s32 fd) const noexcept {
    if (fd >= static_cast<s32>(MAX_FD) || fd < 0) {
        LOG_ERROR(Service, "Invalid file descriptor handle={}", fd);
        return false;
    }
    if (!file_descriptors[fd]) {
        LOG_ERROR(Service, "File descriptor handle={} is not allocated", fd);
        return false;
    }
    return true;
}

void BSD_USA::BuildErrnoResponse(HLERequestContext& ctx, Errno bsd_errno) const noexcept {
    IPC::ResponseBuilder rb{ctx, 4};

    rb.Push(ResultSuccess);
    rb.Push<s32>(bsd_errno == Errno::SUCCESS ? 0 : -1);
    rb.PushEnum(bsd_errno);
}

bool BSD_USA::OnProxyPacketReceived(const Network::ProxyPacket& packet) {
    std::array<std::shared_ptr<Network::SocketBase>, MAX_FD> sockets{};
    size_t num_sockets = 0;
    {
        std::scoped_lock lock{file_descriptors_mutex};
        for (const auto& descriptor : file_descriptors) {
            if (!descriptor.has_value() || !descriptor->socket) {
                continue;
            }
            const auto sockets_end = sockets.begin() + num_sockets;
            if (std::find(sockets.begin(), sockets_end, descriptor->socket) == sockets_end &&
                descriptor->socket->AcceptsProxyPacket(packet)) {
                sockets[num_sockets++] = descriptor->socket;
            }
        }
    }
    if (num_sockets == 0) {
        return false;
    }

    auto data = Common::Compression::TryDecompressDataZSTD(packet.data, MAX_ROOM_PACKET_SIZE);
    if (!data) {
        LOG_WARNING(Service, "Dropped a room packet with an invalid or oversized payload");
        return false;
    }
    const Network::ProxyPacket decompressed{
        .local_endpoint = packet.local_endpoint,
        .remote_endpoint = packet.remote_endpoint,
        .protocol = packet.protocol,
        .broadcast = packet.broadcast,
        .data = std::move(*data),
    };
    for (size_t i = 0; i < num_sockets; ++i) {
        sockets[i]->HandleProxyPacket(decompressed);
    }
    return true;
}

BSD_USA::BSD_USA(Core::System& system_, const char* name, bool is_user_,
                 std::shared_ptr<SelectNotifier> select_notifier_)
    : ServiceFramework{system_, name}, select_notifier{std::move(select_notifier_)},
      is_user{is_user_} {
    // clang-format off
    static const FunctionInfo functions[] = {
        {0, &BSD_USA::RegisterClient, "RegisterClient"},
        {1, &BSD_USA::StartMonitoring, "StartMonitoring"},
        {2, &BSD_USA::Socket, "Socket"},
        {3, &BSD_USA::SocketExempt, "SocketExempt"},
        {4, &BSD_USA::StubReplyZeroed, "Open"},
        {5, &BSD_USA::Select, "Select"},
        {6, &BSD_USA::Poll, "Poll"},
        {7, &BSD_USA::StubReplyZeroed, "Sysctl"},
        {8, &BSD_USA::Recv, "Recv"},
        {9, &BSD_USA::RecvFrom, "RecvFrom"},
        {10, &BSD_USA::Send, "Send"},
        {11, &BSD_USA::SendTo, "SendTo"},
        {12, &BSD_USA::Accept, "Accept"},
        {13, &BSD_USA::Bind, "Bind"},
        {14, &BSD_USA::Connect, "Connect"},
        {15, &BSD_USA::GetPeerName, "GetPeerName"},
        {16, &BSD_USA::GetSockName, "GetSockName"},
        {17, &BSD_USA::GetSockOpt, "GetSockOpt"},
        {18, &BSD_USA::Listen, "Listen"},
        {19, &BSD_USA::StubReplyZeroed, "Ioctl"},
        {20, &BSD_USA::Fcntl, "Fcntl"},
        {21, &BSD_USA::SetSockOpt, "SetSockOpt"},
        {22, &BSD_USA::Shutdown, "Shutdown"},
        {23, &BSD_USA::StubReplyZeroed, "ShutdownAllSockets"},
        {24, &BSD_USA::Write, "Write"},
        {25, &BSD_USA::Read, "Read"},
        {26, &BSD_USA::Close, "Close"},
        {27, &BSD_USA::DuplicateSocket, "DuplicateSocket"},
        {28, &BSD_USA::StubReplyZeroed, "GetResourceStatistics"},
        {29, &BSD_USA::RecvMMsg, "RecvMMsg"},
        {30, &BSD_USA::SendMMsg, "SendMMsg"},
        {31, &BSD_USA::EventFd, "EventFd"},
        {32, &BSD_USA::StubReplyZeroed, "RegisterResourceStatisticsName"},
        {33, &BSD_USA::StubReplyZeroed, "RegisterClientShared"},
        {34, &BSD_USA::StubReplyZeroed, "GetSocketStatistics"},
        {35, &BSD_USA::StubReplyZeroed, "NifIoctl"},
        {36, &BSD_USA::RegisterClient, "RegisterClientSwitch2"},
        {37, &BSD_USA::StubReplyZeroed, "Unknown37"},
        {38, &BSD_USA::StubReplyZeroed, "Unknown38"},
        {39, &BSD_USA::StubReplyZeroed, "Unknown39"},
        {40, &BSD_USA::StubReplyZeroed, "Unknown40"},
        {41, &BSD_USA::StubReplyEvent, "Unknown41"},
        {42, &BSD_USA::StubReplyZeroed, "Unknown42"},
        {43, &BSD_USA::StubReplyZeroed, "Unknown43"},
        {200, &BSD_USA::StubReplyZeroed, "SetThreadCoreMask"},
        {201, &BSD_USA::StubReplyZeroed, "GetThreadCoreMask"},
        {44, &BSD_USA::StubReplyZeroed, "Unknown44"},
    };
    // clang-format on

    RegisterHandlers(functions);

    std::scoped_lock lock{proxy_binding_mutex};
    if (proxy_binding_count++ != 0) {
        return;
    }
    if (auto room_member = Network::GetRoomMember().lock()) {
        proxy_packet_received = room_member->BindOnProxyPacketReceived(
            [notifier = select_notifier.get()](const Network::ProxyPacket& packet) {
                if (OnProxyPacketReceived(packet)) {
                    notifier->NotifyChange();
                }
            });
    } else {
        LOG_ERROR(Service, "Network isn't initialized");
    }
}

BSD_USA::~BSD_USA() {
    std::scoped_lock lock{proxy_binding_mutex};
    if (--proxy_binding_count != 0) {
        return;
    }
    if (auto room_member = Network::GetRoomMember().lock()) {
        room_member->Unbind(proxy_packet_received);
    }
    proxy_packet_received.reset();
}

std::unique_lock<std::mutex> BSD_USA::LockService() noexcept {
    return {};
}

BSDCFG::BSDCFG(Core::System& system_, const char* name) : ServiceFramework{system_, name} {
    // clang-format off
    static const FunctionInfo functions[] = {
        {0, &BSDCFG::StubReplyZeroed, "SetIfUp"},
        {1, &BSDCFG::StubReplyZeroed, "SetIfUpWithEvent"},
        {2, &BSDCFG::StubReplyZeroed, "CancelIf"},
        {3, &BSDCFG::StubReplyZeroed, "SetIfDown"},
        {4, &BSDCFG::StubReplyZeroed, "GetIfState"},
        {5, &BSDCFG::StubReplyZeroed, "DhcpRenew"},
        {6, &BSDCFG::StubReplyZeroed, "AddStaticArpEntry"},
        {7, &BSDCFG::StubReplyZeroed, "RemoveArpEntry"},
        {8, &BSDCFG::StubReplyZeroed, "LookupArpEntry"},
        {9, &BSDCFG::StubReplyZeroed, "LookupArpEntry2"},
        {10, &BSDCFG::StubReplyZeroed, "ClearArpEntries"},
        {11, &BSDCFG::StubReplyZeroed, "ClearArpEntries2"},
        {12, &BSDCFG::StubReplyZeroed, "PrintArpEntries"},
        {13, &BSDCFG::StubReplyZeroed, "Unknown13"},
        {14, &BSDCFG::StubReplyZeroed, "Unknown14"},
        {15, &BSDCFG::StubReplyZeroed, "Unknown15"},
        {16, &BSDCFG::StubReplyZeroed, "Unknown16"},
        {100, &BSDCFG::StubReplyZeroed, "Unknown100"},
        {101, &BSDCFG::StubReplyZeroed, "Unknown101"},
        {102, &BSDCFG::StubReplyZeroed, "Unknown102"},
        {103, &BSDCFG::StubReplyZeroed, "Unknown103"},
        {104, &BSDCFG::StubReplyZeroed, "Unknown104"},
    };
    // clang-format on

    RegisterHandlers(functions);
}

BSDCFG::~BSDCFG() = default;

BSD_NU::BSD_NU(Core::System& system_) : ServiceFramework{system_, "bsd:nu"} {
    // clang-format off
    static const FunctionInfo functions[] = {
        {0, nullptr, "CreateUserService"},
    };
    // clang-format on
    RegisterHandlers(functions);
}

BSD_NU::~BSD_NU() = default;

}
