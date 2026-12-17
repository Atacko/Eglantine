// SPDX-FileCopyrightText: Copyright 2025 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2018 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <cubeb/cubeb.h>

#include "audio_core/sink/sink.h"

namespace Core {
class System;
}

namespace AudioCore::Sink {
class SinkStream;

class CubebSink final : public Sink {
public:
    explicit CubebSink(std::string_view device_id);
    ~CubebSink() override;

    SinkStream* AcquireSinkStream(Core::System& system, u32 system_channels,
                                  const std::string& name, StreamType type) override;

    void CloseStream(SinkStream* stream) override;

    void CloseStreams() override;

    f32 GetDeviceVolume() const override;

    void SetDeviceVolume(f32 volume) override;

    void SetSystemVolume(f32 volume) override;

private:
    cubeb* ctx{};
    cubeb_devid output_device{};
    cubeb_devid input_device{};
    std::vector<SinkStreamPtr> sink_streams{};
    mutable std::mutex streams_mutex;
    std::jthread watchdog;

#ifdef _WIN32
    u32 com_init_result = 0;
#endif
};

std::vector<std::string> ListCubebSinkDevices(bool capture);

u32 GetCubebLatency();

}
