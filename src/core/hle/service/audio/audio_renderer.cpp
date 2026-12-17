// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2024 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include "core/hle/service/audio/audio_renderer.h"
#include "core/hle/service/cmif_serialization.h"
#include "core/savestate/service_state_blobs.h"

namespace Service::Audio {
using namespace AudioCore::Renderer;

IAudioRenderer::IAudioRenderer(Core::System& system_, std::shared_ptr<Manager> manager_,
                               AudioCore::AudioRendererParameterInternal& params,
                               Kernel::KTransferMemory* transfer_memory, u64 transfer_memory_size,
                               Kernel::KProcess* process_handle_, u64 applet_resource_user_id,
                               s32 session_id)
    : ServiceFramework{system_, "IAudioRenderer"}, service_context{system_, "IAudioRenderer"},
      rendered_event{service_context.CreateEvent("IAudioRendererEvent")}, manager{std::move(manager_)},
      impl{std::make_unique<Renderer>(system_, *manager, rendered_event)}, process_handle{
                                                                              process_handle_} {
    // clang-format off
    static const FunctionInfo functions[] = {
        {0, D<&IAudioRenderer::GetSampleRate>, "GetSampleRate"},
        {1, D<&IAudioRenderer::GetSampleCount>, "GetSampleCount"},
        {2, D<&IAudioRenderer::GetMixBufferCount>, "GetMixBufferCount"},
        {3, D<&IAudioRenderer::GetState>, "GetState"},
        {4, D<&IAudioRenderer::RequestUpdate>, "RequestUpdate"},
        {5, D<&IAudioRenderer::Start>, "Start"},
        {6, D<&IAudioRenderer::Stop>, "Stop"},
        {7, D<&IAudioRenderer::QuerySystemEvent>, "QuerySystemEvent"},
        {8, D<&IAudioRenderer::SetRenderingTimeLimit>, "SetRenderingTimeLimit"},
        {9, D<&IAudioRenderer::GetRenderingTimeLimit>, "GetRenderingTimeLimit"},
        {10, D<&IAudioRenderer::RequestUpdateAuto>, "RequestUpdateAuto"},
        {11, nullptr, "ExecuteAudioRendererRendering"},
        {12, D<&IAudioRenderer::SetVoiceDropParameter>, "SetVoiceDropParameter"},
        {13, D<&IAudioRenderer::GetVoiceDropParameter>, "GetVoiceDropParameter"},
    };
    // clang-format on
    RegisterHandlers(functions);

    process_handle->Open(system_.Kernel());
    impl->Initialize(params, transfer_memory, transfer_memory_size, process_handle,
                     applet_resource_user_id, session_id);
}

IAudioRenderer::~IAudioRenderer() {
    impl->Finalize();
    service_context.CloseEvent(rendered_event);
    process_handle->Close(system.Kernel());
}

Result IAudioRenderer::GetSampleRate(Out<u32> out_sample_rate) {
    *out_sample_rate = impl->GetSystem().GetSampleRate();
    LOG_DEBUG(Service_Audio, "called. Sample rate {}", *out_sample_rate);
    R_SUCCEED();
}

Result IAudioRenderer::GetSampleCount(Out<u32> out_sample_count) {
    *out_sample_count = impl->GetSystem().GetSampleCount();
    LOG_DEBUG(Service_Audio, "called. Sample count {}", *out_sample_count);
    R_SUCCEED();
}

Result IAudioRenderer::GetState(Out<u32> out_state) {
    *out_state = !impl->GetSystem().IsActive();
    LOG_DEBUG(Service_Audio, "called, state {}", *out_state);
    R_SUCCEED();
}

Result IAudioRenderer::GetMixBufferCount(Out<u32> out_mix_buffer_count) {
    LOG_DEBUG(Service_Audio, "called");
    *out_mix_buffer_count = impl->GetSystem().GetMixBufferCount();
    R_SUCCEED();
}

Result IAudioRenderer::RequestUpdate(OutBuffer<BufferAttr_HipcMapAlias> out_buffer,
                                     OutBuffer<BufferAttr_HipcMapAlias> out_performance_buffer,
                                     InBuffer<BufferAttr_HipcMapAlias> input) {
    R_RETURN(this->RequestUpdateAuto(out_buffer, out_performance_buffer, input));
}

Result IAudioRenderer::RequestUpdateAuto(
    OutBuffer<BufferAttr_HipcAutoSelect> out_buffer,
    OutBuffer<BufferAttr_HipcAutoSelect> out_performance_buffer,
    InBuffer<BufferAttr_HipcAutoSelect> input) {
    LOG_TRACE(Service_Audio, "called");

    const auto result = impl->RequestUpdate(input, out_performance_buffer, out_buffer);
    if (result.IsFailure()) {
        LOG_ERROR(Service_Audio, "RequestUpdate failed error {:#02x}!", result.GetDescription());
    }

    R_RETURN(result);
}

bool IAudioRenderer::CaptureSaveState(SaveStateBlob& out) {
    Core::SaveState::ServiceBlobs::AudioRendererState state{};
    auto& renderer = impl->GetSystem();
    state.active = renderer.IsActive() ? 1 : 0;
    state.rendering_time_limit = renderer.GetRenderingTimeLimit();
    state.voice_drop = renderer.GetVoiceDropParameter();
    AudioCore::Renderer::System::VoiceSaveState voices;
    renderer.CaptureVoicesForSaveState(voices);
    state.pool_base = voices.pool_base;
    state.pool_count = voices.pool_count;
    state.voice_count = voices.voice_count;
    state.info_size = voices.info_size;
    state.state_size = voices.state_size;
    state.infos = std::move(voices.infos);
    state.cpu_states = std::move(voices.cpu_states);
    state.dsp_states = std::move(voices.dsp_states);
    state.routing = renderer.CaptureRoutingForSaveState();
    auto ar = Common::SaveState::Archive::ForWrite();
    if (!state.Serialize(ar)) {
        out.refusal = ar.Error();
        return false;
    }
    out.kind = Core::SaveState::ServiceBlobs::KindAudioRenderer;
    out.data = ar.TakeBuffer();
    return true;
}

bool IAudioRenderer::RestoreSaveState(const SaveStateBlob& blob) {
    if (blob.kind != Core::SaveState::ServiceBlobs::KindAudioRenderer) {
        return false;
    }
    Core::SaveState::ServiceBlobs::AudioRendererState state{};
    auto ar = Common::SaveState::Archive::ForRead(blob.data);
    if (!state.Serialize(ar)) {
        return false;
    }
    auto& renderer = impl->GetSystem();
    if (state.version >= 3) {
        std::string error;
        if (!renderer.ValidateRoutingForSaveState(state.routing, error)) {
            LOG_ERROR(Service_Audio, "Save state: IAudioRenderer routing not restored: {}", error);
            return false;
        }
    }
    if (state.version >= 2) {
        AudioCore::Renderer::System::VoiceSaveState voices{
            state.pool_base, state.pool_count, state.voice_count, state.info_size,
            state.state_size, std::move(state.infos), std::move(state.cpu_states),
            std::move(state.dsp_states)};
        std::string error;
        if (!renderer.ValidateVoicesForSaveState(voices, error)) {
            LOG_ERROR(Service_Audio, "Save state: IAudioRenderer voices not restored: {}", error);
            return false;
        }
        if (!renderer.RestoreVoicesForSaveState(voices, error)) {
            LOG_ERROR(Service_Audio, "Save state: IAudioRenderer voices not restored: {}", error);
            return false;
        }
        LOG_INFO(Service_Audio, "Save state: IAudioRenderer {} voices restored", state.voice_count);
    }
    if (state.version >= 3) {
        std::string error;
        if (!renderer.RestoreRoutingForSaveState(state.routing, error)) {
            LOG_ERROR(Service_Audio, "Save state: IAudioRenderer routing not restored: {}", error);
            return false;
        }
    }
    renderer.SetRenderingTimeLimit(state.rendering_time_limit);
    renderer.SetVoiceDropParameter(state.voice_drop);
    renderer.SetAdoptAttachedPools(true);
    if (state.active != 0 && !renderer.IsActive()) {
        impl->Start();
    }
    LOG_INFO(Service_Audio, "Save state: IAudioRenderer restored: {}, time limit {}, voice drop {}; "
                            "attached pools are adopted at the next update",
             state.active != 0 ? "running" : "stopped", state.rendering_time_limit,
             state.voice_drop);
    return true;
}

Result IAudioRenderer::Start() {
    LOG_DEBUG(Service_Audio, "called");
    impl->Start();
    R_SUCCEED();
}

Result IAudioRenderer::Stop() {
    LOG_DEBUG(Service_Audio, "called");
    impl->Stop();
    R_SUCCEED();
}

Result IAudioRenderer::QuerySystemEvent(OutCopyHandle<Kernel::KReadableEvent> out_event) {
    LOG_DEBUG(Service_Audio, "called");
    R_UNLESS(impl->GetSystem().GetExecutionMode() != AudioCore::ExecutionMode::Manual,
             Audio::ResultNotSupported);
    *out_event = &rendered_event->GetReadableEvent();
    R_SUCCEED();
}

Result IAudioRenderer::SetRenderingTimeLimit(u32 rendering_time_limit) {
    LOG_DEBUG(Service_Audio, "called");
    impl->GetSystem().SetRenderingTimeLimit(rendering_time_limit);
    ;
    R_SUCCEED();
}

Result IAudioRenderer::GetRenderingTimeLimit(Out<u32> out_rendering_time_limit) {
    LOG_DEBUG(Service_Audio, "called");
    *out_rendering_time_limit = impl->GetSystem().GetRenderingTimeLimit();
    R_SUCCEED();
}

Result IAudioRenderer::SetVoiceDropParameter(f32 voice_drop_parameter) {
    LOG_DEBUG(Service_Audio, "called");
    impl->GetSystem().SetVoiceDropParameter(voice_drop_parameter);
    R_SUCCEED();
}

Result IAudioRenderer::GetVoiceDropParameter(Out<f32> out_voice_drop_parameter) {
    LOG_DEBUG(Service_Audio, "called");
    *out_voice_drop_parameter = impl->GetSystem().GetVoiceDropParameter();
    R_SUCCEED();
}

}
