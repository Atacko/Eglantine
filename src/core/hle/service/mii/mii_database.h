// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2023 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "core/hle/result.h"
#include "core/hle/service/mii/types/store_data.h"

namespace Service::Mii {

constexpr std::size_t MaxDatabaseLength{100};
constexpr u32 MiiMagic{0xa523b78f};
constexpr u32 DatabaseMagic{0x4244464e};

class NintendoFigurineDatabase {
public:
    u8 GetDatabaseLength() const;

    bool IsFull() const;

    StoreData Get(std::size_t index) const;

    u32 GetCount(const DatabaseSessionMetadata& metadata) const;

    bool GetIndexByCreatorId(u32& out_index, const Common::UUID& create_id) const;

    Result Move(u32 current_index, u32 new_index);

    void Replace(u32 index, const StoreData& store_data);

    void Add(const StoreData& store_data);

    void Delete(u32 index);

    void CleanDatabase();

    void CorruptCrc();

    Result CheckIntegrity();

private:
    u16 GenerateDatabaseCrc();

    u32 magic{};
    std::array<StoreData, MaxDatabaseLength> miis{};
    u8 version{};
    u8 database_length{};
    u16 crc{};
};
static_assert(sizeof(NintendoFigurineDatabase) == 0x1A98,
              "NintendoFigurineDatabase has incorrect size.");

};
