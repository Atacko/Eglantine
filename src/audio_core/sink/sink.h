// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2018 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <memory>
#include <string>

#include "audio_core/sink/sink_stream.h"
#include "common/common_types.h"

namespace Common {
class Event;
}
namespace Core {
class System;
}

namespace AudioCore::Sink {

constexpr char auto_device_name[] = "auto";

class Sink {
public:
    virtual ~Sink() = default;
    virtual void CloseStream(SinkStream* stream) = 0;

    virtual void CloseStreams() = 0;

    virtual SinkStream* AcquireSinkStream(Core::System& system, u32 system_channels,
                                          const std::string& name, StreamType type) = 0;

    u32 GetDeviceChannels() const {
        return device_channels;
    }

    virtual f32 GetDeviceVolume() const = 0;

    virtual void SetDeviceVolume(f32 volume) = 0;

    virtual void SetSystemVolume(f32 volume) = 0;

    u32 GetSystemChannels() const {
        return system_channels;
    }

protected:
    f32 device_volume{1.0f};
    u32 device_channels{2};
    u32 system_channels{2};
};

using SinkPtr = std::unique_ptr<Sink>;

}
