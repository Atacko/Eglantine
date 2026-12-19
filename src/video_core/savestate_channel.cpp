// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#include <algorithm>
#include <cstring>
#include <memory>
#include <type_traits>
#include <vector>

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

struct SaveStateAccess {
    static bool HasNativeMacroContext(const Engines::Maxwell3D& m3d) {
        return m3d.native_macro_context != nullptr;
    }

    template <typename Array>
    static void DoArray(Archive& ar, Array& array) {
        ar.DoBytes(array.data(), array.size() * sizeof(array[0]));
    }

    struct PendingUpload {
        u8 active = 0;
        u32 copy_size = 0;
        u32 write_offset = 0;
        u32 flushed_offset = 0;
        u8 is_linear = 0;
        std::vector<u8> data;
    };

    static constexpr u32 MaxUploadSize = 1U << 30;

    static u64 RegisterUploadSize(const Engines::Upload::Registers& regs) {
        return u64{regs.line_length_in} * regs.line_count;
    }

    static bool CanCopyUploadData(const Engines::Upload::State& upload) {
        return upload.write_offset <= upload.inner_buffer.size() &&
               upload.write_offset <= MaxUploadSize && upload.write_offset <= upload.copy_size &&
               upload.copy_size <= MaxUploadSize && RegisterUploadSize(upload.regs) <= MaxUploadSize;
    }

    static void DoUploadWrite(Archive& ar, Engines::Upload::State& upload, PendingUpload& pending) {
        pending.active = UploadInProgress(upload) ? 1 : 0;
        if (pending.active != 0) {
            pending.copy_size = upload.copy_size;
            pending.write_offset = upload.write_offset;
            pending.flushed_offset = upload.flushed_offset;
            pending.is_linear = upload.is_linear ? 1 : 0;
            if (CanCopyUploadData(upload)) {
                pending.data.assign(upload.inner_buffer.data(),
                                    upload.inner_buffer.data() + upload.write_offset);
            }
        }
        ar.Do(pending.active);
        if (pending.active == 0) {
            return;
        }
        ar.Do(pending.copy_size);
        ar.Do(pending.write_offset);
        ar.Do(pending.flushed_offset);
        ar.Do(pending.is_linear);
        ar.Do(pending.data);
    }

    static void DoUploadRead(Archive& ar, PendingUpload& pending) {
        ar.Do(pending.active);
        if (pending.active == 0) {
            return;
        }
        ar.Do(pending.copy_size);
        ar.Do(pending.write_offset);
        ar.Do(pending.flushed_offset);
        ar.Do(pending.is_linear);
        ar.Do(pending.data);
    }

    static bool ValidateUpload(const Engines::Upload::Registers& regs, const PendingUpload& pending,
                               const char* name, std::string& error) {
        if (pending.active == 0) {
            return true;
        }
        if (RegisterUploadSize(regs) > MaxUploadSize) {
            error = fmt::format("the {} inline upload registers describe more than {} bytes", name,
                                MaxUploadSize);
            return false;
        }
        if (pending.active != 1 || pending.is_linear > 1 || pending.copy_size > MaxUploadSize ||
            pending.write_offset > pending.copy_size ||
            pending.flushed_offset > pending.write_offset ||
            pending.data.size() != pending.write_offset) {
            error = fmt::format("the {} inline upload state is invalid", name);
            return false;
        }
        return true;
    }

    static void ApplyUpload(Engines::Upload::State& upload, const PendingUpload& pending) {
        if (pending.active == 0) {
            upload.write_offset = 0;
            upload.flushed_offset = 0;
            upload.copy_size = 0;
            return;
        }
        upload.copy_size = pending.copy_size;
        upload.write_offset = pending.write_offset;
        upload.flushed_offset = pending.flushed_offset;
        upload.is_linear = pending.is_linear != 0;
        const size_t buffer_size =
            (std::max)(size_t{pending.copy_size},
                       static_cast<size_t>(RegisterUploadSize(upload.regs)));
        upload.inner_buffer.resize_destructive(buffer_size);
        if (!pending.data.empty()) {
            std::memcpy(upload.inner_buffer.data(), pending.data.data(), pending.data.size());
        }
        if (buffer_size > pending.data.size()) {
            std::memset(upload.inner_buffer.data() + pending.data.size(), 0,
                        buffer_size - pending.data.size());
        }
    }

    static bool IsValidEngineType(u32 raw) {
        switch (static_cast<Engines::EngineTypes>(raw)) {
        case Engines::EngineTypes::Maxwell3D:
        case Engines::EngineTypes::KeplerCompute:
        case Engines::EngineTypes::Fermi2D:
        case Engines::EngineTypes::MaxwellDMA:
        case Engines::EngineTypes::KeplerMemory:
        case Engines::EngineTypes::Nv01Timer:
            return true;
        default:
            return false;
        }
    }

    struct DecodedChannel {
        std::unique_ptr<Engines::Maxwell3D::Regs> m3d_regs =
            std::make_unique<Engines::Maxwell3D::Regs>();
        std::unique_ptr<Engines::Maxwell3D::Regs> shadow =
            std::make_unique<Engines::Maxwell3D::Regs>();
        Engines::Maxwell3D::State m3d_state{};
        std::array<u32, 0xc00> native_data_ram{};
        std::unique_ptr<Engines::KeplerCompute::Regs> compute_regs =
            std::make_unique<Engines::KeplerCompute::Regs>();
        std::array<u32, 0x1000> native_registers{};
        u32 bind_pointer = 0;
        u8 uploaded_byte = 0;
        std::unique_ptr<Engines::Fermi2D::Regs> fermi_2d_regs =
            std::make_unique<Engines::Fermi2D::Regs>();
        std::unique_ptr<Engines::MaxwellDMA::Regs> maxwell_dma_regs =
            std::make_unique<Engines::MaxwellDMA::Regs>();
        std::unique_ptr<Engines::KeplerMemory::Regs> kepler_memory_regs =
            std::make_unique<Engines::KeplerMemory::Regs>();
        std::unique_ptr<Engines::Puller::Regs> puller_regs =
            std::make_unique<Engines::Puller::Regs>();
        std::array<EngineID, 8> bound_engines{};
        std::array<u32, 8> types{};
        std::array<u8, 8> bound{};
        std::array<PendingUpload, 3> uploads{};
        Engines::Maxwell3D::RootTables root_tables{};
        u8 execute_on = 1;
    };

    static bool WriteChannel(Core::System& system, Control::ChannelState& channel, Archive& ar,
                             std::string& error) {
        auto& payload = *channel.payload;
        auto& m3d = payload.maxwell_3d;
        auto& compute = payload.kepler_compute;
        auto& pusher = payload.dma_pusher;
        auto& puller = pusher.puller;

        m3d.ConsumeSink(system);
        compute.ConsumeSink(system);
        payload.fermi_2d.ConsumeSink(system);
        payload.maxwell_dma.ConsumeSink(system);
        payload.kepler_memory.ConsumeSink(system);

        static_assert(std::is_trivially_copyable_v<Engines::Maxwell3D::Regs>);
        static_assert(std::is_trivially_copyable_v<Engines::Maxwell3D::State>);
        DoArray(ar, m3d.regs.reg_array);
        auto shadow = std::make_unique<Engines::Maxwell3D::Regs>();
        if (!m3d.SaveStateShadow(*shadow)) {
            error = "a 3D macro call is in progress";
            return false;
        }
        DoArray(ar, shadow->reg_array);
        ar.DoBytes(&m3d.state, sizeof(m3d.state));
        DoArray(ar, m3d.GetNativeDataRam());

        DoArray(ar, compute.regs.reg_array);
        std::array<u32, 0x1000> native_registers{};
        u32 bind_pointer = 0;
        bool uploaded = false;
        if (!compute.SaveStateNative(native_registers, bind_pointer, uploaded)) {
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

        DoArray(ar, puller.regs.reg_array);
        DoArray(ar, puller.bound_engines);
        std::array<u32, 8> types{};
        std::array<u8, 8> bound{};
        for (size_t i = 0; i < types.size(); ++i) {
            bound[i] = pusher.subchannels[i] != nullptr ? 1 : 0;
            types[i] = bound[i] != 0 ? static_cast<u32>(pusher.subchannel_type[i]) : 0;
        }
        DoArray(ar, types);
        DoArray(ar, bound);
        std::array<PendingUpload, 3> uploads{};
        DoUploadWrite(ar, m3d.upload_state, uploads[0]);
        DoUploadWrite(ar, compute.upload_state, uploads[1]);
        DoUploadWrite(ar, payload.kepler_memory.upload_state, uploads[2]);
        auto& root = m3d.root_tables;
        for (auto& table : root.tables) {
            DoArray(ar, table);
        }
        ar.Do(root.selected);
        ar.Do(root.offset);
        u8 loaded = root.loaded ? 1 : 0;
        ar.Do(loaded);
        u8 execute_on = m3d.execute_on ? 1 : 0;
        ar.Do(execute_on);
        if (!ar.Ok()) {
            error = ar.Error();
            return false;
        }
        if (!ValidateUpload(m3d.upload_state.regs, uploads[0], "3D", error) ||
            !ValidateUpload(compute.upload_state.regs, uploads[1], "compute", error) ||
            !ValidateUpload(payload.kepler_memory.upload_state.regs, uploads[2], "P2MF", error)) {
            return false;
        }
        return true;
    }

    static bool ReadChannel(Archive& ar, u32 version, DecodedChannel& decoded, std::string& error) {
        static_assert(std::is_trivially_copyable_v<Engines::Maxwell3D::Regs>);
        static_assert(std::is_trivially_copyable_v<Engines::Maxwell3D::State>);
        DoArray(ar, decoded.m3d_regs->reg_array);
        DoArray(ar, decoded.shadow->reg_array);
        ar.DoBytes(&decoded.m3d_state, sizeof(decoded.m3d_state));
        DoArray(ar, decoded.native_data_ram);

        DoArray(ar, decoded.compute_regs->reg_array);
        DoArray(ar, decoded.native_registers);
        ar.Do(decoded.bind_pointer);
        ar.Do(decoded.uploaded_byte);

        DoArray(ar, decoded.fermi_2d_regs->reg_array);
        DoArray(ar, decoded.maxwell_dma_regs->reg_array);
        DoArray(ar, decoded.kepler_memory_regs->reg_array);

        DoArray(ar, decoded.puller_regs->reg_array);
        DoArray(ar, decoded.bound_engines);
        DoArray(ar, decoded.types);
        DoArray(ar, decoded.bound);
        if (version >= 2) {
            DoUploadRead(ar, decoded.uploads[0]);
            DoUploadRead(ar, decoded.uploads[1]);
            DoUploadRead(ar, decoded.uploads[2]);
        }
        u8 loaded = 0;
        if (version >= 3) {
            for (auto& table : decoded.root_tables.tables) {
                DoArray(ar, table);
            }
            ar.Do(decoded.root_tables.selected);
            ar.Do(decoded.root_tables.offset);
            ar.Do(loaded);
        }
        if (version >= 4) {
            ar.Do(decoded.execute_on);
        }
        if (!ar.Ok()) {
            error = ar.Error();
            return false;
        }
        if (ar.Remaining() != 0) {
            error = "channel state has trailing data";
            return false;
        }
        if (decoded.execute_on > 1) {
            error = "the 3D conditional render state is damaged";
            return false;
        }
        if (version >= 3) {
            if (decoded.root_tables.selected >= decoded.root_tables.tables.size() || loaded > 1) {
                error = "the 3D root tables are damaged";
                return false;
            }
            decoded.root_tables.loaded = loaded != 0;
        }
        if (!ValidateUpload(decoded.m3d_regs->upload, decoded.uploads[0], "3D", error) ||
            !ValidateUpload(decoded.compute_regs->upload, decoded.uploads[1], "compute", error) ||
            !ValidateUpload(decoded.kepler_memory_regs->upload, decoded.uploads[2], "P2MF",
                            error)) {
            return false;
        }
        for (size_t i = 0; i < decoded.types.size(); ++i) {
            if (decoded.bound[i] > 1) {
                error = fmt::format("subchannel {} has invalid binding flag {}", i,
                                    decoded.bound[i]);
                return false;
            }
            if (decoded.bound[i] != 0 && !IsValidEngineType(decoded.types[i])) {
                error = fmt::format("subchannel {} has unknown engine type {}", i,
                                    decoded.types[i]);
                return false;
            }
        }
        return true;
    }

    static void ApplyChannel(Control::ChannelState& channel, const DecodedChannel& decoded) {
        auto& payload = *channel.payload;
        auto& m3d = payload.maxwell_3d;
        auto& compute = payload.kepler_compute;
        auto& pusher = payload.dma_pusher;
        auto& puller = pusher.puller;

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
        m3d.regs.reg_array = decoded.m3d_regs->reg_array;
        m3d.shadow_state = *decoded.shadow;
        m3d.state = decoded.m3d_state;
        m3d.GetNativeDataRam() = decoded.native_data_ram;
        compute.regs.reg_array = decoded.compute_regs->reg_array;
        compute.native_registers = decoded.native_registers;
        compute.native_bind_pointer = decoded.bind_pointer;
        compute.native_compute_uploaded = decoded.uploaded_byte != 0;
        if (compute.native_context) {
            compute.native_macro = compute.native_compute_uploaded
                                       ? &compute.native_context->compute_engine
                                       : &compute.native_context->engine;
            compute.native_macro_positions =
                compute.native_compute_uploaded
                    ? std::span<u32>{compute.native_context->compute_positions}
                    : std::span<u32>{compute.native_context->positions};
        }
        payload.fermi_2d.regs.reg_array = decoded.fermi_2d_regs->reg_array;
        payload.maxwell_dma.regs.reg_array = decoded.maxwell_dma_regs->reg_array;
        payload.kepler_memory.regs.reg_array = decoded.kepler_memory_regs->reg_array;
        puller.regs.reg_array = decoded.puller_regs->reg_array;
        puller.bound_engines = decoded.bound_engines;
        for (size_t i = 0; i < decoded.types.size(); ++i) {
            if (decoded.bound[i] == 0) {
                pusher.subchannels[i] = nullptr;
                continue;
            }
            Engines::EngineInterface* engine = nullptr;
            const auto type = static_cast<Engines::EngineTypes>(decoded.types[i]);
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
                continue;
            }
            pusher.BindSubchannel(engine, static_cast<u32>(i), type);
        }
        m3d.method_sink.clear();
        compute.method_sink.clear();
        payload.fermi_2d.method_sink.clear();
        payload.maxwell_dma.method_sink.clear();
        payload.kepler_memory.method_sink.clear();
        ApplyUpload(m3d.upload_state, decoded.uploads[0]);
        ApplyUpload(compute.upload_state, decoded.uploads[1]);
        ApplyUpload(payload.kepler_memory.upload_state, decoded.uploads[2]);
        m3d.root_tables = decoded.root_tables;
        m3d.execute_on = decoded.execute_on != 0;
        m3d.dirty.flags.set();
        m3d.dirty.pipeline_state_dirty = true;
    }

    struct DecodedMacros {
        struct Engine {
            std::array<u32, 0x8000> code{};
            u32 write_offset = 0;
            std::array<u32, 0x80> positions{};
        };
        Engine graphics;
        Engine compute;
    };

    static bool WriteMacros(Control::ChannelState& channel, Archive& ar, std::string& error) {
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
        };
        engine(context->engine, context->positions);
        engine(context->compute_engine, context->compute_positions);
        if (!ar.Ok()) {
            error = ar.Error();
            return false;
        }
        return true;
    }

    static bool ReadMacros(Archive& ar, DecodedMacros& decoded, std::string& error) {
        const auto engine = [&](DecodedMacros::Engine& macro) {
            DoArray(ar, macro.code);
            ar.Do(macro.write_offset);
            DoArray(ar, macro.positions);
        };
        engine(decoded.graphics);
        engine(decoded.compute);
        if (!ar.Ok()) {
            error = ar.Error();
            return false;
        }
        if (ar.Remaining() != 0) {
            error = "macro state has trailing data";
            return false;
        }
        return true;
    }

    static void ApplyMacros(Control::ChannelState& channel, const DecodedMacros& decoded) {
        const auto context = channel.payload->maxwell_3d.native_macro_context;
        const auto engine = [](MacroEngine& macro, std::array<u32, 0x80>& positions,
                               const DecodedMacros::Engine& src) {
            macro.native_code = src.code;
            macro.native_write_offset = src.write_offset;
            positions = src.positions;
            ++macro.native_code_generation;
        };
        engine(context->engine, context->positions, decoded.graphics);
        engine(context->compute_engine, context->compute_positions, decoded.compute);
    }
    static bool UploadInProgress(const Engines::Upload::State& upload) {
        return upload.write_offset < upload.copy_size ||
               (upload.native_partial && upload.flushed_offset != upload.write_offset);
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
    if (!SaveStateAccess::WriteChannel(system, channel, ar, error)) {
        return false;
    }
    out = ar.TakeBuffer();
    return true;
}

bool ValidateChannel(std::span<const u8> data, std::string& error) {
    auto ar = Archive::ForRead(data);
    u32 version = 0;
    ar.Do(version);
    if (!ar.Ok()) {
        error = ar.Error();
        return false;
    }
    if (version < ChannelMinVersion || version > ChannelVersion) {
        error = fmt::format("unknown channel state version {}", version);
        return false;
    }
    auto decoded = std::make_unique<SaveStateAccess::DecodedChannel>();
    return SaveStateAccess::ReadChannel(ar, version, *decoded, error);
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
    if (!ar.Ok()) {
        error = ar.Error();
        return false;
    }
    if (version < ChannelMinVersion || version > ChannelVersion) {
        error = fmt::format("unknown channel state version {}", version);
        return false;
    }
    auto decoded = std::make_unique<SaveStateAccess::DecodedChannel>();
    if (!SaveStateAccess::ReadChannel(ar, version, *decoded, error)) {
        return false;
    }
    SaveStateAccess::ApplyChannel(channel, *decoded);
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
    if (!SaveStateAccess::WriteMacros(channel, ar, error)) {
        return false;
    }
    out = ar.TakeBuffer();
    return true;
}

bool ValidateMacros(std::span<const u8> data, std::string& error) {
    auto ar = Archive::ForRead(data);
    u32 version = 0;
    ar.Do(version);
    if (!ar.Ok()) {
        error = ar.Error();
        return false;
    }
    if (version != MacroVersion) {
        error = fmt::format("unknown macro state version {}", version);
        return false;
    }
    auto decoded = std::make_unique<SaveStateAccess::DecodedMacros>();
    return SaveStateAccess::ReadMacros(ar, *decoded, error);
}

bool RestoreMacros(Control::ChannelState& channel, std::span<const u8> data, std::string& error) {
    if (!channel.initialized || !channel.payload) {
        error = "channel is not initialized";
        return false;
    }
    if (!SaveStateAccess::HasNativeMacroContext(channel.payload->maxwell_3d)) {
        error = "the channel has no Switch 2 macro context";
        return false;
    }
    auto ar = Archive::ForRead(data);
    u32 version = 0;
    ar.Do(version);
    if (!ar.Ok()) {
        error = ar.Error();
        return false;
    }
    if (version != MacroVersion) {
        error = fmt::format("unknown macro state version {}", version);
        return false;
    }
    auto decoded = std::make_unique<SaveStateAccess::DecodedMacros>();
    if (!SaveStateAccess::ReadMacros(ar, *decoded, error)) {
        return false;
    }
    SaveStateAccess::ApplyMacros(channel, *decoded);
    return true;
}

}
}
