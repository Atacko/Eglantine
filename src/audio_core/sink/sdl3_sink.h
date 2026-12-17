// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2018 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <string>
#include <vector>

#include "audio_core/sink/sink.h"

namespace Core {
class System;
}

namespace AudioCore::Sink {
class SinkStream;

class SDLSink final : public Sink {
public:
    explicit SDLSink(std::string_view device_id);
    ~SDLSink() override;

    SinkStream* AcquireSinkStream(Core::System& system, u32 system_channels,
                                  const std::string& name, StreamType type) override;

    void CloseStream(SinkStream* stream) override;

    void CloseStreams() override;

    f32 GetDeviceVolume() const override;

    void SetDeviceVolume(f32 volume) override;

    void SetSystemVolume(f32 volume) override;

private:
    std::string output_device;
    std::string input_device;
    std::vector<SinkStreamPtr> sink_streams;
};

std::vector<std::string> ListSDLSinkDevices(bool capture);

u32 GetSDLLatency();


}
