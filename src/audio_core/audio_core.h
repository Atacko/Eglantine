// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2022 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <memory>

#include "audio_core/adsp/adsp.h"
#include "audio_core/audio_manager.h"
#include "audio_core/sink/sink.h"

namespace Core {
class System;
}

namespace AudioCore {

class AudioCore {
public:
    explicit AudioCore(Core::System& system);
    ~AudioCore();

    void Shutdown();

    AudioManager& GetAudioManager();

    Sink::Sink& GetOutputSink();

    Sink::Sink& GetInputSink();

    ADSP::ADSP& ADSP();

private:
    void CreateSinks();

    std::optional<AudioManager> audio_manager;
    std::unique_ptr<Sink::Sink> output_sink;
    std::unique_ptr<Sink::Sink> input_sink;
    std::optional<ADSP::ADSP> adsp;
};

}
