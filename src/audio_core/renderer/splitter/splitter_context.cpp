// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2022 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include <array>
#include <vector>

#include <fmt/format.h>

#include "audio_core/common/audio_renderer_parameter.h"
#include "audio_core/common/workbuffer_allocator.h"
#include "audio_core/renderer/behavior/behavior_info.h"
#include "audio_core/renderer/splitter/splitter_context.h"
#include "common/savestate/archive.h"
#include "common/alignment.h"

namespace AudioCore::Renderer {

SplitterDestinationData* SplitterContext::GetDestinationData(const s32 splitter_id,
                                                             const s32 destination_id) {
    return splitter_infos[splitter_id].GetData(destination_id);
}

SplitterInfo& SplitterContext::GetInfo(const s32 splitter_id) {
    return splitter_infos[splitter_id];
}

u32 SplitterContext::GetDataCount() const {
    return destinations_count;
}

u32 SplitterContext::GetInfoCount() const {
    return info_count;
}

SplitterDestinationData& SplitterContext::GetData(const u32 index) {
    return splitter_destinations[index];
}

void SplitterContext::Setup(std::span<SplitterInfo> splitter_infos_, const u32 splitter_info_count_,
                            SplitterDestinationData* splitter_destinations_,
                            const u32 destination_count_, const bool splitter_bug_fixed_,
                            const BehaviorInfo& behavior) {
    splitter_infos = splitter_infos_;
    info_count = splitter_info_count_;
    splitter_destinations = splitter_destinations_;
    destinations_count = destination_count_;
    splitter_bug_fixed = splitter_bug_fixed_;
    splitter_prev_volume_reset_supported = behavior.IsSplitterPrevVolumeResetSupported();
    splitter_biquad_param_supported = behavior.IsBiquadFilterParameterForSplitterEnabled();
    splitter_float_coeff_supported = behavior.IsSplitterDestinationV2bSupported();
}

bool SplitterContext::UsingSplitter() const {
    return splitter_infos.size() > 0 && info_count > 0 && splitter_destinations != nullptr &&
           destinations_count > 0;
}

void SplitterContext::ClearAllNewConnectionFlag() {
    for (s32 i = 0; i < info_count; i++) {
        splitter_infos[i].SetNewConnectionFlag();
    }
}

bool SplitterContext::Initialize(const BehaviorInfo& behavior,
                                 const AudioRendererParameterInternal& params,
                                 WorkbufferAllocator& allocator) {
    if (behavior.IsSplitterSupported() && params.splitter_infos > 0 &&
        params.splitter_destinations > 0) {
        splitter_infos = allocator.Allocate<SplitterInfo>(params.splitter_infos, 0x10);

        for (u32 i = 0; i < params.splitter_infos; i++) {
            std::construct_at<SplitterInfo>(&splitter_infos[i], static_cast<s32>(i));
        }

        if (splitter_infos.size() == 0) {
            splitter_infos = {};
            return false;
        }

        splitter_destinations =
            allocator.Allocate<SplitterDestinationData>(params.splitter_destinations, 0x10).data();

        for (s32 i = 0; i < params.splitter_destinations; i++) {
            std::construct_at<SplitterDestinationData>(&splitter_destinations[i], i);
        }

        if (params.splitter_destinations <= 0) {
            splitter_infos = {};
            splitter_destinations = nullptr;
            return false;
        }

        Setup(splitter_infos, params.splitter_infos, splitter_destinations,
              params.splitter_destinations, behavior.IsSplitterBugFixed(), behavior);
    }
    return true;
}

bool SplitterContext::Update(const u8* input) {
    auto in_params{reinterpret_cast<const InParameterHeader*>(input)};

    if (destinations_count == 0 || info_count == 0) {
        return true;
    }

    if (in_params->magic != GetSplitterInParamHeaderMagic()) {
        return false;
    }

    for (auto& splitter_info : splitter_infos) {
        splitter_info.ClearNewConnectionFlag();
    }

    u32 offset{sizeof(InParameterHeader)};
    offset = UpdateInfo(input, offset, in_params->info_count);
    offset = UpdateData(input, offset, in_params->destination_count);
    return true;
}

u32 SplitterContext::UpdateInfo(const u8* input, u32 offset, const u32 splitter_count) {
    for (u32 i = 0; i < splitter_count; i++) {
        auto info_header{reinterpret_cast<const SplitterInfo::InParameter*>(input + offset)};

        if (info_header->magic != GetSplitterInfoMagic()) {
            continue;
        }

        if (info_header->id < 0 || info_header->id > info_count) {
            break;
        }

        auto& info{splitter_infos[info_header->id]};
        RecomposeDestination(info, info_header);

        offset += info.Update(info_header);
    }

    return offset;
}

u32 SplitterContext::UpdateData(const u8* input, u32 offset, const u32 count) {
    for (u32 i = 0; i < count; i++) {
        // Version selection based on feature flags:
        // - REV12: integer biquad params (Version2a)
        // - REV15: float coeff/biquad v2b
        // - older: no biquad fields
        if (!splitter_biquad_param_supported) {
            const auto* data_header =
                reinterpret_cast<const SplitterDestinationData::InParameter*>(input + offset);

            if (data_header->magic != GetSplitterSendDataMagic()) {
                continue;
            }
            if (data_header->id < 0 || data_header->id > destinations_count) {
                continue;
            }

            auto modified_params = *data_header;
            if (!splitter_prev_volume_reset_supported) {
                modified_params.reset_prev_volume = false;
            }
            splitter_destinations[data_header->id].Update(modified_params);
            offset += sizeof(SplitterDestinationData::InParameter);
        } else if (!splitter_float_coeff_supported) {
            // Version 2a: struct contains legacy fixed-point biquad filter fields (REV12+)
            const auto* data_header_v2a =
                reinterpret_cast<const SplitterDestinationData::InParameterVersion2a*>(input +
                                                                                       offset);

            if (data_header_v2a->magic != GetSplitterSendDataMagic()) {
                continue;
            }
            if (data_header_v2a->id < 0 || data_header_v2a->id > destinations_count) {
                continue;
            }

            // Map common fields to the base format
            SplitterDestinationData::InParameter mapped{};
            mapped.magic = data_header_v2a->magic;
            mapped.id = data_header_v2a->id;
            mapped.mix_volumes = data_header_v2a->mix_volumes;
            mapped.mix_id = data_header_v2a->mix_id;
            mapped.in_use = data_header_v2a->in_use;
            mapped.reset_prev_volume =
                splitter_prev_volume_reset_supported ? data_header_v2a->reset_prev_volume : false;

            auto& destination = splitter_destinations[data_header_v2a->id];
            destination.Update(mapped);

            // Convert legacy fixed-point biquad params into float representation
            auto biquad_filters = destination.GetBiquadFilters();
            for (size_t filter_idx = 0; filter_idx < MaxBiquadFilters; filter_idx++) {
                const auto& legacy = data_header_v2a->biquad_filters[filter_idx];
                auto& out = biquad_filters[filter_idx];
                out.enabled = legacy.enabled;
                // s16 fixed-point scale: use Q14 like voices (b and a are s16, 1.0 ~= 1<<14)
                constexpr float scale = 1.0f / static_cast<float>(1 << 14);
                out.numerator[0] = static_cast<float>(legacy.b[0]) * scale;
                out.numerator[1] = static_cast<float>(legacy.b[1]) * scale;
                out.numerator[2] = static_cast<float>(legacy.b[2]) * scale;
                out.denominator[0] = static_cast<float>(legacy.a[0]) * scale;
                out.denominator[1] = static_cast<float>(legacy.a[1]) * scale;
            }

            offset += static_cast<u32>(sizeof(SplitterDestinationData::InParameterVersion2a));
        } else {
            // Version 2b: struct contains extra biquad filter fields with float coeffs
            const auto* data_header_v2b =
                reinterpret_cast<const SplitterDestinationData::InParameterVersion2b*>(input +
                                                                                       offset);

            if (data_header_v2b->magic != GetSplitterSendDataMagic()) {
                continue;
            }
            if (data_header_v2b->id < 0 || data_header_v2b->id > destinations_count) {
                continue;
            }

            // Map common fields to the old format
            SplitterDestinationData::InParameter mapped{};
            mapped.magic = data_header_v2b->magic;
            mapped.id = data_header_v2b->id;
            mapped.mix_volumes = data_header_v2b->mix_volumes;
            mapped.mix_id = data_header_v2b->mix_id;
            mapped.in_use = data_header_v2b->in_use;
            mapped.reset_prev_volume =
                splitter_prev_volume_reset_supported ? data_header_v2b->reset_prev_volume : false;

            // Store biquad filters from V2b (REV15+)
            auto& destination = splitter_destinations[data_header_v2b->id];
            destination.Update(mapped);

            // Copy biquad filter parameters
            auto biquad_filters = destination.GetBiquadFilters();
            for (size_t filter_idx = 0; filter_idx < MaxBiquadFilters; filter_idx++) {
                biquad_filters[filter_idx] = data_header_v2b->biquad_filters[filter_idx];
            }

            offset += static_cast<u32>(sizeof(SplitterDestinationData::InParameterVersion2b));
        }
    }

    return offset;
}

void SplitterContext::UpdateInternalState() {
    for (s32 i = 0; i < info_count; i++) {
        splitter_infos[i].UpdateInternalState();
    }
}

void SplitterContext::RecomposeDestination(SplitterInfo& out_info,
                                           const SplitterInfo::InParameter* info_header) {
    auto destination{out_info.GetData(0)};
    while (destination != nullptr) {
        auto dest{destination->GetNext()};
        destination->SetNext(nullptr);
        destination = dest;
    }
    out_info.SetDestinations(nullptr);

    auto dest_count{info_header->destination_count};
    if (!splitter_bug_fixed) {
        dest_count = (std::min)(dest_count, GetDestCountPerInfoForCompat());
    }

    if (dest_count == 0) {
        return;
    }

    std::span<const u32> destination_ids{reinterpret_cast<const u32*>(&info_header[1]), dest_count};

    auto head{&splitter_destinations[destination_ids[0]]};
    auto current_destination{head};
    for (u32 i = 1; i < dest_count; i++) {
        auto next_destination{&splitter_destinations[destination_ids[i]]};
        current_destination->SetNext(next_destination);
        current_destination = next_destination;
    }

    out_info.SetDestinations(head);
    out_info.SetDestinationCount(dest_count);
}

u32 SplitterContext::GetDestCountPerInfoForCompat() const {
    if (info_count <= 0) {
        return 0;
    }
    return static_cast<u32>(destinations_count / info_count);
}

u64 SplitterContext::CalcWorkBufferSize(const BehaviorInfo& behavior,
                                        const AudioRendererParameterInternal& params) {
    u64 size{0};
    if (!behavior.IsSplitterSupported()) {
        return size;
    }

    size += params.splitter_destinations * sizeof(SplitterDestinationData) +
            params.splitter_infos * sizeof(SplitterInfo);

    if (behavior.IsSplitterBugFixed()) {
        size += Common::AlignUp(params.splitter_destinations * sizeof(u32), 0x10);
    }
    return size;
}

namespace {
struct SavedSplitter {
    u32 sample_rate;
    u32 destination_count;
    u32 channel_count;
    s32 first_destination; ///< Index into the destination array, -1 for none
    u8 has_new_connection;
    u8 reserved[7];
};
struct SavedDestination {
    s32 destination_id;
    s32 next; ///< Index, -1 for none
    std::array<f32, MaxMixBuffers> mix_volumes;
    std::array<f32, MaxMixBuffers> prev_mix_volumes;
    std::array<SplitterDestinationData::BiquadFilterParameter2, MaxBiquadFilters> biquad_filters;
    u8 in_use;
    u8 need_update;
    u8 reserved[6];
};
} // namespace

void SplitterContext::CaptureForSaveState(Common::SaveState::Archive& ar) const {
    const auto index_of = [this](const SplitterDestinationData* d) -> s32 {
        return d == nullptr ? -1 : static_cast<s32>(d - splitter_destinations);
    };
    std::vector<SavedSplitter> infos;
    for (s32 i = 0; i < info_count; ++i) {
        const auto& info = splitter_infos[i];
        infos.push_back({info.sample_rate, info.destination_count, info.channel_count,
                         index_of(info.destinations), u8(info.has_new_connection), {}});
    }
    std::vector<SavedDestination> destinations;
    for (s32 i = 0; i < destinations_count; ++i) {
        const auto& d = splitter_destinations[i];
        destinations.push_back({d.destination_id, index_of(d.next), d.mix_volumes,
                                d.prev_mix_volumes, d.biquad_filters, u8(d.in_use),
                                u8(d.need_update), {}});
    }
    ar.Do(infos);
    ar.Do(destinations);
}

bool SplitterContext::RestoreForSaveState(Common::SaveState::Archive& ar, s32 mix_count,
                                          std::string& error) {
    std::vector<SavedSplitter> infos;
    std::vector<SavedDestination> destinations;
    ar.Do(infos);
    ar.Do(destinations);
    if (!ar.Ok()) {
        error = "splitter data is damaged";
        return false;
    }
    if (ar.Remaining() != 0) {
        error = "routing data has trailing bytes";
        return false;
    }
    if (info_count < 0 || destinations_count < 0 ||
        infos.size() != static_cast<size_t>(info_count) ||
        destinations.size() != static_cast<size_t>(destinations_count)) {
        error = fmt::format("{} splitters and {} destinations saved, this renderer has {} and {}",
                            infos.size(), destinations.size(), info_count, destinations_count);
        return false;
    }
    const auto valid = [this](s32 index) { return index >= -1 && index < destinations_count; };
    for (const auto& info : infos) {
        if (!valid(info.first_destination)) {
            error = "a splitter links to a destination out of range";
            return false;
        }
    }
    for (const auto& d : destinations) {
        if (!valid(d.next)) {
            error = "a splitter destination links out of range";
            return false;
        }
        if (d.destination_id != UnusedMixId &&
            (d.destination_id < 0 || d.destination_id >= mix_count)) {
            error = "a splitter destination names a mix out of range";
            return false;
        }
    }
    const auto chain_ok = [&](s32 start) {
        s32 steps = 0;
        for (s32 i = start; i >= 0; i = destinations[i].next) {
            if (++steps > destinations_count) {
                return false;
            }
        }
        return true;
    };
    for (const auto& info : infos) {
        if (!chain_ok(info.first_destination)) {
            error = "a splitter destination chain loops";
            return false;
        }
    }
    const auto at = [this](s32 index) {
        return index < 0 ? nullptr : &splitter_destinations[index];
    };
    for (s32 i = 0; i < info_count; ++i) {
        auto& info = splitter_infos[i];
        const auto& saved = infos[i];
        info.sample_rate = saved.sample_rate;
        info.destination_count = saved.destination_count;
        info.channel_count = saved.channel_count;
        info.destinations = at(saved.first_destination);
        info.has_new_connection = saved.has_new_connection != 0;
    }
    for (s32 i = 0; i < destinations_count; ++i) {
        auto& d = splitter_destinations[i];
        const auto& saved = destinations[i];
        d.destination_id = saved.destination_id;
        d.next = at(saved.next);
        d.mix_volumes = saved.mix_volumes;
        d.prev_mix_volumes = saved.prev_mix_volumes;
        d.biquad_filters = saved.biquad_filters;
        d.in_use = saved.in_use != 0;
        d.need_update = saved.need_update != 0;
    }
    return true;
}

} // namespace AudioCore::Renderer
