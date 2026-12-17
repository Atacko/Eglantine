// SPDX-FileCopyrightText: Copyright 2022 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <string_view>

#include "audio_core/audio_render_manager.h"

namespace Core {
class System;
}

namespace AudioCore {
namespace Sink {
class Sink;
}

namespace Renderer {
class AudioDevice {
public:
    struct AudioDeviceName {
        std::array<char, 0x100> name{};

        constexpr AudioDeviceName(std::string_view name_) {
            name_.copy(name.data(), name.size() - 1);
        }
    };

    explicit AudioDevice(Core::System& system, u64 applet_resource_user_id, u32 revision);

    u32 ListAudioDeviceName(std::span<AudioDeviceName> out_buffer) const;

    u32 ListAudioOutputDeviceName(std::span<AudioDeviceName> out_buffer) const;

    void SetDeviceVolumes(f32 volume);

    f32 GetDeviceVolume(std::string_view name) const;

private:
    Sink::Sink& output_sink;
    const u64 applet_resource_user_id;
    const u32 user_revision;
};

}
}
