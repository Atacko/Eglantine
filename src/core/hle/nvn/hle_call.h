// SPDX-FileCopyrightText: Copyright 2026 Vortex727 (FUKKO)
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <atomic>
#include <chrono>
#include <cstring>
#include <functional>
#include <initializer_list>
#include <map>
#include <memory>
#include <mutex>
#include <source_location>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>

#include "common/common_types.h"
#include "core/hle/kernel/svc_types.h"
#include "core/hle/nvn/aapcs64.h"
#include "core/hle/nvn/bridge.h"
#include "core/hle/nvn/sdk_device_info.h"
#include "core/hle/nvn/sdk_dlss_layout.h"
#include "video_core/nvn/guest_memory.h"
#include "video_core/nvn/recorder.h"

namespace Core {
class System;
}

namespace Core::NvnHle::Hle {

class Runtime;

struct DeviceState {
    std::atomic<s32> window_origin_mode{0};
    std::atomic<s32> depth_mode{0};
    std::atomic<u32> flags{0};
    std::atomic<u32> sdk_proc_names{0};
    std::atomic<s32> sdk_api_minor{-1};
    static constexpr s32 NewestKnownOlderApiMinor = 30;
    std::atomic<u32> buffer_pool_offset{0};
    std::atomic<bool> texture_zero_null_handle{false};

    [[nodiscard]] bool OlderSdk() const {
        const s32 minor = sdk_api_minor.load(std::memory_order_relaxed);
        if (minor >= 0) {
            return minor < NewestKnownOlderApiMinor;
        }
        const u32 names = sdk_proc_names.load(std::memory_order_relaxed);
        return names != 0 && names < 726;
    }

    void SetSdkInfo(std::shared_ptr<const SdkDeviceInfo> info) {
        const std::optional<s32> minor = info ? info->Get(1) : std::nullopt;
        sdk_api_minor.store(minor.value_or(-1), std::memory_order_relaxed);
        std::scoped_lock lock{sdk_info_mutex};
        sdk_info = std::move(info);
    }
    [[nodiscard]] std::shared_ptr<const SdkDeviceInfo> SdkInfo() const {
        std::scoped_lock lock{sdk_info_mutex};
        return sdk_info;
    }

    void SetDlssLayout(const DlssLayout& layout) {
        std::scoped_lock lock{sdk_info_mutex};
        dlss_layout = layout;
    }
    [[nodiscard]] DlssLayout GetDlssLayout() const {
        std::scoped_lock lock{sdk_info_mutex};
        return dlss_layout;
    }

private:
    mutable std::mutex sdk_info_mutex;
    std::shared_ptr<const SdkDeviceInfo> sdk_info;
    DlssLayout dlss_layout{NewestDlssLayout()};
};

class Call {
public:
    Call(Runtime& runtime, Core::System* system, Kernel::Svc::ThreadContext& ctx,
         VideoCommon::Nvn::GuestMemory& memory, VideoCommon::Nvn::Recorder& recorder);

    Runtime& runtime;
    Core::System* const system;
    Kernel::Svc::ThreadContext& ctx;
    VideoCommon::Nvn::GuestMemory& mem;
    VideoCommon::Nvn::Recorder& rec;
    Aapcs64::ArgCursor args;
    Aapcs64::ReturnWriter ret;

    template <typename T>
    [[nodiscard]] T Load(u64 va) {
        static_assert(std::is_trivially_copyable_v<T>);
        T value{};
        mem.Read(va, &value, sizeof(T));
        return value;
    }
    template <typename T>
    bool Store(u64 va, const T& value) {
        static_assert(std::is_trivially_copyable_v<T>);
        return mem.Write(va, &value, sizeof(T));
    }
    bool Zero(u64 va, size_t size);
    [[nodiscard]] std::string ReadString(u64 va, size_t max_length);

    u64 CallNvn(std::string_view name, std::initializer_list<u64> int_args);

    bool WaitUntil(const std::function<bool()>& ready, std::chrono::nanoseconds timeout,
                   std::source_location where = std::source_location::current());
};

using Handler = void (*)(Call&);

void NoteMappedRangeWritten(Call& c, u64 address, u64 size);
void InvalidateMappedRange(Call& c, u64 address, u64 size);

class Registry {
public:
    template <VideoCommon::Nvn::ScalarCommand Command>
    static bool Record(VideoCommon::Nvn::Recorder& recorder, u64& command_buffer,
                       const std::array<u64, 4>& args) {
        return recorder.TryRecordScalar(Command, command_buffer, args);
    }

    explicit Registry(Bridge* nvn_bridge) : bridge{nvn_bridge} {}

    template <Handler H>
    void Add(std::string_view name) {
        AddImpl(name, H, &Invoke<H>);
    }
    template <Handler H>
    void Add(std::string_view name, ScalarFn scalar) {
        AddImpl(name, H, &Invoke<H>, scalar);
    }
    template <Handler H, const auto& Code>
    void AddGuest(std::string_view name) {
        static_assert(sizeof(Code) % Thunk::SlotBytes == 0);
        AddImpl(name, H, &Invoke<H>, nullptr, Code);
    }
    template <Handler H>
    void AddNv(std::string_view mangled_name) {
        AddNvImpl(mangled_name, H, &Invoke<H>, false);
    }
    template <Handler H>
    void ObserveNv(std::string_view mangled_name) {
        AddNvImpl(mangled_name, H, &InvokeObserver<H>, true);
    }

    [[nodiscard]] static Handler Find(std::string_view name);

    [[nodiscard]] const std::map<std::string, Handler, std::less<>>& Handlers() const {
        return handlers;
    }
    [[nodiscard]] size_t Count() const {
        return handlers.size();
    }
    [[nodiscard]] size_t Rejected() const {
        return rejected;
    }

private:
    template <Handler H>
    static void Invoke(Core::System& system, Kernel::Svc::ThreadContext& ctx) {
        Dispatch(system, ctx, H, false);
    }
    template <Handler H>
    static void InvokeObserver(Core::System& system, Kernel::Svc::ThreadContext& ctx) {
        Dispatch(system, ctx, H, true);
    }
    static void Dispatch(Core::System& system, Kernel::Svc::ThreadContext& ctx, Handler handler,
                         bool observer);
    void AddImpl(std::string_view name, Handler handler, HleFn bridge_fn);
    void AddImpl(std::string_view name, Handler handler, HleFn bridge_fn,
                 ScalarFn scalar, std::span<const u32> guest_code = {});
    void AddNvImpl(std::string_view name, Handler handler, HleFn bridge_fn, bool observer);

    Bridge* bridge;
    std::map<std::string, Handler, std::less<>> handlers;
    size_t rejected{};
};

void RegisterDeviceFunctions(Registry&);
void RegisterQueueFunctions(Registry&);
void RegisterWindowFunctions(Registry&);
void RegisterNvFunctions(Registry&);
void RegisterNativeImageFunctions(Registry&);
void RegisterPoolFunctions(Registry&);
void RegisterBufferFunctions(Registry&);
void RegisterTextureFunctions(Registry&);
void RegisterSamplerFunctions(Registry&);
void RegisterProgramFunctions(Registry&);
void RegisterSyncFunctions(Registry&);
void RegisterEventFunctions(Registry&);
void RegisterDlssFunctions(Registry&);
void RegisterStateFunctions(Registry&);
void RegisterCommandBufferFunctions(Registry&);
void RegisterCommandBufferBindFunctions(Registry&);

void RegisterAll(Registry& registry);

void RegisterAll(Bridge& bridge);

}

#define NVN_HLE(registry, fn) (registry).Add<&fn>(#fn)
