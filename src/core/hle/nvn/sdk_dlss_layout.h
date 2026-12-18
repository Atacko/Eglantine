// SPDX-FileCopyrightText: Copyright 2026 Vortex727 (FUKKO)
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <optional>
#include <span>
#include <string>

#include "common/common_types.h"

namespace Core::NvnHle {

struct DlssNetworkLayout {
    const char* sdk;
    u32 size;
    u32 storage_device;
    u32 storage;
    u32 storage_size;
    u32 max_evaluation_entries;
    u32 method;
    u32 ngx_flags;
    u32 quality;
    u32 preset;
    u32 optimal;
    u32 output;
    u32 output_subrects;
    u32 min_render;
    u32 max_render;
    u32 current_output;
    u32 initial_output;
    u32 flags;
};

inline constexpr u32 DlssNetworkDevice = 0x08;
inline constexpr u32 DlssNetworkTexturePool = 0x10;
inline constexpr u32 DlssNetworkTextureIds = 0x18;
inline constexpr u32 DlssNetworkHandle = 0xa0;
inline constexpr u32 DlssTextureIdBytes = 0x80;
inline constexpr u32 MaxDlssNetworkSize = 0x258;

[[nodiscard]] std::span<const DlssNetworkLayout> KnownDlssNetworkLayouts();
[[nodiscard]] const DlssNetworkLayout* FindDlssNetworkLayout(u32 size);

struct DlssLayout {
    u32 builder_size;
    u32 parameters_size;
    const DlssNetworkLayout* network;
};
[[nodiscard]] DlssLayout NewestDlssLayout();

struct SdkDlssSizes {
    u32 builder{};
    u32 network{};
    u32 parameters{};
    u64 builder_set_defaults{};
    u64 network_initialize{};
    u64 parameters_set_defaults{};
};

[[nodiscard]] std::optional<SdkDlssSizes> ReadSdkDlssSizes(std::span<const u8> image,
                                                           std::span<const std::string> proc_names,
                                                           std::span<const u64> impl_tables);

[[nodiscard]] DlssLayout DlssLayoutFor(const SdkDlssSizes& sizes);

}
