// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2018 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include <memory>

#include "core/hle/service/mig/mig.h"
#include "core/hle/service/server_manager.h"
#include "core/hle/service/service.h"

namespace Service::Migration {

class MIG_USR final : public ServiceFramework<MIG_USR> {
public:
    explicit MIG_USR(Core::System& system_) : ServiceFramework{system_, "mig:usr"} {
        // clang-format off
        static const FunctionInfo functions[] = {
            {0, nullptr, "Unknown0"},
            {1, nullptr, "Unknown1"},
            {2, nullptr, "Unknown2"},
            {10, nullptr, "TryGetLastMigrationInfo"},
            {11, nullptr, "Unknown11"},
            {100, nullptr, "CreateUserMigrationServer"},
            {101, nullptr, "ResumeUserMigrationServer"},
            {200, nullptr, "CreateUserMigrationClient"},
            {201, nullptr, "ResumeUserMigrationClient"},
            {1001, nullptr, "GetSaveDataMigrationPolicyInfoAsync"},
            {1010, nullptr, "TryGetLastSaveDataMigrationInfo"},
            {1100, nullptr, "CreateSaveDataMigrationServer"},
            {1101, nullptr, "ResumeSaveDataMigrationServer"},
            {1110, nullptr, "Unknown1101"},
            {1200, nullptr, "CreateSaveDataMigrationClient"},
            {1201, nullptr, "ResumeSaveDataMigrationClient"},
            {2001, nullptr, "Unknown2001"},
            {2010, nullptr, "Unknown2010"},
            {2100, nullptr, "Unknown2100"},
            {2110, nullptr, "Unknown2110"},
            {2200, nullptr, "Unknown2200"},
            {2210, nullptr, "Unknown2210"},
            {2220, nullptr, "Unknown2220"},
            {2230, nullptr, "Unknown2230"},
            {2231, nullptr, "Unknown2231"},
            {2232, nullptr, "Unknown2232"},
            {2233, nullptr, "Unknown2233"},
            {2234, nullptr, "Unknown2234"},
            {2250, nullptr, "Unknown2250"},
            {2260, nullptr, "Unknown2260"},
            {2270, nullptr, "Unknown2270"},
            {2280, nullptr, "Unknown2280"},
            {2300, nullptr, "Unknown2300"},
            {2310, nullptr, "Unknown2310"},
            {2400, nullptr, "Unknown2400"},
            {2420, nullptr, "Unknown2420"},
        };
        // clang-format on

        RegisterHandlers(functions);
    }
};

void LoopProcess(Core::System& system) {
    auto server_manager = std::make_unique<ServerManager>(system);

    server_manager->RegisterNamedService("mig:user", std::make_shared<MIG_USR>(system));
    ServerManager::RunServer(std::move(server_manager));
}

}
