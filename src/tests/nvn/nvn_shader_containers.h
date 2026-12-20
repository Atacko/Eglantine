// SPDX-FileCopyrightText: Copyright (c) 2026 seedds (nxnative)
// SPDX-FileCopyrightText: Copyright 2026 Vortex727 (FUKKO)
// SPDX-License-Identifier: GPL-3.0-or-later AND MIT


#pragma once

#include <cstddef>
#include <filesystem>
#include <span>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

#include "common/common_types.h"

namespace VideoCommon::Nvn::Containers {

inline constexpr u32 ControlMagic = 0x98761234;
inline constexpr u32 ControlVersion = 0xc9;
inline constexpr size_t ControlKeyBytes = 0x48;
inline constexpr u32 ControlSize = 0xd8;

struct ExtractedShader {
    std::string source;
    std::string kind;
    u32 stage_byte = 0;
    std::vector<u8> control;
    std::vector<u8> code;
    std::string key;
};

struct Failure {
    std::string source;
    std::string reason;
};

struct ScanOutput {
    std::vector<ExtractedShader> shaders;
    std::vector<Failure> failures;
    size_t duplicates = 0;
    std::unordered_set<std::string> seen_keys;
};

void ScanBlob(std::span<const u8> blob, const std::string& label, ScanOutput& out);

bool ScanFile(const std::filesystem::path& file, const std::string& label, ScanOutput& out);

void ScanRoot(const std::filesystem::path& root, ScanOutput& out);

std::string ShaderKey(std::span<const u8> control, std::span<const u8> code);

std::string Sha256Hex(std::span<const u8> data);


std::vector<u8> MakeControl(u32 stage_byte, u32 code_bytes_total, u32 inst_bytes);

std::vector<u8> MakeCode(size_t size, u32 seed);

struct BnshStage {
    u32 slot = 0;
    std::vector<u8> control;
    std::vector<u8> code;
};
using BnshVariation = std::vector<BnshStage>;

std::vector<u8> MakeBnsh(std::span<const BnshVariation> variations);

std::vector<u8> MakeSarc(std::span<const std::pair<std::string, std::vector<u8>>> members,
                         bool big_endian = false);

struct BahsEntry {
    std::vector<u8> control;
    std::vector<u8> code;
};
std::vector<u8> MakeBahs(std::span<const BahsEntry> entries);

std::vector<u8> MakeNdsr(std::span<const BahsEntry> shaders);

std::vector<u8> MakeSeadPrimitiveDrawer(const BahsEntry& vertex, const BahsEntry& pixel);

std::vector<u8> ZstdCompress(std::span<const u8> data, bool record_content_size = true);

}
