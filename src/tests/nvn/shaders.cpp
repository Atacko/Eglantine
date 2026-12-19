// SPDX-FileCopyrightText: Copyright (c) 2026 seedds (nxnative)
// SPDX-FileCopyrightText: Copyright 2026 Vortex727 (FUKKO)
// SPDX-License-Identifier: GPL-3.0-or-later AND MIT


#include <algorithm>
#include <array>
#include <cstring>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "shader_recompiler/backend/bindings.h"
#include "shader_recompiler/backend/spirv/emit_spirv.h"
#include "shader_recompiler/exception.h"
#include "shader_recompiler/frontend/ampere/control_flow.h"
#include "shader_recompiler/frontend/ampere/instruction.h"
#include "shader_recompiler/frontend/ampere/translate/translate.h"
#include "shader_recompiler/frontend/ir/basic_block.h"
#include "shader_recompiler/frontend/ir/ir_emitter.h"
#include "shader_recompiler/frontend/ir/program.h"
#include "shader_recompiler/host_translate_info.h"
#include "shader_recompiler/ir_opt/passes.h"
#include "shader_recompiler/object_pool.h"
#include "shader_recompiler/runtime_info.h"
#include "video_core/nvn/shader/nvn_descriptor_layout.h"
#include "video_core/nvn/shader/nvn_driver_layout.h"
#include "video_core/nvn/shader/nvn_handle_program.h"
#include "video_core/nvn/shader/nvn_program_map.h"

namespace {

using Shader::Ampere::Instruction;
using namespace VideoCommon::Nvn;

constexpr u32 RoundUp(u32 value, u32 alignment) {
    return (value + alignment - 1) / alignment * alignment;
}

void Put32(std::vector<u8>& bytes, size_t offset, u32 value) {
    std::memcpy(bytes.data() + offset, &value, sizeof(value));
}

u32 SphType(ShaderStage stage) {
    switch (stage) {
    case ShaderStage::Vertex:
        return 1;
    case ShaderStage::TessControl:
        return 2;
    case ShaderStage::TessEval:
        return 3;
    case ShaderStage::Geometry:
        return 4;
    default:
        return 5;
    }
}

struct Binary {
    std::vector<u8> control;
    std::vector<u8> code;

    [[nodiscard]] NvnProgramBinary View(ShaderStage stage) const {
        return {stage, control, code};
    }
};

std::vector<u8> MakeControl(u32 stage_byte, u32 inst_bytes, u32 c1_offset, u32 code_bytes,
                            size_t size = 0x100) {
    std::vector<u8> control(size, 0);
    Put32(control, 0, ControlMagic);
    Put32(control, 4, ControlVersion);
    Put32(control, 0x38, inst_bytes);
    Put32(control, 0x40, c1_offset);
    Put32(control, 0x44, code_bytes);
    control[0x4c] = 12;
    control[0x56] = static_cast<u8>(stage_byte);
    Put32(control, 0x58, 8);
    Put32(control, 0x5c, 4);
    Put32(control, 0x60, 2);
    return control;
}

Binary MakeBinary(ShaderStage stage, std::span<const Instruction> program,
                  std::span<const u32> c1 = {}) {
    const bool compute = stage == ShaderStage::Compute;
    const u32 header = compute ? 0 : GraphicsHeaderBytes;
    const u32 inst_bytes = header + static_cast<u32>(program.size() * sizeof(Instruction));
    const u32 c1_offset = RoundUp(inst_bytes, 0x100);
    const u32 code_bytes = c1_offset + static_cast<u32>(c1.size() * sizeof(u32));
    Binary binary;
    binary.control = MakeControl(static_cast<u32>(stage), inst_bytes, c1_offset, code_bytes);
    binary.code.assign(code_bytes, 0);
    if (!compute) {
        Put32(binary.code, 0, SphType(stage) << 10);
    }
    std::memcpy(binary.code.data() + header, program.data(), program.size_bytes());
    if (!c1.empty()) {
        std::memcpy(binary.code.data() + c1_offset, c1.data(), c1.size_bytes());
    }
    return binary;
}

constexpr Instruction Exit{{0x0000794d, 0, 0x03800000, 0}};

constexpr std::array<Instruction, 13> TwoTextureProgram{{
    {{0x00067ab9, 0x00815a00, 0x00000800, 0x000fe400}},
    {{0x00047ab9, 0x00805a00, 0x00000800, 0x000fe400}},
    {{0x00077ab9, 0x00805c00, 0x00000800, 0x000fe400}},
    {{0x06047292, 0x00000004, 0x0f8efc3f, 0x000fe400}},
    {{0x06067292, 0x00000007, 0x0f8efc3f, 0x000fc400}},
    {{0x3f057899, 0x00000014, 0x08011604, 0x000fe400}},
    {{0x3f077899, 0x00000014, 0x08011606, 0x000fe200}},
    {{0x00007308, 0x00000000, 0x00001000, 0x001e6400}},
    {{0x00047220, 0x00000001, 0x0041c000, 0x042fe200}},
    {{0x00057220, 0x00000005, 0x0041c000, 0x004fca00}},
    {{0x04087f60, 0x30000605, 0x081e03ff, 0x100f4200}},
    {{0x04067f60, 0x30000405, 0x081e01ff, 0x000f4200}},
    Exit,
}};

}

TEST_CASE("NVN control section parsing", "[nvn][shaders]") {
    std::string error;
    SECTION("fields of a well-formed graphics control") {
        const auto control = MakeControl(1, 0x180, 0x200, 0x240);
        const auto parsed = ParseControl(control, error);
        REQUIRE(parsed.has_value());
        CHECK(parsed->inst_bytes == 0x180);
        CHECK(parsed->c1_offset == 0x200);
        CHECK(parsed->code_bytes == 0x240);
        CHECK(parsed->register_count == 12);
        CHECK(parsed->stage_byte == 1);
        CHECK(parsed->thread_group == std::array<u32, 3>{8, 4, 2});
        CHECK_FALSE(parsed->has_compute_counts);
    }
    SECTION("compute counts derive the driver layout") {
        auto control = MakeControl(5, 0x100, 0x100, 0x100);
        control[0xa9] = 3;
        control[0xb1] = 2;
        control[0xb2] = 4;
        control[0xb3] = 1;
        control[0xb6] = 2;
        Put32(control, 0x64, 0x2a80);
        const u32 end = 0x20 + 2 * 0x10 + 4 * 0x10 + 8 + 2 * 8;
        control[0xba] = static_cast<u8>(end & 0xFF);
        control[0xbb] = static_cast<u8>(end >> 8);
        const auto parsed = ParseControl(control, error);
        REQUIRE(parsed.has_value());
        REQUIRE(parsed->has_compute_counts);
        const auto& layout = parsed->compute;
        CHECK(layout.uniform_offset == 0x20);
        CHECK(layout.storage_offset == 0x40);
        CHECK(layout.texture_offset == 0x80);
        CHECK(layout.image_offset == 0x88);
        CHECK(layout.end_offset == end);
        CHECK(layout.total_matches);
        const auto tables = layout.HandleTables();
        CHECK(tables.texture_offset == 0x80);
        CHECK(tables.image_count == 2);
        CHECK(parsed->shared_memory_bytes == 0x2a80);
    }
    SECTION("odd push-constant blocks: the declared totals of Ocarina of Time's shaders") {
        struct Case {
            u8 push_words, uniforms, storages, textures, images;
            u32 declared_total, texture_offset;
        };
        for (const Case& c : {Case{15, 0, 0, 3, 1, 0x70, 0x50},
                              Case{29, 11, 9, 7, 2, 0x218, 0x1d0}}) {
            auto control = MakeControl(5, 0x100, 0x100, 0x100);
            control[0xa9] = c.push_words;
            control[0xb1] = c.uniforms;
            control[0xb2] = c.storages;
            control[0xb3] = c.textures;
            control[0xb6] = c.images;
            control[0xba] = static_cast<u8>(c.declared_total & 0xFF);
            control[0xbb] = static_cast<u8>(c.declared_total >> 8);
            const auto parsed = ParseControl(control, error);
            REQUIRE(parsed.has_value());
            const auto& layout = parsed->compute;
            CHECK(layout.uniform_offset % 0x10 == 0);
            CHECK(layout.texture_offset == c.texture_offset);
            CHECK(layout.end_offset == c.declared_total);
            CHECK(layout.total_matches);
        }
    }
    SECTION("handles of the 15-word shader classify at the aligned table offsets") {
        auto control = MakeControl(5, 0x100, 0x100, 0x100);
        control[0xa9] = 15;
        control[0xb3] = 3;
        control[0xb6] = 1;
        const auto parsed = ParseControl(control, error);
        REQUIRE(parsed.has_value());
        const auto tables = parsed->compute.HandleTables();
        const auto texture1 = ClassifyHandleWord(DriverBank, 0x58, HandleWant::Texture, &tables);
        CHECK(texture1.source == HandleSource::ComputeTexture);
        CHECK(texture1.slot == 1);
        const auto texture2 = ClassifyHandleWord(DriverBank, 0x60, HandleWant::Texture, &tables);
        CHECK(texture2.source == HandleSource::ComputeTexture);
        CHECK(texture2.slot == 2);
        const auto image0 = ClassifyHandleWord(DriverBank, 0x68, HandleWant::Image, &tables);
        CHECK(image0.source == HandleSource::ComputeImage);
        CHECK(image0.slot == 0);
    }
    SECTION("separate textures and samplers: the declared totals of Elden Ring's shaders") {
        struct Case {
            u8 uniforms, storages, separate_textures, separate_samplers, images;
            u32 declared_total, image_offset;
        };
        for (const Case& c : {Case{1, 0, 2, 3, 2, 0x58, 0x48}, Case{1, 0, 4, 13, 2, 0xb8, 0xa8},
                              Case{1, 0, 9, 10, 4, 0xd8, 0xb8}, Case{2, 1, 17, 10, 0, 0x118, 0x118},
                              Case{14, 3, 35, 8, 0, 0x278, 0x278}}) {
            auto control = MakeControl(5, 0x100, 0x100, 0x100);
            control[0xb1] = c.uniforms;
            control[0xb2] = c.storages;
            control[0xb4] = c.separate_textures;
            control[0xb5] = c.separate_samplers;
            control[0xb6] = c.images;
            control[0xba] = static_cast<u8>(c.declared_total & 0xFF);
            control[0xbb] = static_cast<u8>(c.declared_total >> 8);
            const auto parsed = ParseControl(control, error);
            REQUIRE(parsed.has_value());
            const auto& layout = parsed->compute;
            CHECK(layout.image_offset == c.image_offset);
            CHECK(layout.end_offset == c.declared_total);
            CHECK(layout.total_matches);
            const auto tables = layout.HandleTables();
            const auto texture =
                ClassifyHandleWord(DriverBank, layout.separate_texture_offset + 8,
                                   HandleWant::Texture, &tables);
            CHECK(texture.source == HandleSource::SeparateTexture);
            CHECK(texture.slot == 1);
            const auto sampler =
                ClassifyHandleWord(DriverBank, layout.separate_sampler_offset + 16,
                                   HandleWant::Texture, &tables);
            CHECK(sampler.source == HandleSource::SeparateSampler);
            CHECK(sampler.slot == 2);
            if (c.images != 0) {
                const auto image = ClassifyHandleWord(DriverBank, layout.image_offset + 8,
                                                      HandleWant::Image, &tables);
                CHECK(image.source == HandleSource::ComputeImage);
                CHECK(image.slot == 1);
            }
        }
    }
    SECTION("errors are reported, not thrown") {
        CHECK_FALSE(ParseControl(std::vector<u8>(0x20, 0), error));
        CHECK(error.find("control section is 32 bytes") != std::string::npos);

        auto control = MakeControl(1, 0x180, 0x200, 0x240);
        Put32(control, 0, 0x1234);
        CHECK_FALSE(ParseControl(control, error));
        CHECK(error.find("bad control magic") != std::string::npos);

        control = MakeControl(1, 0x180, 0x200, 0x240);
        Put32(control, 4, 0xc8);
        CHECK_FALSE(ParseControl(control, error));
        CHECK(error.find("unsupported control version") != std::string::npos);

        control = MakeControl(9, 0x180, 0x200, 0x240);
        CHECK_FALSE(ParseControl(control, error));
        CHECK(error.find("bad stage byte") != std::string::npos);

        control = MakeControl(1, 0x180, 0x300, 0x240);
        CHECK_FALSE(ParseControl(control, error));
        CHECK(error.find("c1 offset") != std::string::npos);

        control = MakeControl(1, 0x280, 0x200, 0x240);
        CHECK_FALSE(ParseControl(control, error));
        CHECK(error.find("instruction bytes") != std::string::npos);

        control = MakeControl(5, 0x100, 0x100, 0x100, 0xa0);
        CHECK_FALSE(ParseControl(control, error));
        CHECK(error.find("compute control section") != std::string::npos);
    }
}

TEST_CASE("NVN compute local memory comes from the control section", "[nvn][shaders]") {
    const std::array<Instruction, 1> program{Exit};
    auto binary = MakeBinary(ShaderStage::Compute, program);
    Put32(binary.control, 0x50, 0x2000);
    std::string error;
    const auto parsed = ParseControl(binary.control, error);
    REQUIRE(parsed.has_value());
    CHECK(parsed->local_memory_per_warp_bytes == 0x2000);
    CHECK(parsed->LocalMemoryBytes() == 0x100);

    const auto lowered = PrepareNvnProgram(binary.View(ShaderStage::Compute));
    REQUIRE(lowered->error.empty());
    CHECK(NvnEnvironment{lowered}.LocalMemorySize() == 0x100);
    NvnEnvironmentOptions options;
    options.compute_local_memory_size = 0x40;
    CHECK(NvnEnvironment{lowered, options}.LocalMemorySize() == 0x40);

    auto none = MakeBinary(ShaderStage::Compute, program);
    const auto lowered_none = PrepareNvnProgram(none.View(ShaderStage::Compute));
    REQUIRE(lowered_none->error.empty());
    CHECK(NvnEnvironment{lowered_none}.LocalMemorySize() == 0);
    NvnShaderPools pools;
    NvnEnvironment env{lowered};
    const auto translated = TranslateNvnStage(pools, env, MakeReferenceHostInfo());
    CHECK(translated.local_memory_size == 0x100);
}

TEST_CASE("NVN handle word classification", "[nvn][shaders]") {
    struct Case {
        u32 bank;
        u32 offset;
        HandleWant want;
        HandleSource source;
        u32 slot;
    };
    using S = HandleSource;
    constexpr auto T = HandleWant::Texture;
    constexpr auto I = HandleWant::Image;
    const Case cases[] = {
        {2, 0x20, T, S::Combined, 0},
        {2, 0x118, T, S::Combined, 31},
        {2, 0x120, T, S::Combined, 32},
        {2, 0x120, I, S::Image, 0},
        {2, 0x158, I, S::Image, 7},
        {2, 0x160, T, S::Combined, 40},
        {2, 0x160, I, S::Unsupported, 0},
        {2, 0x118, I, S::Unsupported, 0},
        {2, 0x167, T, S::Unsupported, 0},
        {2, 0x164, T, S::Unsupported, 0},
        {2, 0x168, T, S::SeparateTexture, 0},
        {2, 0x168, I, S::Unsupported, 0},
        {2, 0x560, T, S::SeparateTexture, 127},
        {2, 0x568, T, S::SeparateSampler, 0},
        {2, 0x960, T, S::SeparateSampler, 127},
        {2, 0x968, T, S::Unsupported, 0},
        {2, 0x18, T, S::Unsupported, 0},
        {0, 0x20, T, S::Unsupported, 0},
        {1, 0x20, T, S::Unsupported, 0},
        {3, 0x40, T, S::UniformBuffer, 0},
        {7, 0x0, I, S::UniformBuffer, 4},
    };
    for (const Case& c : cases) {
        INFO("bank " << c.bank << " offset " << std::hex << c.offset);
        const auto result = ClassifyHandleWord(c.bank, c.offset, c.want);
        CHECK(result.source == c.source);
        if (c.source != S::Unsupported) {
            CHECK(result.slot == c.slot);
            CHECK(result.reason.empty());
        } else {
            CHECK_FALSE(result.reason.empty());
        }
    }
    const ComputeHandleTables tables{0x7c, 2, 0x8c, 3};
    CHECK(ClassifyHandleWord(0, 0x84, T, &tables).source == S::ComputeTexture);
    CHECK(ClassifyHandleWord(0, 0x84, T, &tables).slot == 1);
    CHECK(ClassifyHandleWord(0, 0x80, T, &tables).source == S::Unsupported);
    CHECK(ClassifyHandleWord(0, 0x94, I, &tables).source == S::ComputeImage);
    CHECK(ClassifyHandleWord(0, 0x94, I, &tables).slot == 1);
    CHECK(ClassifyHandleWord(0, 0x94, T, &tables).source == S::ComputeImage);
    CHECK(ClassifyHandleWord(0, 0x94, T, &tables).slot == 1);
    CHECK(ClassifyHandleWord(0, 0x84, I, &tables).source == S::ComputeTexture);
    CHECK(HandleElement({S::Combined, 2, HandleBank, 0x30}, 3) ==
          HandleRef{S::Combined, 5, HandleBank, 0x48});
    CHECK(HandleElement({S::UniformBuffer, 6, 9, 0x300}, 2) ==
          HandleRef{S::UniformBuffer, 6, 9, 0x310});
    CHECK(ClassifyHandleWord(0, 0x98, I, &tables).source == S::Unsupported);
    CHECK(ClassifyHandleWord(0, 0xa4, I, &tables).source == S::Unsupported);
    CHECK(TextureIdOf(0x123abcde) == 0xabcde);
    CHECK(SamplerIdOf(0x123abcde) == 0x123);
    CHECK(MakeHandle(0xabcde, 0x123) == 0x123abcde);
    CHECK(SeparateSamplerWord(0x123) == 0x12300000);
}

TEST_CASE("NVN handle words are rebased into the global id space", "[nvn][shaders]") {
    constexpr u32 combined = 0x0050'0007;
    CHECK(RebaseHandleWord(combined, HandleWordKind::Texture, 100, 20) == 0x0190'006b);
    CHECK(RebaseHandleWord(0x0050'0000, HandleWordKind::Texture, 100, 20) == 0x0190'0000);
    CHECK(RebaseHandleWord(0x0000'0007, HandleWordKind::Texture, 100, 20) == 0x0000'006b);
    CHECK(RebaseHandleWord(0, HandleWordKind::Texture, 100, 20) == 0);
    CHECK(RebaseHandleWord(0x0050'0000, HandleWordKind::SeparateSampler, 100, 20) == 0x0190'0000);
    CHECK(RebaseHandleWord(0x0000'0007, HandleWordKind::SeparateSampler, 100, 20) == 7);
    CHECK(RebaseHandleWord(combined, HandleWordKind::Image, 100, 20) == 0x0050'006b);
    CHECK(RebaseHandleWord(combined, HandleWordKind::Texture, 0, 0) == combined);
}

TEST_CASE("NVN storage buffer slot math", "[nvn][shaders]") {
    struct Base {
        ShaderStage stage;
        u32 base;
    };
    const Base bases[] = {{ShaderStage::Vertex, 0x110},      {ShaderStage::TessControl, 0x210},
                          {ShaderStage::TessEval, 0x310},    {ShaderStage::Geometry, 0x410},
                          {ShaderStage::Fragment, 0x510},    {ShaderStage::Task, 0x670},
                          {ShaderStage::Mesh, 0x770},        {ShaderStage::Compute, 0x310}};
    for (const Base& entry : bases) {
        INFO(StageName(entry.stage));
        CHECK(StorageBufferBase(entry.stage) == entry.base);
        CHECK(StorageBufferSlot(entry.stage, entry.base) == 0u);
        CHECK(StorageBufferSlot(entry.stage, entry.base + 0x10) == 1u);
        CHECK(StorageBufferSlot(entry.stage, entry.base + 15 * 0x10) == 15u);
        CHECK_FALSE(StorageBufferSlot(entry.stage, entry.base + 16 * 0x10).has_value());
        CHECK_FALSE(StorageBufferSlot(entry.stage, entry.base - 0x10).has_value());
        CHECK_FALSE(StorageBufferSlot(entry.stage, entry.base + 8).has_value());
    }
    CHECK(StorageBufferSlot(0x40, 0x70) == 3u);
}

TEST_CASE("NVN evaluation shaders specify their tessellation mode", "[nvn][shaders][tessellation]") {
    auto control = MakeControl(static_cast<u32>(ShaderStage::TessEval), 0x180, 0x200, 0x240);
    std::string error;
    const auto parse = [&](u32 domain, u32 spacing, u32 winding) {
        Put32(control, 0x58, domain);
        Put32(control, 0x5c, spacing);
        Put32(control, 0x64, winding);
        return ParseTessellation(control, error);
    };
    const auto tri = parse(4, 0x8e7b, 0x900);
    REQUIRE(tri);
    CHECK(tri->primitive == Shader::TessPrimitive::Triangles);
    CHECK(tri->spacing == Shader::TessSpacing::FractionalOdd);
    CHECK(tri->clockwise);
    const auto quad = parse(7, 0x8e7c, 0x901);
    REQUIRE(quad);
    CHECK(quad->primitive == Shader::TessPrimitive::Quads);
    CHECK(quad->spacing == Shader::TessSpacing::FractionalEven);
    CHECK_FALSE(quad->clockwise);
    const auto lines = parse(0x8e7a, 0x202, 0x901);
    REQUIRE(lines);
    CHECK(lines->primitive == Shader::TessPrimitive::Isolines);
    CHECK(lines->spacing == Shader::TessSpacing::Equal);
    CHECK_FALSE(parse(0, 0x202, 0x901));
    CHECK_FALSE(parse(4, 0, 0x901));
    CHECK_FALSE(parse(4, 0x202, 0));
}

TEST_CASE("NVN tessellation mode follows the program stage, not the control stage byte",
          "[nvn][shaders][tessellation]") {
    const std::array<Instruction, 1> program{Exit};
    auto fragment = MakeBinary(ShaderStage::Fragment, program);
    fragment.control[0x56] = static_cast<u8>(ShaderStage::TessEval);
    CHECK(PrepareNvnProgram(fragment.View(ShaderStage::Fragment))->error.empty());

    auto evaluation = MakeBinary(ShaderStage::TessEval, program);
    CHECK_FALSE(PrepareNvnProgram(evaluation.View(ShaderStage::TessEval))->error.empty());
    evaluation.control[0x56] = static_cast<u8>(ShaderStage::Vertex);
    Put32(evaluation.control, 0x58, 7);
    Put32(evaluation.control, 0x5c, 0x202);
    Put32(evaluation.control, 0x64, 0x900);
    const auto prepared = PrepareNvnProgram(evaluation.View(ShaderStage::TessEval));
    REQUIRE(prepared->error.empty());
    CHECK(prepared->control.tessellation.primitive == Shader::TessPrimitive::Quads);
    CHECK(prepared->control.tessellation.clockwise);
}

TEST_CASE("NVN preparation matches direct Ampere analysis", "[nvn][shaders]") {
    SECTION("EXIT-only program") {
        const std::array<Instruction, 1> program{Exit};
        const auto binary = MakeBinary(ShaderStage::Vertex, program);
        const auto prepared = PrepareNvnProgram(binary.View(ShaderStage::Vertex));
        REQUIRE(prepared->error.empty());
        CHECK(prepared->capture_complete);
        CHECK(prepared->texture_bound == ~0U);
        const auto reference = Shader::Ampere::AnalyzeProgram(program);
        REQUIRE(static_cast<bool>(reference));
        REQUIRE(prepared->native.size() == 1);
        CHECK(prepared->native[0].words == program[0].words);
        CHECK(prepared->source_size == GraphicsHeaderBytes + reference.source_size);
        CHECK(prepared->instruction_count == reference.instruction_count);
        CHECK(prepared->branch_targets == reference.branch_targets);
    }
    SECTION("control-flow branch targets and texture buffer of a longer program") {
        const auto binary = MakeBinary(ShaderStage::Fragment, TwoTextureProgram);
        const auto prepared = PrepareNvnProgram(binary.View(ShaderStage::Fragment));
        REQUIRE(prepared->error.empty());
        const auto reference = Shader::Ampere::AnalyzeProgram(TwoTextureProgram);
        REQUIRE(static_cast<bool>(reference));
        CHECK(prepared->instruction_count == reference.instruction_count);
        CHECK(prepared->texture_bound == reference.required_texture_buffer);
        CHECK(prepared->branch_targets == reference.branch_targets);
    }
    SECTION("c1 is the code area past the instructions, rounded to 0x100") {
        const std::array<Instruction, 1> program{Exit};
        const std::array<u32, 4> c1{0x11111111, 0x22222222, 0x33333333, 0x44444444};
        const auto binary = MakeBinary(ShaderStage::Fragment, program, c1);
        const auto prepared = PrepareNvnProgram(binary.View(ShaderStage::Fragment));
        REQUIRE(prepared->error.empty());
        CHECK(prepared->c1 == std::vector<u32>(c1.begin(), c1.end()));
    }
    SECTION("errors carry a category and never throw") {
        const std::array<Instruction, 1> program{Exit};
        auto binary = MakeBinary(ShaderStage::Fragment, program);
        CHECK(PrepareNvnProgram(binary.View(ShaderStage::Compute))->error.find("control:") == 0);
        binary.code.push_back(0);
        CHECK(PrepareNvnProgram(binary.View(ShaderStage::Fragment))->error.find("control:") == 0);
        binary.code.pop_back();
        binary.control.resize(0x30);
        CHECK(PrepareNvnProgram(binary.View(ShaderStage::Fragment))->error.find("control:") == 0);
        const std::array<Instruction, 2> bad{{
            {{0x947U | (7U << 12), 0x1000, 0x03800000, 0}},
            Exit,
        }};
        const auto escaped = MakeBinary(ShaderStage::Fragment, bad);
        const auto result = PrepareNvnProgram(escaped.View(ShaderStage::Fragment));
        CHECK_FALSE(result->error.empty());
    }
    SECTION("a program the driver uploaded ends at its size footer") {
        const Instruction nop{{0x00007918, 0, 0, 0x000fc000}};
        const std::array<Instruction, 8> program{{
            {{0x00027802, 0x20, 0x00000f00, 0x000fe200}},
            {{0x00007944, 0x20, 0x03c00000, 0x000fea00}},
            Exit,
            {{0x00007947, 0xfffffff0, 0x0383ffff, 0x000fc000}},
            {{0x00007802, 0x3f800000, 0x00000f00, 0x000fe200}},
            {{0x02007950, 0xffffffa0, 0x03c3ffff, 0x000fea00}},
            nop,
            nop,
        }};
        std::vector<Instruction> uploaded(program.begin(), program.end());
        const u32 inst_bytes = GraphicsHeaderBytes + 16 * static_cast<u32>(sizeof(Instruction));
        uploaded.push_back({{0x00ff7802, 0x12345678, 0x00000f00, 0x000fc000}});
        uploaded.push_back({{0x00ff7802, inst_bytes, 0x00000f00, 0x000fc000}});
        uploaded.resize(16, nop);
        const auto binary = MakeBinary(ShaderStage::Fragment, uploaded);
        const auto prepared = PrepareNvnProgram(binary.View(ShaderStage::Fragment));
        REQUIRE(prepared->error.empty());
        CHECK(prepared->capture_complete);
        const auto reference = Shader::Ampere::AnalyzeProgram(program);
        REQUIRE(static_cast<bool>(reference));
        CHECK(prepared->instruction_count == reference.instruction_count);
        CHECK(prepared->source_size == GraphicsHeaderBytes + reference.source_size);
    }
}

namespace {

struct Translated {
    std::shared_ptr<const LoweredNvnProgram> lowered;
    std::unique_ptr<NvnEnvironment> env;
    NvnShaderPools pools;
    Shader::IR::Program program;
};

std::unique_ptr<Translated> Translate(ShaderStage stage, std::span<const Instruction> code) {
    auto result = std::make_unique<Translated>();
    const auto binary = MakeBinary(stage, code);
    result->lowered = PrepareNvnProgram(binary.View(stage));
    REQUIRE(result->lowered->error.empty());
    result->env = std::make_unique<NvnEnvironment>(result->lowered);
    result->program =
        TranslateNvnStage(result->pools, *result->env, MakeReferenceHostInfo());
    return result;
}

}

TEST_CASE("MKW wave mask checks alternate mips and four surrounding terrain samples", "[nvn][shaders]") {
    constexpr u32 pc = 0x190;
    constexpr u32 begin = Shader::Ampere::AmpereLocationBase + pc;
    std::array<Instruction, pc / sizeof(Instruction) + 2> code{};
    code.fill(Instruction{{0x00007918, 0, 0, 0x000fc000}});
    code[pc / sizeof(Instruction)] = Instruction{{0x06087b60, 0x30001203, 0x019e03ff, 0x020f4200}};
    code.back() = Exit;
    const auto binary = MakeBinary(ShaderStage::Compute, code);
    const auto lowered = PrepareNvnProgram(binary.View(ShaderStage::Compute));
    REQUIRE(lowered->error.empty());
    NvnEnvironment env{lowered};
    for (const bool retry : {false, true}) {
        Shader::ObjectPool<Shader::IR::Inst> pool;
        Shader::IR::Block block{pool};
        u32 texture_buffer = env.TextureBoundBuffer();
        Shader::Ampere::TranslateBlock(env, &block, code, begin, begin + sizeof(Instruction), {},
                                       false, texture_buffer, nullptr, retry);
        size_t samples = 0;
        for (auto& inst : block) {
            samples += inst.GetOpcode() == Shader::IR::Opcode::BindlessImageSampleExplicitLod ||
                       inst.GetOpcode() == Shader::IR::Opcode::BoundImageSampleExplicitLod;
        }
        CHECK(samples == (retry ? 10U : 1U));
    }
}

TEST_CASE("NVN environment hands out synthetic handles", "[nvn][shaders]") {
    const std::array<u32, 8> c1{1, 2, 3, 4, 5, 6, 7, 8};
    const std::array<Instruction, 1> program{Exit};
    const auto binary = MakeBinary(ShaderStage::Fragment, program, c1);
    auto lowered = PrepareNvnProgram(binary.View(ShaderStage::Fragment));
    REQUIRE(lowered->error.empty());
    NvnEnvironment env{lowered, {[](const NvnHandleRecord& record) {
                           NvnTextureInfo info;
                           info.type = record.offset == 0x170 ? Shader::TextureType::ColorCube
                                                              : Shader::TextureType::Color2D;
                           return info;
                       }}};
    CHECK(env.StartAddress() == 0);
    CHECK(env.IsProprietaryDriver());
    CHECK(env.TextureBoundBuffer() == HandleBank);
    CHECK(env.ReadViewportTransformState() == 1);
    CHECK(env.ReadCbufValue(ProgramBank, 8) == 3);
    CHECK(env.ReadCbufValue(ProgramBank, 0x1000) == 0);
    CHECK(env.ReadCbufValue(DriverBank, 0x110) == 0);
    const u32 texture_a = env.ReadCbufValue(HandleBank, 0x168);
    const u32 texture_b = env.ReadCbufValue(HandleBank, 0x170);
    const u32 sampler = env.ReadCbufValue(HandleBank, 0x568);
    CHECK(texture_a != texture_b);
    CHECK(texture_a < (1U << 20));
    CHECK(sampler == SeparateSamplerWord(SamplerIdOf(sampler)));
    CHECK(env.ReadCbufValue(HandleBank, 0x168) == texture_a);
    CHECK(env.ReadCbufValue(HandleBank, 0x968) == 0);
    CHECK(env.ReadTextureType(texture_a | sampler) == Shader::TextureType::Color2D);
    CHECK(env.ReadTextureType(sampler | texture_b) == Shader::TextureType::ColorCube);
    CHECK(env.HandleRecords().size() == 3);
    CHECK_FALSE(env.HandleKeyOverflow());
    CHECK_THROWS_AS(env.ReadInstruction(0x1000), Shader::RuntimeError);
}

TEST_CASE("NVN texture tracking follows the predicate guarding a reused handle",
          "[nvn][shaders][tessellation]") {
    namespace IR = Shader::IR;
    const auto binary = MakeBinary(ShaderStage::Fragment, std::array{Exit});
    NvnEnvironment env{PrepareNvnProgram(binary.View(ShaderStage::Fragment))};
    Shader::ObjectPool<IR::Inst> pool;
    IR::Block header{pool}, body{pool}, merge{pool};
    header.AddBranch(&body);
    header.AddBranch(&merge);
    body.AddBranch(&merge);
    IR::IREmitter ir{header};
    const auto load = [&](u32 offset) { return ir.GetCbuf(ir.Imm32(HandleBank), ir.Imm32(offset)); };
    const auto flag = ir.IEqual(ir.GetCbuf(ir.Imm32(3), ir.Imm32(0)), ir.Imm32(0));
    const auto enabled = ir.LogicalNot(flag);
    const auto previous = ir.BitwiseOr(load(0x168), load(0x568));
    const IR::U32 texture{ir.Select(enabled, load(0x170), previous)};
    const auto handle = ir.Select(enabled, ir.BitwiseOr(texture, load(0x570)), texture);
    bool use_previous = false;
    SECTION("same predicate") {
        ir.ConditionRef(enabled);
    }
    SECTION("predicate required by a conjunction") {
        const auto other = ir.IEqual(ir.GetCbuf(ir.Imm32(3), ir.Imm32(4)), ir.Imm32(1));
        ir.ConditionRef(ir.LogicalAnd(other, enabled));
    }
    SECTION("opposite predicate") {
        use_previous = true;
        ir.ConditionRef(flag);
    }
    IR::IREmitter sample{body};
    IR::TextureInstInfo flags{};
    flags.type.Assign(Shader::TextureType::Color3D);
    const auto zero = sample.Imm32(0.0f);
    const auto coords = sample.CompositeConstruct(zero, zero, zero);
    (void)sample.ImageSampleExplicitLod(handle, coords, zero, {}, flags);
    IR::Program program;
    program.stage = Shader::Stage::Fragment;
    program.blocks = {&header, &body, &merge};
    program.post_order_blocks = {&merge, &body, &header};
    Shader::Optimization::TexturePass(env, program, MakeReferenceHostInfo());
    REQUIRE(program.info.texture_descriptors.size() == 1);
    const auto& descriptor = program.info.texture_descriptors.front();
    CHECK(descriptor.cbuf_offset == (use_previous ? 0x168u : 0x170u));
    CHECK(descriptor.has_secondary);
    CHECK(descriptor.secondary_cbuf_offset == (use_previous ? 0x568u : 0x570u));
}

TEST_CASE("NVN translation yields the expected descriptors and bindings", "[nvn][shaders]") {
    const auto translated = Translate(ShaderStage::Fragment, TwoTextureProgram);
    const auto& info = translated->program.info;
    REQUIRE(info.texture_descriptors.size() == 2);
    for (u32 i = 0; i < 2; ++i) {
        const auto& descriptor = info.texture_descriptors[i];
        CHECK(descriptor.type == Shader::TextureType::Color2D);
        CHECK(descriptor.has_secondary);
        CHECK(descriptor.cbuf_index == HandleBank);
        CHECK(descriptor.cbuf_offset == (i == 0 ? 0x168U : 0x170U));
        CHECK(descriptor.secondary_cbuf_index == HandleBank);
        CHECK(descriptor.secondary_cbuf_offset == 0x568);
        CHECK(descriptor.count == 1);
    }

    const StageInfo stages[] = {{ShaderStage::Fragment, info}};
    const auto layout = BuildDescriptorLayout(stages);
    INFO(DescribeLayout(layout));
    CHECK(layout.AllSupported());
    std::vector<const DescriptorBinding*> textures;
    for (const auto& binding : layout.bindings) {
        if (binding.role == DescriptorRole::Texture) {
            textures.push_back(&binding);
        }
    }
    REQUIRE(textures.size() == 2);
    for (u32 i = 0; i < 2; ++i) {
        CHECK(textures[i]->kind == DescriptorKind::CombinedImageSampler);
        CHECK(textures[i]->texture.source == HandleSource::SeparateTexture);
        CHECK(textures[i]->texture.slot == i);
        CHECK(textures[i]->sampler.source == HandleSource::SeparateSampler);
        CHECK(textures[i]->sampler.slot == 0);
        CHECK(textures[i]->stage_mask == (1U << static_cast<u32>(ShaderStage::Fragment)));
    }
    CHECK(textures[1]->binding == textures[0]->binding + 1);
    CHECK(layout.binding_count ==
          Shader::NumDescriptors(info.constant_buffer_descriptors) +
              Shader::NumDescriptors(info.storage_buffers_descriptors) + 2);
}

TEST_CASE("NVN vertex programs read c0[0x644] as the draw's base instance", "[nvn][shaders]") {
    constexpr Instruction MovBaseInstance{{0x00067a02, 0x00019100, 0x00000f00, 0x000fe200}};
    constexpr Instruction MovAddressLow{{0xff027624, 0x00004400, 0x078e00ff, 0x000fe200}};
    constexpr Instruction MovAddressHigh{{0xff037624, 0x00004500, 0x078e00ff, 0x000fe200}};
    constexpr Instruction Store{{0x02007386, 0x00000006, 0x0010a900, 0x000fe200}};
    const std::array<Instruction, 5> program{MovAddressLow, MovAddressHigh, MovBaseInstance, Store,
                                             Exit};
    const auto vertex = Translate(ShaderStage::Vertex, program);
    CHECK(vertex->program.info.loads[Shader::IR::Attribute::BaseInstance]);
    const auto fragment = Translate(ShaderStage::Fragment, program);
    CHECK_FALSE(fragment->program.info.loads[Shader::IR::Attribute::BaseInstance]);
}

TEST_CASE("NVN layout reports unsupported handle words", "[nvn][shaders]") {
    Shader::Info info;
    info.texture_descriptors.push_back({Shader::TextureType::Color2D, false, false, false, false,
                                        HandleBank, 0x168, 0, 0, 0, 0, 1, 0});
    info.texture_descriptors.push_back({Shader::TextureType::Color2D, false, false, false, false,
                                        HandleBank, 0x20, 0, 0, 0, 0, 1, 0});
    info.texture_descriptors.push_back({Shader::TextureType::Color2D, false, false, false, false,
                                        HandleBank, 0x20, 0, 0, 0, 0, 4, 3});
    info.texture_descriptors.push_back({Shader::TextureType::Color2D, false, false, false, false,
                                        HandleBank, 0x20, 0, 0, 0, 0, 4, 2});
    info.image_descriptors.push_back({Shader::TextureType::Color2D, Shader::ImageFormat::Typeless,
                                      true, false, false, HandleBank, 0x120, 1, 0});
    info.image_descriptors.push_back({Shader::TextureType::Color2D, Shader::ImageFormat::Typeless,
                                      true, false, false, HandleBank, 0x40, 1, 0});
    info.storage_buffers_descriptors.push_back({DriverBank, 0x520, 1, true});
    info.storage_buffers_descriptors.push_back({DriverBank, 0x110, 1, false});
    const StageInfo stages[] = {{ShaderStage::Fragment, info}};
    const auto layout = BuildDescriptorLayout(stages);
    INFO(DescribeLayout(layout));
    REQUIRE(layout.bindings.size() == 8);
    CHECK(layout.bindings[0].role == DescriptorRole::StorageBuffer);
    CHECK(layout.bindings[0].supported);
    CHECK(layout.bindings[0].slot == 1);
    CHECK_FALSE(layout.bindings[1].supported);
    CHECK(layout.bindings[2].supported);
    CHECK(layout.bindings[2].texture.source == HandleSource::SeparateTexture);
    CHECK(layout.bindings[2].sampler.source == HandleSource::None);
    CHECK(layout.bindings[3].supported);
    CHECK(layout.bindings[3].texture.source == HandleSource::Combined);
    CHECK(layout.bindings[4].supported);
    CHECK_FALSE(layout.bindings[5].supported);
    CHECK(layout.bindings[6].supported);
    CHECK(layout.bindings[6].texture.source == HandleSource::Image);
    CHECK_FALSE(layout.bindings[7].supported);
    CHECK(layout.unsupported_count == 3);
    const auto continued = BuildDescriptorLayout(stages, {.first_binding = 5});
    CHECK(continued.binding_count == layout.binding_count + 5);
    REQUIRE(continued.bindings.size() == layout.bindings.size());
    for (u32 i = 0; i < layout.bindings.size(); ++i) {
        CHECK(continued.bindings[i].binding == i + 5);
        CHECK(layout.bindings[i].binding == i);
    }
    CHECK(layout.binding_count == 8);
}

TEST_CASE("NVN layout resolves textures whose handle is a program", "[nvn][shaders]") {
    Shader::Info info;
    info.handle_programs.push_back({static_cast<u32>(Shader::HandleOp::Immediate), 8U});
    info.storage_buffers_descriptors.push_back({DriverBank, 0x510, 1, false});
    info.storage_buffers_descriptors.push_back({DriverBank, 0x540, 1, false});
    Shader::TextureDescriptor program{Shader::TextureType::ColorArray2D, false, false, false,
                                      false, DriverBank, 0, 0, 0, 0, 0, 1, 0};
    program.handle_program = 0;
    info.texture_descriptors.push_back(program);
    program.handle_program = 5;
    info.texture_descriptors.push_back(program);
    const StageInfo stages[] = {{ShaderStage::Fragment, info}};
    const auto layout = BuildDescriptorLayout(stages);
    INFO(DescribeLayout(layout));
    REQUIRE(layout.bindings.size() == 4);
    CHECK(layout.bindings[0].storage_index == 0);
    CHECK(layout.bindings[1].storage_index == 1);
    CHECK(layout.bindings[2].supported);
    CHECK(layout.bindings[2].texture.source == HandleSource::Program);
    CHECK(layout.bindings[2].texture.slot == 0);
    CHECK(layout.bindings[2].handle_program == info.handle_programs[0]);
    CHECK(layout.bindings[2].sampler.source == HandleSource::None);
    CHECK_FALSE(layout.bindings[3].supported);
    CHECK(layout.unsupported_count == 1);
}

TEST_CASE("NVN handle programs use the fragment driver storage range", "[nvn][shaders]") {
    using Op = Shader::HandleOp;
    constexpr std::array<HandleProgramBuffer, 2> storage{{{}, {0x100020008ull, 0x100}}};
    const auto uniform = [&](u32 bank, u32 offset) {
        return bank == DriverBank ? ReadStorageTableWord(ShaderStage::Fragment, storage, offset) : 0u;
    };
    CHECK(uniform(0, 0x520) == 0x20008);
    CHECK(uniform(0, 0x524) == 1);
    CHECK(uniform(0, 0x528) == 0x100);
    CHECK(uniform(0, 0x52c) == 0);
    CHECK(uniform(0, 0x530) == 0);
    CHECK(uniform(0, 0x508) == 0);
    CHECK(uniform(0, 0x521) == 0);
    const std::vector<u32> code{
        static_cast<u32>(Op::Cbuf), 0, 0x528, static_cast<u32>(Op::Immediate), 5,
        static_cast<u32>(Op::Shr), static_cast<u32>(Op::Immediate), 5,
        static_cast<u32>(Op::Shl), static_cast<u32>(Op::Immediate), 16,
        static_cast<u32>(Op::Sub), static_cast<u32>(Op::Cbuf), 0, 0x520,
        static_cast<u32>(Op::Immediate), 15, static_cast<u32>(Op::And),
        static_cast<u32>(Op::Add), static_cast<u32>(Op::Storage), 1};
    const auto memory = [](u64 address) -> std::optional<u32> {
        return address == 0x1000200f8ull ? 0x00501234u : 0u;
    };
    CHECK(EvaluateHandleProgram(code, 16, uniform, [&](u32 i) { return storage.at(i); }, memory) ==
          0x00501234u);
}

TEST_CASE("NVN handle programs read the handle table from guest memory", "[nvn][shaders]") {
    using Op = Shader::HandleOp;
    const std::vector<u32> code{
        static_cast<u32>(Op::Cbuf), 4, 0x88, static_cast<u32>(Op::Immediate), 0xfffff,
        static_cast<u32>(Op::And),  static_cast<u32>(Op::Cbuf), 5, 0x2ec, static_cast<u32>(Op::Add),
        static_cast<u32>(Op::Immediate), 5, static_cast<u32>(Op::Shl),
        static_cast<u32>(Op::Immediate), 0x10, static_cast<u32>(Op::Add),
        static_cast<u32>(Op::Storage), 1};
    constexpr u64 table = 0x20008;
    const auto uniform = [](u32 bank, u32 offset) -> u32 {
        if (bank == 4 && offset == 0x88) {
            return 0x8000'0003;
        }
        if (bank == 5 && offset == 0x2ec) {
            return 2;
        }
        return 0;
    };
    const auto memory = [](u64 address) -> std::optional<u32> {
        return address == 0x20000 + 5 * 32 + 0x10 ? std::optional<u32>{0x0050'1234}
                                                  : std::optional<u32>{0};
    };
    const auto storage = [&](u32 index) -> HandleProgramBuffer {
        return index == 1 ? HandleProgramBuffer{table, 0x1000} : HandleProgramBuffer{};
    };
    CHECK(EvaluateHandleProgram(code, 16, uniform, storage, memory) == 0x0050'1234u);
    const auto small = [&](u32 index) -> HandleProgramBuffer {
        return index == 1 ? HandleProgramBuffer{table, 0xa8} : HandleProgramBuffer{};
    };
    CHECK(EvaluateHandleProgram(code, 16, uniform, small, memory) == 0u);
    const auto none = [](u32) { return HandleProgramBuffer{}; };
    CHECK(EvaluateHandleProgram(code, 16, uniform, none, memory) == 0u);
}

TEST_CASE("NVN handle program arrays keep their program and element index",
          "[nvn][shaders]") {
    using Op = Shader::HandleOp;
    const HandleRef program{HandleSource::Program, 7, 0, 0};
    const HandleRef element = HandleElement(program, 3);
    CHECK(element.source == HandleSource::Program);
    CHECK(element.slot == 7);
    CHECK(element.byte_offset == 3 * HandleStride);
    const std::vector<u32> code{static_cast<u32>(Op::Immediate), 8,
                                static_cast<u32>(Op::Index), static_cast<u32>(Op::Add)};
    const auto none = [](u32) { return HandleProgramBuffer{}; };
    const auto memory = [](u64) -> std::optional<u32> { return std::nullopt; };
    const auto uniform = [](u32, u32) -> u32 { return 0; };
    CHECK(EvaluateHandleProgram(code, 16, uniform, none, memory, 0) == 8U);
    CHECK(EvaluateHandleProgram(code, 16, uniform, none, memory, 5) == 13U);
    HandleRef uniform_array{HandleSource::UniformBuffer, 3, 6, 0x10};
    uniform_array.element_stride = 16;
    const HandleRef fixed_sampler{HandleSource::SeparateSampler, 1, HandleBank, 0x570, 8, false};
    CHECK(HandleElement(uniform_array, 2).byte_offset == 0x30);
    CHECK(HandleElement(fixed_sampler, 2) == fixed_sampler);
}

TEST_CASE("NVN handle arrays keep their 16-byte cbuf stride and a fixed sampler",
          "[nvn][shaders]") {
    Shader::Info info;
    Shader::TextureDescriptor texture{};
    texture.type = Shader::TextureType::Color2D;
    texture.has_secondary = true;
    texture.cbuf_index = 6;
    texture.cbuf_offset = 0x10;
    texture.secondary_cbuf_index = 2;
    texture.secondary_cbuf_offset = 0x570;
    texture.count = 4;
    texture.size_shift = 4;
    texture.handle_program = ~0U;
    info.texture_descriptors.push_back(texture);
    const StageInfo stages[] = {{ShaderStage::Fragment, info}};
    const auto layout = BuildDescriptorLayout(stages);
    INFO(DescribeLayout(layout));
    REQUIRE(layout.AllSupported());
    REQUIRE(layout.bindings.size() == 1);
    const auto& binding = layout.bindings[0];
    CHECK(binding.texture.source == HandleSource::UniformBuffer);
    CHECK(binding.texture.element_stride == 16);
    CHECK(binding.sampler.source == HandleSource::SeparateSampler);
    CHECK_FALSE(binding.sampler.per_element);
    CHECK(HandleElement(binding.texture, 3).byte_offset == binding.texture.byte_offset + 48);
    CHECK(HandleElement(binding.sampler, 3) == binding.sampler);
}

TEST_CASE("NVN SPIR-V emission matches the layout's binding numbering", "[nvn][shaders]") {
    const Shader::Profile profile = MakeReferenceProfile();
    Shader::RuntimeInfo runtime_info;
    runtime_info.previous_stage_stores.mask.set();

    SECTION("fragment with two textures") {
        auto translated = Translate(ShaderStage::Fragment, TwoTextureProgram);
        const StageInfo stages[] = {{ShaderStage::Fragment, translated->program.info}};
        const auto layout = BuildDescriptorLayout(stages);
        Shader::Backend::Bindings bindings;
        const std::vector<u32> code =
            Shader::Backend::SPIRV::EmitSPIRV(profile, runtime_info, translated->program, bindings);
        REQUIRE(code.size() > 5);
        CHECK(code[0] == 0x07230203);
        CHECK(bindings.unified == layout.binding_count);
        CHECK(bindings.unified >= 2);
    }
    SECTION("EXIT-only vertex") {
        const std::array<Instruction, 1> program{Exit};
        auto translated = Translate(ShaderStage::Vertex, program);
        const StageInfo stages[] = {{ShaderStage::Vertex, translated->program.info}};
        const auto layout = BuildDescriptorLayout(stages);
        Shader::Backend::Bindings bindings;
        const std::vector<u32> code =
            Shader::Backend::SPIRV::EmitSPIRV(profile, runtime_info, translated->program, bindings);
        REQUIRE(code.size() > 5);
        CHECK(code[0] == 0x07230203);
        CHECK(bindings.unified == layout.binding_count);
    }
    SECTION("bindings continue across stages") {
        auto vertex = Translate(ShaderStage::Vertex, std::array<Instruction, 1>{Exit});
        auto fragment = Translate(ShaderStage::Fragment, TwoTextureProgram);
        const StageInfo stages[] = {{ShaderStage::Vertex, vertex->program.info},
                                    {ShaderStage::Fragment, fragment->program.info}};
        const auto layout = BuildDescriptorLayout(stages);
        Shader::Backend::Bindings bindings;
        (void)Shader::Backend::SPIRV::EmitSPIRV(profile, runtime_info, vertex->program, bindings);
        runtime_info.previous_stage_stores = vertex->program.info.stores;
        (void)Shader::Backend::SPIRV::EmitSPIRV(profile, runtime_info, fragment->program, bindings);
        CHECK(bindings.unified == layout.binding_count);
    }
}

TEST_CASE("NVN compute layout classifies storage descriptors by driver table", "[nvn][shaders]") {
    ComputeDriverLayout compute;
    compute.uniform_offset = 0x10;
    compute.uniform_count = 2;
    compute.storage_offset = 0x30;
    compute.storage_count = 3;
    compute.texture_offset = 0x60;
    compute.texture_count = 1;
    compute.image_offset = 0x68;
    compute.image_count = 1;
    Shader::Info info;
    info.storage_buffers_descriptors.push_back({DriverBank, 0x20, 1, false});
    info.storage_buffers_descriptors.push_back({DriverBank, 0x50, 1, true});
    info.storage_buffers_descriptors.push_back({DriverBank, 0x60, 1, false});
    info.storage_buffers_descriptors.push_back({DriverBank, 0x38, 1, false});
    info.storage_buffers_descriptors.push_back({4, 0x18, 1, false});
    info.storage_buffers_descriptors.push_back({HandleBank, 0x18, 1, false});
    info.texture_descriptors.push_back({Shader::TextureType::Color2D, false, false, false, false,
                                        DriverBank, 0x60, 0, 0, 0, 0, 1, 0});
    info.image_descriptors.push_back({Shader::TextureType::Color2D, Shader::ImageFormat::Typeless,
                                      true, false, false, DriverBank, 0x68, 1, 0});
    const StageInfo stages[] = {{ShaderStage::Compute, info, &compute}};
    const auto layout = BuildDescriptorLayout(stages);
    INFO(DescribeLayout(layout));
    REQUIRE(layout.bindings.size() == 8);
    CHECK(layout.bindings[0].supported);
    CHECK(layout.bindings[0].storage_source == StorageSource::ComputeUniformEntry);
    CHECK(layout.bindings[0].slot == 1);
    CHECK(layout.bindings[1].storage_source == StorageSource::ComputeStorageEntry);
    CHECK(layout.bindings[1].slot == 2);
    CHECK(layout.bindings[1].is_written);
    CHECK_FALSE(layout.bindings[2].supported);
    CHECK_FALSE(layout.bindings[3].supported);
    CHECK(layout.bindings[4].supported);
    CHECK(layout.bindings[4].storage_source == StorageSource::UniformBufferWord);
    CHECK(layout.bindings[4].slot == 1);
    CHECK_FALSE(layout.bindings[5].supported);
    CHECK(layout.bindings[6].supported);
    CHECK(layout.bindings[6].texture.source == HandleSource::ComputeTexture);
    CHECK(layout.bindings[7].supported);
    CHECK(layout.bindings[7].texture.source == HandleSource::ComputeImage);
    CHECK(layout.unsupported_count == 3);

    const StageInfo bare[] = {{ShaderStage::Compute, info}};
    CHECK_FALSE(BuildDescriptorLayout(bare).AllSupported());
}

TEST_CASE("NVN compute layout pairs separate textures with samplers", "[nvn][shaders]") {
    ComputeDriverLayout compute;
    compute.separate_texture_offset = 0x20;
    compute.separate_texture_count = 2;
    compute.separate_sampler_offset = 0x30;
    compute.separate_sampler_count = 3;
    compute.image_offset = 0x48;
    compute.image_count = 2;
    Shader::Info info;
    info.texture_descriptors.push_back({Shader::TextureType::Color2D, false, false, false, true,
                                        DriverBank, 0x28, 0, DriverBank, 0x40, 0, 1, 0});
    info.texture_descriptors.push_back({Shader::TextureType::Color2D, false, false, false, false,
                                        DriverBank, 0x20, 0, 0, 0, 0, 1, 0});
    info.image_descriptors.push_back({Shader::TextureType::Color2D, Shader::ImageFormat::Typeless,
                                      true, false, false, DriverBank, 0x50, 1, 0});
    const StageInfo stages[] = {{ShaderStage::Compute, info, &compute}};
    const auto layout = BuildDescriptorLayout(stages);
    INFO(DescribeLayout(layout));
    REQUIRE(layout.bindings.size() == 3);
    CHECK(layout.AllSupported());
    CHECK(layout.bindings[0].texture.source == HandleSource::SeparateTexture);
    CHECK(layout.bindings[0].texture.slot == 1);
    CHECK(layout.bindings[0].sampler.source == HandleSource::SeparateSampler);
    CHECK(layout.bindings[0].sampler.slot == 2);
    CHECK(layout.bindings[1].texture.source == HandleSource::SeparateTexture);
    CHECK(layout.bindings[1].texture.slot == 0);
    CHECK(layout.bindings[1].sampler.source == HandleSource::None);
    CHECK(layout.bindings[2].texture.source == HandleSource::ComputeImage);
    CHECK(layout.bindings[2].texture.slot == 1);
}

TEST_CASE("NVN compute arrays check the table of the bank they read", "[nvn][shaders]") {
    ComputeDriverLayout compute;
    compute.separate_sampler_offset = 0x20;
    compute.separate_sampler_count = 1;
    const auto array = [](u32 bank, u32 offset, u32 sampler_bank, u32 sampler_offset, u32 count,
                          u32 shift) {
        Shader::Info info;
        Shader::TextureDescriptor texture{Shader::TextureType::Color2D, false, false, false, true,
                                          bank, offset, 0, sampler_bank, sampler_offset, 0, count,
                                          shift};
        texture.handle_program = ~0U;
        info.texture_descriptors.push_back(texture);
        return info;
    };
    const auto supported = [&](const Shader::Info& info) {
        const StageInfo stages[] = {{ShaderStage::Compute, info, &compute}};
        const auto layout = BuildDescriptorLayout(stages);
        INFO(DescribeLayout(layout));
        return layout.AllSupported();
    };
    CHECK(supported(array(HandleBank, SeparateTextureBase, HandleBank, SeparateSamplerBase, 2, 3)));
    CHECK_FALSE(supported(array(HandleBank, SeparateTextureBase, HandleBank, SeparateSamplerBase,
                                SeparateSamplerSlots + 1, 3)));
    CHECK(supported(array(6, 0x10, DriverBank, 0x20, 4, 4)));
    CHECK_FALSE(supported(array(HandleBank, SeparateTextureBase, DriverBank, 0x20, 2, 3)));
}

TEST_CASE("NVN compute control rejects bindings past the driver bank", "[nvn][shaders]") {
    auto control = MakeControl(5, 0x100, 0x100, 0x100);
    control[0xa9] = 64;
    control[0xb1] = 32;
    control[0xb2] = 32;
    control[0xb3] = 64;
    control[0xb4] = 128;
    control[0xb5] = 128;
    control[0xb6] = 30;
    std::string error;
    const auto full = ParseControl(control, error);
    REQUIRE(full);
    CHECK(full->compute.end_offset == DriverBankBytes);
    control[0xb6] = 31;
    CHECK_FALSE(ParseControl(control, error));
    CHECK(error.find("driver bank") != std::string::npos);
}

TEST_CASE("NVN geometry after tessellation takes its input from the domain",
          "[nvn][shaders][tessellation]") {
    STATIC_REQUIRE(TessellatedTopology(Shader::TessPrimitive::Isolines) ==
                   Shader::InputTopology::Lines);
    STATIC_REQUIRE(TessellatedTopology(Shader::TessPrimitive::Triangles) ==
                   Shader::InputTopology::Triangles);
    STATIC_REQUIRE(TessellatedTopology(Shader::TessPrimitive::Quads) ==
                   Shader::InputTopology::Triangles);
}

TEST_CASE("NVN layout rejects ambiguous uniform-buffer handle pairs", "[nvn][shaders]") {
    Shader::Info info;
    info.texture_descriptors.push_back({Shader::TextureType::Color2D, false, false, false, true, 3,
                                        0x10, 0, 4, 0x20, 0, 1, 0});
    info.texture_descriptors.push_back({Shader::TextureType::Color2D, false, false, false, true, 3,
                                        0x10, 0, HandleBank, SeparateSamplerBase, 0, 1, 0});
    const StageInfo stages[] = {{ShaderStage::Fragment, info}};
    const auto layout = BuildDescriptorLayout(stages);
    INFO(DescribeLayout(layout));
    REQUIRE(layout.bindings.size() == 2);
    CHECK_FALSE(layout.bindings[0].supported);
    CHECK(layout.bindings[0].issue.find("type key ambiguous") != std::string::npos);
    CHECK(layout.bindings[1].supported);
}

TEST_CASE("NVN environment reserves the last handle key", "[nvn][shaders]") {
    const std::array<Instruction, 1> program{Exit};
    const auto binary = MakeBinary(ShaderStage::Fragment, program);
    auto lowered = PrepareNvnProgram(binary.View(ShaderStage::Fragment));
    REQUIRE(lowered->error.empty());
    NvnEnvironment env{lowered, {[](const NvnHandleRecord&) {
                           NvnTextureInfo info;
                           info.type = Shader::TextureType::ColorCube;
                           return info;
                       }}};
    u32 last = 0;
    for (u32 i = 0; i < 0x1000; ++i) {
        last = env.ReadCbufValue(3, i * 4);
    }
    CHECK(env.HandleKeyOverflow());
    CHECK(env.HandleRecords().size() == 0xFFE);
    CHECK(last == 0xFFF);
    CHECK(env.ReadTextureType(0xFFF) == Shader::TextureType::Color2D);
    CHECK(env.ReadTextureType(0xFFE) == Shader::TextureType::ColorCube);
}

TEST_CASE("NVN task and mesh controls give the SDK's mesh register words", "[nvn][shaders]") {
    std::string error;
    auto mesh = MakeControl(7, 0x180, 0x200, 0x200);
    Put32(mesh, 0x58, 0x00000020);
    Put32(mesh, 0x5c, 0x03000000);
    Put32(mesh, 0x60, 0x00400080);
    auto task = MakeControl(6, 0x180, 0x200, 0x200);
    Put32(task, 0x58, 0x0c800020);
    Put32(task, 0x5c, 0);
    Put32(task, 0x60, 0);
    const auto parsed_mesh = ParseControl(mesh, error);
    const auto parsed_task = ParseControl(task, error);
    REQUIRE(parsed_mesh.has_value());
    REQUIRE(parsed_task.has_value());
    CHECK(parsed_mesh->stage_byte == static_cast<u32>(ShaderStage::Mesh));
    CHECK(parsed_task->stage_byte == static_cast<u32>(ShaderStage::Task));
    CHECK(parsed_mesh->mesh.max_vertices == 0x80);
    CHECK(parsed_mesh->mesh.max_primitives == 0x40);
    CHECK(parsed_task->mesh.output_bytes == 0xc80);
    CHECK(MeshShaderA(parsed_mesh->mesh) == 0x80804);
    CHECK(MeshShaderB(parsed_mesh->mesh) == 0x2000000);
    CHECK(MeshInitShader(parsed_task->mesh) == 0x6419020);
    CHECK(MeshRegisters(&parsed_task->mesh, parsed_mesh->mesh) ==
          std::array<u32, 3>{0x80804, 0x2000000, 0x6419020});
    CHECK(MeshRegisters(nullptr, parsed_mesh->mesh)[2] == 0);
    MeshControl points = parsed_mesh->mesh;
    points.topology = 1;
    CHECK((MeshShaderA(points) & 0xf) == 0);
    points.topology = 2;
    CHECK((MeshShaderA(points) & 0xf) == 1);
    MeshControl lines = parsed_task->mesh;
    lines.output_bytes = 0;
    lines.local_bytes = 0x81;
    CHECK(MeshInitShader(lines) == (1u << 22 | 0x20 | 3u << 12));
    CHECK(StorageBufferBase(ShaderStage::Task) == 0x670);
    CHECK(StorageBufferBase(ShaderStage::Mesh) == 0x770);
    CHECK(ToRecompilerStage(ShaderStage::Task) == Shader::Stage::Task);
    CHECK(ToRecompilerStage(ShaderStage::Mesh) == Shader::Stage::Mesh);
}

TEST_CASE("NVN mesh controls name the per-primitive header", "[nvn][shaders]") {
    std::string error;
    auto control = MakeControl(7, 0x180, 0x200, 0x300);
    Put32(control, 0x64, 0x200);
    Put32(control, 0x68, 0x50);
    const auto parsed = ParseControl(control, error);
    REQUIRE(parsed.has_value());
    CHECK(parsed->mesh.primitive_header_offset == 0x200);
    CHECK(parsed->mesh.primitive_header_bytes == 0x50);

    std::vector<u8> code(0x300);
    for (u32 i = 0; i < SphBytes; ++i) {
        code[0x200 + i] = static_cast<u8>(0xA0 + i);
    }
    const auto lowered = PrepareNvnProgram(NvnProgramBinary{ShaderStage::Mesh, control, code});
    REQUIRE(lowered->primitive_header.has_value());
    CHECK((*lowered->primitive_header)[0] == 0xA3A2A1A0u);
    CHECK((*lowered->primitive_header)[19] == 0xEFEEEDECu);

    Put32(control, 0x68, 0);
    const auto none = PrepareNvnProgram(NvnProgramBinary{ShaderStage::Mesh, control, code});
    CHECK_FALSE(none->primitive_header.has_value());
    Put32(control, 0x68, 0x50);
    Put32(control, 0x64, 0x2c0);
    const auto outside = PrepareNvnProgram(NvnProgramBinary{ShaderStage::Mesh, control, code});
    CHECK(outside->error.find("per-primitive header") != std::string::npos);
    Put32(control, 0x64, 0x200);
    Put32(control, 0x68, 0x40);
    const auto short_header = PrepareNvnProgram(NvnProgramBinary{ShaderStage::Mesh, control, code});
    CHECK(short_header->error.find("per-primitive header") != std::string::npos);
}

TEST_CASE("NVN environment: native pointer search over the driver bank's buffer entries",
          "[nvn][shaders]") {
    const std::array<Instruction, 1> program{Exit};
    auto compute = MakeBinary(ShaderStage::Compute, program);
    compute.control[0xb1] = 2;
    compute.control[0xb2] = 3;
    const auto lowered = PrepareNvnProgram(compute.View(ShaderStage::Compute));
    REQUIRE(lowered->error.empty());
    NvnEnvironment env{lowered};
    CHECK(env.IsNativeProgram());
    for (const u32 offset : {0x10U, 0x20U, 0x30U, 0x40U, 0x50U}) {
        CHECK(env.IsCbufStorageBufferPointer(DriverBank, offset));
    }
    CHECK_FALSE(env.IsCbufStorageBufferPointer(DriverBank, 0x0));
    CHECK_FALSE(env.IsCbufStorageBufferPointer(DriverBank, 0x18));
    CHECK_FALSE(env.IsCbufStorageBufferPointer(DriverBank, 0x60));
    CHECK_FALSE(env.IsCbufStorageBufferPointer(ProgramBank, 0x10));
    CHECK_FALSE(env.IsCbufStorageBufferPointer(HandleBank, 0x10));
    CHECK_FALSE(env.IsCbufStorageBufferPointer(FirstUniformBank, 0x10));

    SECTION("graphics stages: their own storage table") {
        const auto vertex = MakeBinary(ShaderStage::Vertex, program);
        const auto lowered_vertex = PrepareNvnProgram(vertex.View(ShaderStage::Vertex));
        REQUIRE(lowered_vertex->error.empty());
        NvnEnvironment vertex_env{lowered_vertex};
        CHECK(vertex_env.IsNativeProgram());
        CHECK(vertex_env.IsCbufStorageBufferPointer(DriverBank, 0x110));
        CHECK(vertex_env.IsCbufStorageBufferPointer(DriverBank, 0x200));
        CHECK_FALSE(vertex_env.IsCbufStorageBufferPointer(DriverBank, 0x118));
        CHECK_FALSE(vertex_env.IsCbufStorageBufferPointer(DriverBank, 0x210));
        CHECK_FALSE(vertex_env.IsCbufStorageBufferPointer(DriverBank, 0x510));
    }

    SECTION("task and mesh stages: their own storage tables, not the vertex/tess-eval ones") {
        const auto task = MakeBinary(ShaderStage::Task, program);
        const auto lowered_task = PrepareNvnProgram(task.View(ShaderStage::Task));
        REQUIRE(lowered_task->error.empty());
        NvnEnvironment task_env{lowered_task};
        CHECK(task_env.IsCbufStorageBufferPointer(DriverBank, 0x670));
        CHECK(task_env.IsCbufStorageBufferPointer(DriverBank, 0x680));
        CHECK(task_env.IsCbufStorageBufferPointer(DriverBank, 0x760));
        CHECK_FALSE(task_env.IsCbufStorageBufferPointer(DriverBank, 0x110));
        CHECK_FALSE(task_env.IsCbufStorageBufferPointer(DriverBank, 0x770));
        const auto mesh = MakeBinary(ShaderStage::Mesh, program);
        const auto lowered_mesh = PrepareNvnProgram(mesh.View(ShaderStage::Mesh));
        REQUIRE(lowered_mesh->error.empty());
        NvnEnvironment mesh_env{lowered_mesh};
        CHECK(mesh_env.IsCbufStorageBufferPointer(DriverBank, 0x770));
        CHECK(mesh_env.IsCbufStorageBufferPointer(DriverBank, 0x860));
        CHECK_FALSE(mesh_env.IsCbufStorageBufferPointer(DriverBank, 0x310));
        CHECK_FALSE(mesh_env.IsCbufStorageBufferPointer(DriverBank, 0x870));
    }

    SECTION("a load through a phi of a storage entry and an indexed uniform table stays raw") {
        using namespace Shader;
        ObjectPool<IR::Inst> pool;
        IR::Block block{pool};
        IR::IREmitter ir{block};
        IR::Program ir_program;
        ir_program.info.nvn_buffer_window = true;
        ir_program.info.nvn_buffer_base = 0x10;
        ir_program.info.nvn_buffer_count = 5;
        const IR::U32 slot{ir.IAdd(
            IR::U32{ir.ShiftLeftLogical(ir.LocalInvocationIdX(), ir.Imm32(4))}, ir.Imm32(0x80))};
        const IR::U32 table_low{ir.GetCbuf(ir.Imm32(FirstUniformBank + 1), slot)};
        const IR::U32 table_high{
            ir.GetCbuf(ir.Imm32(FirstUniformBank + 1), ir.IAdd(slot, ir.Imm32(4)))};
        const IR::U1 pred{ir.GetPred(IR::Pred::P4)};
        const IR::U32 low{
            ir.Select(pred, table_low, ir.GetCbuf(ir.Imm32(DriverBank), ir.Imm32(0x50)))};
        const IR::U32 high{
            ir.Select(pred, table_high, ir.GetCbuf(ir.Imm32(DriverBank), ir.Imm32(0x54)))};
        (void)ir.LoadGlobal64(ir.PackUint2x32(ir.CompositeConstruct(low, high)));
        HostTranslateInfo host{};
        host.min_ssbo_alignment = 16;
        host.nvn_raw_global_memory = true;
        ir_program.post_order_blocks.push_back(&block);
        Optimization::GlobalMemoryToStorageBufferPass(env, ir_program, host);
        const auto has = [&](IR::Opcode opcode) {
            return std::ranges::any_of(block.Instructions(), [=](const IR::Inst& inst) {
                return inst.GetOpcode() == opcode;
            });
        };
        CHECK(has(IR::Opcode::LoadGlobal64));
        CHECK_FALSE(has(IR::Opcode::LoadStorage64));
    }
}

TEST_CASE("NVN task and mesh programs bind the buffers of their own driver bank tables",
          "[nvn][shaders]") {
    using namespace Shader;
    const std::array<Instruction, 1> program{Exit};
    struct Case {
        ShaderStage stage;
        Stage recompiler_stage;
        u32 entry;
    };
    for (const Case& c : {Case{ShaderStage::Task, Stage::Task, 0x670},
                          Case{ShaderStage::Mesh, Stage::Mesh, 0x770}}) {
        INFO(StageName(c.stage));
        const auto binary = MakeBinary(c.stage, program);
        const auto lowered = PrepareNvnProgram(binary.View(c.stage));
        REQUIRE(lowered->error.empty());
        NvnEnvironment env{lowered};
        ObjectPool<IR::Inst> pool;
        IR::Block block{pool};
        IR::IREmitter ir{block};
        IR::Program ir_program;
        ir_program.stage = c.recompiler_stage;
        const IR::U32 low{ir.GetCbuf(ir.Imm32(DriverBank), ir.Imm32(c.entry))};
        const IR::U32 high{ir.GetCbuf(ir.Imm32(DriverBank), ir.Imm32(c.entry + 4))};
        (void)ir.LoadGlobal64(ir.PackUint2x32(ir.CompositeConstruct(low, high)));
        ir_program.post_order_blocks.push_back(&block);
        HostTranslateInfo host{};
        host.min_ssbo_alignment = 16;
        host.nvn_raw_global_memory = true;
        Optimization::GlobalMemoryToStorageBufferPass(env, ir_program, host);
        Optimization::CollectShaderInfoPass(env, ir_program);
        const Info& info{ir_program.info};
        CHECK(info.nvn_buffer_base == c.entry);
        CHECK(info.nvn_buffer_used[0]);
        REQUIRE(info.storage_buffers_descriptors.size() == 1);
        CHECK(info.storage_buffers_descriptors[0].cbuf_index == DriverBank);
        CHECK(info.storage_buffers_descriptors[0].cbuf_offset == c.entry);
        CHECK(std::ranges::any_of(block.Instructions(), [](const IR::Inst& inst) {
            return inst.GetOpcode() == IR::Opcode::LoadStorage64;
        }));
        const StageInfo stages[] = {{c.stage, info}};
        const auto layout = BuildDescriptorLayout(stages);
        INFO(DescribeLayout(layout));
        const auto storage = std::ranges::find(layout.bindings, DescriptorRole::StorageBuffer,
                                               &DescriptorBinding::role);
        REQUIRE(storage != layout.bindings.end());
        CHECK(storage->supported);
        CHECK(storage->storage_source == StorageSource::DriverTable);
        CHECK(storage->slot == 0);
        CHECK(layout.unsupported_count == 0);
    }
}
