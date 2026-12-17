// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2025 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2022 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <array>
#include <span>

#include "audio_core/common/common.h"
#include "common/common_types.h"
#include "core/hle/service/audio/errors.h"

namespace AudioCore::Renderer {
class BehaviorInfo {
    static constexpr u32 MaxErrors = 10;

public:
    struct ErrorInfo {
         Result error_code{0};
         u32 unk_04;
         CpuAddr address;
    };
    static_assert(sizeof(ErrorInfo) == 0x10, "BehaviorInfo::ErrorInfo has the wrong size!");

    struct Flags {
        u64 IsMemoryForceMappingEnabled : 1;
    };

    struct InParameter {
         u32 revision;
         Flags flags;
    };
    static_assert(sizeof(InParameter) == 0x10, "BehaviorInfo::InParameter has the wrong size!");

    struct OutStatus {
         std::array<ErrorInfo, MaxErrors> errors;
         u32 error_count;
         char unkA4[0xC];
    };
    static_assert(sizeof(OutStatus) == 0xB0, "BehaviorInfo::OutStatus has the wrong size!");

    BehaviorInfo();

    u32 GetProcessRevisionNum() const;

    u32 GetProcessRevision() const;

    u32 GetUserRevisionNum() const;

    u32 GetUserRevision() const;

    void SetUserLibRevision(u32 user_revision);

    void ClearError();

    void AppendError(const ErrorInfo& error);

    void CopyErrorInfo(std::span<ErrorInfo> out_errors, u32& out_count) const;

    void UpdateFlags(Flags flags);

    bool IsMemoryForceMappingEnabled() const;

    bool IsAdpcmLoopContextBugFixed() const;

    bool IsSplitterSupported() const;

    bool IsSplitterBugFixed() const;

    bool IsEffectInfoVersion2Supported() const;

    bool IsVariadicCommandBufferSizeSupported() const;

    bool IsWaveBufferVer2Supported() const;

    bool IsLongSizePreDelaySupported() const;

    bool IsCommandProcessingTimeEstimatorVersion2Supported() const;

    bool IsCommandProcessingTimeEstimatorVersion3Supported() const;

    bool IsCommandProcessingTimeEstimatorVersion4Supported() const;

    bool IsCommandProcessingTimeEstimatorVersion5Supported() const;

    bool IsAudioRendererProcessingTimeLimit70PercentSupported() const;

    bool IsAudioRendererProcessingTimeLimit75PercentSupported() const;

    bool IsAudioRendererProcessingTimeLimit80PercentSupported() const;

    bool IsFlushVoiceWaveBuffersSupported() const;

    bool IsElapsedFrameCountSupported() const;

    bool IsPerformanceMetricsDataFormatVersion2Supported() const;

    size_t GetPerformanceMetricsDataFormat() const;

    bool IsVoicePitchAndSrcSkippedSupported() const;

    bool IsVoicePlayedSampleCountResetAtLoopPointSupported() const;

    bool IsBiquadFilterEffectStateClearBugFixed() const;

    bool IsVolumeMixParameterPrecisionQ23Supported() const;

    bool UseBiquadFilterFloatProcessing() const;

    bool IsMixInParameterDirtyOnlyUpdateSupported() const;

    bool UseMultiTapBiquadFilterProcessing() const;

    bool IsDeviceApiVersion2Supported() const;

    bool IsDelayChannelMappingChanged() const;

    bool IsReverbChannelMappingChanged() const;

    bool IsI3dl2ReverbChannelMappingChanged() const;

    bool IsSplitterPrevVolumeResetSupported() const;

    bool IsSplitterDestinationV2bSupported() const;

    bool IsVoiceInParameterV2Supported() const;

    bool IsBiquadFilterParameterForSplitterEnabled() const;

    u32 process_revision;
    u32 user_revision{};
    bool native_platform{};
    Flags flags{};
    std::array<ErrorInfo, MaxErrors> errors{};
    u32 error_count{};
};

}
