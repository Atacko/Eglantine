// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <functional>
#include <memory>
#include <span>
#include <stdexcept>
#include <stop_token>
#include <string>
#include <string_view>
#include <unordered_map>

#include "common/common_types.h"

struct ZSTD_DDict_s;

namespace VideoCommon::ShaderWarm {


class ArchiveError : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

enum class ProgramStage : u8 {
    Vertex,
    TessControl,
    TessEval,
    Geometry,
    Fragment,
    Compute,
    Task,
    Mesh,
    Other,
};

struct ShaderRecord {
    ProgramStage stage{};
    std::span<const u8> code;
    std::span<const u8> control;
};

class ZstdDictionaries {
public:
    ZstdDictionaries();
    ~ZstdDictionaries();
    ZstdDictionaries(const ZstdDictionaries&) = delete;
    ZstdDictionaries& operator=(const ZstdDictionaries&) = delete;

    void Load(std::span<const u8> pack);

    [[nodiscard]] const ZSTD_DDict_s* Find(u32 id) const;
    [[nodiscard]] size_t Count() const {
        return dictionaries.size();
    }

private:
    std::unordered_map<u32, ZSTD_DDict_s*> dictionaries;
};

enum class GameFileKind : u8 {
    Other,
    ShaderArchive,
    Effect,
    ZstdDictionaries,
};

[[nodiscard]] GameFileKind ClassifyGameFile(std::string_view path);

void WalkArchive(std::span<const u8> data, const std::string& name,
                 const ZstdDictionaries* dictionaries,
                 const std::function<void(const ShaderRecord&)>& on_record,
                 const std::function<void(const std::string&)>& on_member_error,
                 std::stop_token stop = {});

}
