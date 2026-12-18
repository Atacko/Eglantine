// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <algorithm>
#include <array>
#include <cstdlib>
#include <vector>

#include "common/common_types.h"
#include "shader_recompiler/shader_info.h"
#include "video_core/memory_manager.h"

namespace VideoCommon {


inline bool HandleProgramUsesStorage(std::span<const u32> code) noexcept {
    bool storage = false;
    for (size_t pc = 0; pc < code.size();) {
        const auto op = static_cast<Shader::HandleOp>(code[pc++]);
        size_t operands = 0;
        switch (op) {
        case Shader::HandleOp::Cbuf:
            operands = 2;
            break;
        case Shader::HandleOp::Immediate:
        case Shader::HandleOp::CbufDynamic:
        case Shader::HandleOp::Storage:
        case Shader::HandleOp::Tee:
        case Shader::HandleOp::Load:
            operands = 1;
            break;
        case Shader::HandleOp::Add:
        case Shader::HandleOp::Sub:
        case Shader::HandleOp::Mul:
        case Shader::HandleOp::And:
        case Shader::HandleOp::Or:
        case Shader::HandleOp::Xor:
        case Shader::HandleOp::Shl:
        case Shader::HandleOp::Shr:
        case Shader::HandleOp::Sar:
        case Shader::HandleOp::Neg:
        case Shader::HandleOp::Not:
        case Shader::HandleOp::UMin:
        case Shader::HandleOp::UMax:
        case Shader::HandleOp::SMin:
        case Shader::HandleOp::SMax:
        case Shader::HandleOp::SLt:
        case Shader::HandleOp::SLe:
        case Shader::HandleOp::SGt:
        case Shader::HandleOp::SGe:
        case Shader::HandleOp::ULt:
        case Shader::HandleOp::ULe:
        case Shader::HandleOp::UGt:
        case Shader::HandleOp::UGe:
        case Shader::HandleOp::Eq:
        case Shader::HandleOp::Ne:
        case Shader::HandleOp::LAnd:
        case Shader::HandleOp::LOr:
        case Shader::HandleOp::LXor:
        case Shader::HandleOp::LNot:
        case Shader::HandleOp::Select:
        case Shader::HandleOp::Index:
            break;
        default:
            storage = true;
            break;
        }
        if (op == Shader::HandleOp::Storage) {
            storage = true;
        }
        if (pc + operands > code.size()) {
            storage = true;
            break;
        }
        pc += operands;
    }
    return storage;
}

inline u32 HandleProgramCbufMask(std::span<const u32> code, bool& valid) noexcept {
    u32 mask = 0;
    for (size_t pc = 0; pc < code.size();) {
        const auto op = static_cast<Shader::HandleOp>(code[pc++]);
        size_t operands = 0;
        switch (op) {
        case Shader::HandleOp::Cbuf: {
            operands = 2;
            if (pc + 2 > code.size() || code[pc] >= Shader::Info::MAX_CBUFS) {
                valid = false;
                return 0;
            }
            mask |= 1U << code[pc];
            break;
        }
        case Shader::HandleOp::CbufDynamic:
            operands = 1;
            if (pc + 1 > code.size() || code[pc] >= Shader::Info::MAX_CBUFS) {
                valid = false;
                return 0;
            }
            mask |= 1U << code[pc];
            break;
        case Shader::HandleOp::Immediate:
        case Shader::HandleOp::Storage:
        case Shader::HandleOp::Tee:
        case Shader::HandleOp::Load:
            operands = 1;
            break;
        case Shader::HandleOp::Add:
        case Shader::HandleOp::Sub:
        case Shader::HandleOp::Mul:
        case Shader::HandleOp::And:
        case Shader::HandleOp::Or:
        case Shader::HandleOp::Xor:
        case Shader::HandleOp::Shl:
        case Shader::HandleOp::Shr:
        case Shader::HandleOp::Sar:
        case Shader::HandleOp::Neg:
        case Shader::HandleOp::Not:
        case Shader::HandleOp::UMin:
        case Shader::HandleOp::UMax:
        case Shader::HandleOp::SMin:
        case Shader::HandleOp::SMax:
        case Shader::HandleOp::SLt:
        case Shader::HandleOp::SLe:
        case Shader::HandleOp::SGt:
        case Shader::HandleOp::SGe:
        case Shader::HandleOp::ULt:
        case Shader::HandleOp::ULe:
        case Shader::HandleOp::UGt:
        case Shader::HandleOp::UGe:
        case Shader::HandleOp::Eq:
        case Shader::HandleOp::Ne:
        case Shader::HandleOp::LAnd:
        case Shader::HandleOp::LOr:
        case Shader::HandleOp::LXor:
        case Shader::HandleOp::LNot:
        case Shader::HandleOp::Select:
        case Shader::HandleOp::Index:
            break;
        default:
            valid = false;
            return 0;
        }
        if (pc + operands > code.size()) {
            valid = false;
            return 0;
        }
        pc += operands;
    }
    return mask;
}

template <typename Memory, typename CbufAddress>
GPUVAddr StorageBufferBase(const Shader::Info& info, u32 binding, Memory& gpu_memory,
                           CbufAddress& cbuf_address, u64 storage_alignment) {
    if (binding >= info.storage_buffers_descriptors.size()) {
        return 0;
    }
    const auto& descriptor{info.storage_buffers_descriptors[binding]};
    const GPUVAddr cbuf{cbuf_address(descriptor.cbuf_index)};
    if (cbuf == 0) {
        return 0;
    }
    GPUVAddr base{gpu_memory.template Read<u64>(cbuf + descriptor.cbuf_offset)};
    if (base != 0 && descriptor.indirect_offset != ~0U) {
        base = gpu_memory.template Read<u64>(base + descriptor.indirect_offset);
    }
    return base & ~(GPUVAddr{(std::max)(storage_alignment, u64{1})} - 1);
}

template <typename Memory, typename CbufAddress>
u32 EvaluateTextureHandle(const Shader::Info& info, u32 program, Memory& gpu_memory,
                          CbufAddress&& cbuf_address, u64 storage_alignment, u32 element = 0) {
    return Shader::EvaluateHandleProgram(
               info.handle_programs[program],
               [&](u32 index, u32 offset) -> u32 {
                   const GPUVAddr base{cbuf_address(index)};
                   return base != 0 ? gpu_memory.template Read<u32>(base + offset) : 0U;
               },
               [&](u32 binding, u32 offset) -> u32 {
                   const GPUVAddr base{StorageBufferBase(info, binding, gpu_memory, cbuf_address,
                                                         storage_alignment)};
                   return base != 0 ? gpu_memory.template Read<u32>(base + offset) : 0U;
               },
               element)
        .value_or(0U);
}

template <typename Memory, typename CbufAddress, typename Output>
void EvaluateTextureHandles(const Shader::Info& info, u32 program, Memory& gpu_memory,
                            CbufAddress&& cbuf_address, u64 storage_alignment, u32 count,
                            Output&& output) {
    struct CbufWord {
        u32 index;
        u32 offset;
        u32 value;
    };
    std::array<CbufWord, 16> words;
    size_t num_words{};
    std::array<GPUVAddr, Shader::Info::MAX_SSBOS> bases{};
    u64 known_bases{};
    const auto read_cbuf = [&](u32 index, u32 offset) -> u32 {
        for (size_t word = 0; word < num_words; ++word) {
            if (words[word].index == index && words[word].offset == offset) {
                return words[word].value;
            }
        }
        const GPUVAddr base{cbuf_address(index)};
        const u32 value{base != 0 ? gpu_memory.template Read<u32>(base + offset) : 0U};
        if (num_words < words.size()) {
            words[num_words++] = {index, offset, value};
        }
        return value;
    };
    const auto read_storage = [&](u32 binding, u32 offset) -> u32 {
        if (binding >= bases.size()) {
            return 0U;
        }
        if ((known_bases & (u64{1} << binding)) == 0) {
            bases[binding] =
                StorageBufferBase(info, binding, gpu_memory, cbuf_address, storage_alignment);
            known_bases |= u64{1} << binding;
        }
        return bases[binding] != 0 ? gpu_memory.template Read<u32>(bases[binding] + offset) : 0U;
    };
    for (u32 element = 0; element < count; ++element) {
        output(element, Shader::EvaluateHandleProgram(info.handle_programs[program], read_cbuf,
                                                      read_storage, element)
                            .value_or(0U));
    }
}

class TextureHandleCache {
public:
    static bool Enabled() {
        static constexpr bool enabled = true;
        return enabled;
    }

    template <typename Memory, typename CbufAddress>
    u32 Evaluate(const Shader::Info& info, u32 program, Memory& memory,
                 CbufAddress&& cbuf_address, u64 storage_alignment, u32 element = 0) {
        if (!Enabled()) {
            return EvaluateTextureHandle(info, program, memory, cbuf_address, storage_alignment,
                                         element);
        }
        bool unchanged = valid && last_info == &info && last_program == program &&
                         last_alignment == storage_alignment && last_element == element;
        if (unchanged) {
            for (const auto& input : cbuf_inputs) {
                if (cbuf_address(input.index) != input.address) {
                    unchanged = false;
                    break;
                }
            }
        }
        if (unchanged) {
            for (const auto& input : memory_inputs) {
                const u64 value = input.size == sizeof(u32)
                                      ? memory.template Read<u32>(input.address)
                                      : memory.template Read<u64>(input.address);
                if (value != input.value) {
                    unchanged = false;
                    break;
                }
            }
        }
        if (unchanged) {
            return result;
        }
        valid = false;
        cbuf_inputs.clear();
        memory_inputs.clear();
        RecordingMemory<Memory> recording{memory, memory_inputs};
        result = EvaluateTextureHandle(
            info, program, recording,
            [&](u32 index) -> GPUVAddr {
                const GPUVAddr address = cbuf_address(index);
                cbuf_inputs.push_back({index, address});
                return address;
            },
            storage_alignment, element);
        last_info = &info;
        last_program = program;
        last_alignment = storage_alignment;
        last_element = element;
        valid = true;
        return result;
    }

private:
    struct CbufInput {
        u32 index;
        GPUVAddr address;
    };
    struct MemoryInput {
        GPUVAddr address;
        u64 value;
        size_t size;
    };
    template <typename Memory>
    struct RecordingMemory {
        Memory& memory;
        std::vector<MemoryInput>& inputs;

        template <typename T>
        T Read(GPUVAddr address) const {
            const T value = memory.template Read<T>(address);
            inputs.push_back({address, value, sizeof(T)});
            return value;
        }
    };
    std::vector<CbufInput> cbuf_inputs;
    std::vector<MemoryInput> memory_inputs;
    const Shader::Info* last_info{};
    u64 last_alignment{};
    u32 last_program{};
    u32 last_element{};
    u32 result{};
    bool valid{};
};

}
