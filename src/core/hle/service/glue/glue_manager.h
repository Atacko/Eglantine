// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2019 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <map>
#include <vector>
#include "common/common_types.h"
#include "core/file_sys/romfs_factory.h"
#include "core/hle/result.h"

namespace Service::Glue {

struct ApplicationLaunchProperty {
    u64 title_id;
    u32 version;
    FileSys::StorageId base_game_storage_id;
    FileSys::StorageId update_storage_id;
    u8 program_index;
    u8 reserved;
};
static_assert(sizeof(ApplicationLaunchProperty) == 0x10,
              "ApplicationLaunchProperty has incorrect size.");

class ARPManager {
public:
    ARPManager();
    ~ARPManager();

    Result GetLaunchProperty(ApplicationLaunchProperty* out_launch_property, u64 title_id) const;

    Result GetControlProperty(std::vector<u8>* out_control_property, u64 title_id) const;

    Result Register(u64 title_id, ApplicationLaunchProperty launch, std::vector<u8> control);

    Result Unregister(u64 title_id);

    void ResetAll();

private:
    struct MapEntry;
    std::map<u64, MapEntry> entries;
};

}
