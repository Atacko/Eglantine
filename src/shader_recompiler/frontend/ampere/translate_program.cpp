// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "common/logging.h"
#include "shader_recompiler/frontend/ampere/control_flow.h"
#include "shader_recompiler/frontend/ampere/translate/translate.h"
#include "shader_recompiler/frontend/ampere/translate_program.h"
#include "shader_recompiler/frontend/ir/ir_emitter.h"
#include "shader_recompiler/frontend/ir/program.h"
#include "shader_recompiler/frontend/maxwell/structured_control_flow.h"
#include "shader_recompiler/frontend/maxwell/translate_program.h"

namespace Shader::Ampere {
namespace {

struct FragmentProbe {
    u64 key{};
    f32 band{120.0f};
};

std::optional<FragmentProbe> ReadFragmentProbe() {
    const char* const value = std::getenv("EDEN_NX2_FS_PROBE");
    if (value == nullptr || value[0] == '\0') {
        return std::nullopt;
    }
    FragmentProbe probe;
    char* end{};
    probe.key = std::strtoull(value, &end, 16);
    if (end != nullptr && *end == ':') {
        const f32 band = std::strtof(end + 1, nullptr);
        if (band >= 1.0f) {
            probe.band = band;
        }
    }
    return probe;
}

void ApplyFragmentProbe(IR::AbstractSyntaxList& syntax_list, u64 key) {
    static const std::optional<FragmentProbe> probe{ReadFragmentProbe()};
    if (!probe || probe->key != key) {
        return;
    }
    std::vector<u32> generics;
    std::vector<std::pair<IR::Block*, IR::Inst*>> colour_writes;
    for (const IR::AbstractSyntaxNode& node : syntax_list) {
        if (node.type != IR::AbstractSyntaxNode::Type::Block) {
            continue;
        }
        for (IR::Inst& inst : node.data.block->Instructions()) {
            const IR::Opcode opcode = inst.GetOpcode();
            if ((opcode == IR::Opcode::GetAttribute || opcode == IR::Opcode::GetAttributeU32) &&
                inst.Arg(0).IsImmediate() && IR::IsGeneric(inst.Arg(0).Attribute())) {
                const u32 generic = IR::GenericAttributeIndex(inst.Arg(0).Attribute());
                if (std::ranges::find(generics, generic) == generics.end()) {
                    generics.push_back(generic);
                }
            } else if (opcode == IR::Opcode::SetFragColor && inst.Arg(0).IsImmediate() &&
                       inst.Arg(0).U32() == 0) {
                colour_writes.emplace_back(node.data.block, &inst);
            }
        }
    }
    std::ranges::sort(generics);
    std::string order;
    for (size_t band = 0; band < generics.size(); ++band) {
        order += fmt::format(" band{}=generic{}", band, generics[band]);
    }
    LOG_WARNING(Shader, "EDEN_NX2_FS_PROBE {:016x}: {} colour writes,{} (band {} px)", key,
                colour_writes.size(), order, probe->band);
    if (generics.empty()) {
        return;
    }
    for (const auto& [block, inst] : colour_writes) {
        const u32 component = inst->Arg(1).U32();
        IR::IREmitter ir{*block, IR::Block::InstructionList::s_iterator_to(*inst)};
        IR::F32 value;
        if (component == 3) {
            value = ir.Imm32(1.0f);
        } else {
            const IR::F32 y{ir.GetAttribute(IR::Attribute::PositionY)};
            const auto read = [&](u32 generic) {
                const auto attribute = static_cast<IR::Attribute>(
                    static_cast<u32>(IR::Attribute::Generic0X) + generic * 4 + component);
                return IR::F32{ir.FPAbs(ir.GetAttribute(attribute))};
            };
            value = read(generics.back());
            for (size_t band = generics.size() - 1; band-- > 0;) {
                const IR::U1 above{
                    ir.FPLessThan(y, ir.Imm32(probe->band * static_cast<f32>(band + 1)))};
                value = IR::F32{ir.Select(above, read(generics[band]), value)};
            }
        }
        inst->SetArg(2, value);
    }
}

std::vector<RegisterTap> ReadRegisterTaps(u64 key) {
    std::vector<RegisterTap> taps;
    const char* const path = std::getenv("EDEN_NX2_REG_TAP");
    if (path == nullptr || path[0] == '\0') {
        return taps;
    }
    std::ifstream file(path);
    std::string line;
    while (std::getline(file, line)) {
        std::istringstream words(line);
        std::string key_text, pc_text, assign;
        if (!(words >> key_text >> pc_text >> assign) || key_text[0] == '#' ||
            std::strtoull(key_text.c_str(), nullptr, 16) != key) {
            continue;
        }
        const size_t eq = assign.find('=');
        if (assign.size() < 4 || assign[0] != 'R' || eq == std::string::npos ||
            eq + 1 >= assign.size()) {
            continue;
        }
        RegisterTap tap;
        tap.pc = static_cast<u32>(std::strtoul(pc_text.c_str(), nullptr, 16));
        tap.dst = static_cast<u32>(std::strtoul(assign.c_str() + 1, nullptr, 10));
        const std::string source = assign.substr(eq + 1);
        if (source.size() > 1 && source[0] == 'u' && source[1] == 'R') {
            tap.is_register = true;
            tap.to_float = true;
            char* end{};
            tap.value = static_cast<u32>(std::strtoul(source.c_str() + 2, &end, 10));
            if (end != nullptr && *end == '*') {
                tap.scale = std::strtof(end + 1, nullptr);
            }
        } else if (source[0] == 'R') {
            tap.is_register = true;
            tap.value = static_cast<u32>(std::strtoul(source.c_str() + 1, nullptr, 10));
        } else if (source[0] == 'f') {
            const f32 value = std::strtof(source.c_str() + 1, nullptr);
            std::memcpy(&tap.value, &value, sizeof(value));
        } else {
            tap.value = static_cast<u32>(std::strtoul(source.c_str(), nullptr, 0));
        }
        if (tap.dst >= 255 || (tap.is_register && tap.value > 255)) {
            continue;
        }
        taps.push_back(tap);
    }
    if (!taps.empty()) {
        LOG_WARNING(Shader, "EDEN_NX2_REG_TAP {:016x}: {} taps", key, taps.size());
    }
    return taps;
}

}

IR::Program TranslateProgram(ObjectPool<IR::Inst>& inst_pool, ObjectPool<IR::Block>& block_pool,
                             ObjectPool<Maxwell::Flow::Block>& flow_block_pool, Environment& env,
                             std::span<const Instruction> code, const LoweringOptions& options,
                             bool uses_async_copy, const std::vector<u8>* branch_targets,
                             const HostTranslateInfo& host_info) {
    HostTranslateInfo normalized_host_info{host_info};
    normalized_host_info.ApplyDescriptorLimitPolicy();

    Flow::CFG cfg{env, flow_block_pool, code, false};
    u32 required_texture_buffer{env.TextureBoundBuffer()};
    const u64 native_key{NativeProgramKey(code)};
    const bool mkw_zero_depth_fallback =
        code.size_bytes() == 0x3b0 && native_key == 0x5a4f3726590efb17ULL;
    constexpr u64 petal_depth_mesh = 0x0d5d4510b22e8ab5ULL;
    constexpr u64 petal_color_mesh = 0xeb344e7e720c7782ULL;
    const bool strict_fp_contraction =
        env.ShaderStage() == Stage::Mesh &&
        (native_key == petal_depth_mesh || native_key == petal_color_mesh);
    const Maxwell::BlockTranslator block_translator = [&](IR::Block* block, u32 begin, u32 end) {
        TranslateBlock(env, block, code, begin, end, options, uses_async_copy,
                       required_texture_buffer, branch_targets, mkw_zero_depth_fallback,
                       strict_fp_contraction);
    };
    const std::vector<RegisterTap> register_taps{ReadRegisterTaps(native_key)};
    SetRegisterTaps(register_taps.empty() ? nullptr : &register_taps);
    IR::AbstractSyntaxList syntax_list = [&] {
        try {
            return Maxwell::BuildASL(inst_pool, block_pool, env, cfg.Functions(),
                                     normalized_host_info, block_translator);
        } catch (...) {
            SetRegisterTaps(nullptr);
            throw;
        }
    }();
    SetRegisterTaps(nullptr);
    if (env.ShaderStage() == Stage::Fragment) {
        ApplyFragmentProbe(syntax_list, native_key);
    }
    IR::Program program{
        Maxwell::FinalizeProgram(std::move(syntax_list), env, normalized_host_info)};
    if (!register_taps.empty()) {
        const std::string path{fmt::format("{}.{:016x}.ir", std::getenv("EDEN_NX2_REG_TAP"),
                                           native_key)};
        std::ofstream(path) << IR::DumpProgram(program);
    }
    return program;
}

}
