// SPDX-FileCopyrightText: Copyright 2022 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <span>
#include <vector>

#include "audio_core/renderer/nodes/edge_matrix.h"
#include "common/alignment.h"
#include "common/common_types.h"

namespace AudioCore::Renderer {
class NodeStates {
    enum class SearchState {
        Unknown,
        Found,
        Complete,
    };

    struct Stack {
        static u32 CalcBufferSize(u32 count) {
            return count * sizeof(u32);
        }

        void Reset(u32* buffer_, u32 size_) {
            stack = {buffer_, size_};
            size = size_;
            pos = 0;
            unk_10 = size_;
        }

        u32 Count() const {
            return pos;
        }

        void push(u32 data) {
            stack[pos++] = data;
        }

        u32 pop() {
            return stack[--pos];
        }

        u32 top() const {
            return stack[pos - 1];
        }

        std::span<u32> stack{};
        u32 size{};
        u32 pos{};
        u32 unk_10{};
    };

public:
    static u64 GetWorkBufferSize(u32 count) {
        return (Common::AlignUp(count, 0x40) / sizeof(u64)) * 2 + count * sizeof(BitArray) +
               count * Stack::CalcBufferSize(count);
    }

    void Initialize(std::span<u8> buffer_, u64 node_buffer_size, u32 count);

    bool Tsort(const EdgeMatrix& edge_matrix);

    bool DepthFirstSearch(const EdgeMatrix& edge_matrix, Stack& stack);

    SearchState GetState(u32 id) const;

    void PushTsortResult(u32 id);

    void SetState(u32 id, SearchState state);

    void ResetState();

    u32 GetNodeCount() const;

    std::pair<std::span<u32>::reverse_iterator, size_t> GetSortedResuls() const;

private:
    u32 node_count{};
    u32 result_pos{};
    BitArray nodes_found{};
    BitArray nodes_complete{};
    std::span<u32> results{};
    Stack stack{};
};

}
