// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#include <memory>
#include <type_traits>

#include <fmt/format.h>

#include "common/savestate/archive.h"
#include "video_core/control/channel_state.h"
#include "video_core/dma_pusher.h"
#include "video_core/engines/fermi_2d.h"
#include "video_core/engines/kepler_compute.h"
#include "video_core/engines/kepler_memory.h"
#include "video_core/engines/maxwell_3d.h"
#include "video_core/engines/maxwell_dma.h"
#include "video_core/engines/puller.h"
#include "video_core/macro.h"
#include "video_core/savestate_channel.h"

namespace Tegra {

using Common::SaveState::Archive;

/// Friend of the engines: reads and writes the members a save state needs.
struct SaveStateAccess {
    template <typename Array>
    static void DoArray(Archive& ar, Array& array) {
        ar.DoBytes(array.data(), array.size() * sizeof(array[0]));
    }

    static bool Channel(Core::System* system, Control::ChannelState& channel, Archive& ar,
                        std::string& error) {
        auto& payload = *channel.payload;
        auto& m3d = payload.maxwell_3d;
        auto& compute = payload.kepler_compute;
        auto& pusher = payload.dma_pusher;
        auto& puller = pusher.puller;

        if (ar.IsWriting()) {
            // State writes the 3D engine still holds back (method sink) go to its registers first.
            m3d.ConsumeSink(*system);
            compute.ConsumeSink(*system);
        }

        // 3D engine: registers, shadow RAM, constant buffer bindings, data RAM.
        static_assert(std::is_trivially_copyable_v<Engines::Maxwell3D::Regs>);
        static_assert(std::is_trivially_copyable_v<Engines::Maxwell3D::State>);
        DoArray(ar, m3d.regs.reg_array);
        auto shadow = std::make_unique<Engines::Maxwell3D::Regs>();
        if (ar.IsWriting() && !m3d.SaveStateShadow(*shadow)) {
            error = "a 3D macro call is in progress";
            return false;
        }
        DoArray(ar, shadow->reg_array);
        ar.DoBytes(&m3d.state, sizeof(m3d.state));
        DoArray(ar, m3d.GetNativeDataRam());

        // Compute engine: registers and the native register file macros write.
        DoArray(ar, compute.regs.reg_array);
        std::array<u32, 0x1000> native_registers{};
        u32 bind_pointer = 0;
        bool uploaded = false;
        if (ar.IsWriting() &&
            !compute.SaveStateNative(native_registers, bind_pointer, uploaded)) {
            error = "a compute macro call is in progress";
            return false;
        }
        DoArray(ar, native_registers);
        ar.Do(bind_pointer);
        u8 uploaded_byte = uploaded ? 1 : 0;
        ar.Do(uploaded_byte);

        DoArray(ar, payload.fermi_2d.regs.reg_array);
        DoArray(ar, payload.maxwell_dma.regs.reg_array);
        DoArray(ar, payload.kepler_memory.regs.reg_array);

        // Puller: semaphore and fence registers, engines bound per subchannel.
        DoArray(ar, puller.regs.reg_array);
        DoArray(ar, puller.bound_engines);
        std::array<u32, 8> types{};
        std::array<u8, 8> bound{};
        if (ar.IsWriting()) {
            for (size_t i = 0; i < types.size(); ++i) {
                types[i] = static_cast<u32>(pusher.subchannel_type[i]);
                bound[i] = pusher.subchannels[i] != nullptr ? 1 : 0;
            }
        }
        DoArray(ar, types);
        DoArray(ar, bound);
        if (!ar.Ok()) {
            error = ar.Error();
            return false;
        }

        if (ar.IsReading()) {
            // Drop any split front state before publishing the restored fields so it does not
            // survive into the next front call or resave, and ReleaseFront does not overwrite them.
            if (m3d.front) {
                m3d.ReleaseFront();
            }
            m3d.executing_macro = 0;
            m3d.macro_params.clear();
            if (compute.front) {
                compute.ReleaseFront();
            }
            compute.native_executing_macro.reset();
            compute.native_parameters.clear();
            m3d.shadow_state = *shadow;
            compute.native_registers = native_registers;
            compute.native_bind_pointer = bind_pointer;
            compute.native_compute_uploaded = uploaded_byte != 0;
            if (compute.native_context) {
                compute.native_macro = compute.native_compute_uploaded
                                           ? &compute.native_context->compute_engine
                                           : &compute.native_context->engine;
                compute.native_macro_positions =
                    compute.native_compute_uploaded
                        ? std::span<u32>{compute.native_context->compute_positions}
                        : std::span<u32>{compute.native_context->positions};
            }
            for (size_t i = 0; i < types.size(); ++i) {
                if (bound[i] == 0) {
                    pusher.subchannels[i] = nullptr;
                    continue;
                }
                Engines::EngineInterface* engine = nullptr;
                const auto type = static_cast<Engines::EngineTypes>(types[i]);
                switch (type) {
                case Engines::EngineTypes::Maxwell3D:
                    engine = &payload.maxwell_3d;
                    break;
                case Engines::EngineTypes::KeplerCompute:
                    engine = &payload.kepler_compute;
                    break;
                case Engines::EngineTypes::Fermi2D:
                    engine = &payload.fermi_2d;
                    break;
                case Engines::EngineTypes::MaxwellDMA:
                    engine = &payload.maxwell_dma;
                    break;
                case Engines::EngineTypes::KeplerMemory:
                    engine = &payload.kepler_memory;
                    break;
                case Engines::EngineTypes::Nv01Timer:
                    engine = &payload.nv01_timer;
                    break;
                default:
                    error = fmt::format("subchannel {} has unknown engine type {}", i, types[i]);
                    return false;
                }
                pusher.BindSubchannel(engine, static_cast<u32>(i), type);
            }
            // Every register changed as far as the renderer knows.
            m3d.dirty.flags.set();
            m3d.dirty.pipeline_state_dirty = true;
        }
        return true;
    }

    static bool Macros(Control::ChannelState& channel, Archive& ar, std::string& error) {
        auto& m3d = channel.payload->maxwell_3d;
        const auto context = m3d.native_macro_context;
        if (!context) {
            error = "the channel has no Switch 2 macro context";
            return false;
        }
        const auto engine = [&](MacroEngine& macro, std::array<u32, 0x80>& positions) {
            DoArray(ar, macro.native_code);
            ar.Do(macro.native_write_offset);
            DoArray(ar, positions);
            if (ar.IsReading()) {
                // Any compiled or memoized calls belong to other code now.
                ++macro.native_code_generation;
            }
        };
        engine(context->engine, context->positions);
        engine(context->compute_engine, context->compute_positions);
        if (!ar.Ok()) {
            error = ar.Error();
            return false;
        }
        return true;
    }
    static bool UploadInProgress(const Engines::Upload::State& upload) {
        if (upload.native_partial && upload.is_linear && upload.regs.line_count == 1) {
            return upload.write_offset < upload.copy_size ||
                   upload.flushed_offset != upload.write_offset;
        }
        return upload.write_offset > 0 && upload.write_offset < upload.copy_size;
    }

    static bool HasPendingUpload(const Control::ChannelState::Payload& payload, std::string& why) {
        if (UploadInProgress(payload.maxwell_3d.upload_state)) {
            why = "a 3D inline upload is in progress";
            return true;
        }
        if (UploadInProgress(payload.kepler_compute.upload_state)) {
            why = "a compute inline upload is in progress";
            return true;
        }
        if (UploadInProgress(payload.kepler_memory.upload_state)) {
            why = "a P2MF inline upload is in progress";
            return true;
        }
        return false;
    }
};

namespace SaveState {

bool IsChannelIdle(Control::ChannelState& channel, std::string& why) {
    if (!channel.initialized || !channel.payload) {
        return true;
    }
    auto& pusher = channel.payload->dma_pusher;
    if (!pusher.dma_pushbuffer.empty()) {
        why = fmt::format("{} command lists queued", pusher.dma_pushbuffer.size());
        return false;
    }
    if (pusher.HasPendingAcquire()) {
        why = "suspended on a semaphore acquire";
        return false;
    }
    if (pusher.dma_state.method_count != 0 || pusher.dma_state.length_pending != 0) {
        why = "a method's data continues in a later entry";
        return false;
    }
    if (!pusher.parked_methods.empty()) {
        why = fmt::format("{} split methods parked", pusher.parked_methods.size());
        return false;
    }
    if (SaveStateAccess::HasPendingUpload(*channel.payload, why)) {
        return false;
    }
    return true;
}

bool CaptureChannel(Core::System& system, Control::ChannelState& channel, std::vector<u8>& out,
                    std::string& error) {
    if (!channel.initialized || !channel.payload) {
        error = "channel is not initialized";
        return false;
    }
    auto ar = Archive::ForWrite();
    u32 version = ChannelVersion;
    ar.Do(version);
    if (!SaveStateAccess::Channel(&system, channel, ar, error)) {
        return false;
    }
    out = ar.TakeBuffer();
    return true;
}

bool RestoreChannel(Control::ChannelState& channel, std::span<const u8> data,
                    std::string& error) {
    if (!channel.initialized || !channel.payload) {
        error = "channel is not initialized";
        return false;
    }
    auto ar = Archive::ForRead(data);
    u32 version = 0;
    ar.Do(version);
    if (version != ChannelVersion) {
        error = fmt::format("unknown channel state version {}", version);
        return false;
    }
    if (!SaveStateAccess::Channel(nullptr, channel, ar, error)) {
        return false;
    }
    if (ar.Remaining() != 0) {
        error = "channel state has trailing data";
        return false;
    }
    return true;
}

bool CaptureMacros(Control::ChannelState& channel, std::vector<u8>& out, std::string& error) {
    if (!channel.initialized || !channel.payload) {
        error = "channel is not initialized";
        return false;
    }
    auto ar = Archive::ForWrite();
    u32 version = MacroVersion;
    ar.Do(version);
    if (!SaveStateAccess::Macros(channel, ar, error)) {
        return false;
    }
    out = ar.TakeBuffer();
    return true;
}

bool RestoreMacros(Control::ChannelState& channel, std::span<const u8> data, std::string& error) {
    if (!channel.initialized || !channel.payload) {
        error = "channel is not initialized";
        return false;
    }
    auto ar = Archive::ForRead(data);
    u32 version = 0;
    ar.Do(version);
    if (version != MacroVersion) {
        error = fmt::format("unknown macro state version {}", version);
        return false;
    }
    if (!SaveStateAccess::Macros(channel, ar, error)) {
        return false;
    }
    if (ar.Remaining() != 0) {
        error = "macro state has trailing data";
        return false;
    }
    return true;
}

} // namespace SaveState
} // namespace Tegra
