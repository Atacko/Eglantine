// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <cstdlib>

#include <algorithm>
#include <deque>
#include <optional>

#include "common/common_types.h"
#include "video_core/nx2_front_options.h"

namespace VideoCommon {

class SplitWriteTracker {
public:
    enum class Effect : u8 {
        Unknown,
        None,
        Gpu,
        Draw,
    };

    enum class WriteKind : u8 {
        Other,
        ConstantBuffer,
    };

    [[nodiscard]] static constexpr Effect Combine(Effect a, Effect b) {
        if (a == Effect::Unknown || b == Effect::Unknown) {
            return Effect::Unknown;
        }
        if (a == Effect::Gpu || b == Effect::Gpu) {
            return Effect::Gpu;
        }
        return a == Effect::Draw || b == Effect::Draw ? Effect::Draw : Effect::None;
    }

    static constexpr size_t MaxWrites = 512;

    struct KnownRelease {
        u64 address;
        u64 position;
        u32 value;
    };

    NX2_FRONT_INLINE void Entry(Effect effect, u64 end) {
        if (effect == Effect::Unknown) {
            unknown = end;
        } else if (effect == Effect::Gpu) {
            gpu = end;
            writer = end;
        } else if (effect == Effect::Draw) {
            gpu = end;
            if (draw_epochs.empty() || draw_epochs.back().epoch != entry_epoch) {
                draw_epochs.push_back({end, entry_epoch});
            } else {
                draw_epochs.back().position = end;
            }
        }
        entry_epoch = 0;
    }

    void DrawEpoch(u64 epoch) {
        entry_epoch = entry_epoch == 0 ? epoch : (std::min)(entry_epoch, epoch);
    }

    void Write(u64 begin, u64 end_address, u64 end, WriteKind kind = WriteKind::Other) {
        if (begin >= end_address) {
            return;
        }
        while (!releases.empty() && releases.back().position == end) {
            releases.pop_back();
        }
        if (!writes.empty()) {
            PendingWrite& last = writes.back();
            if (begin <= last.end && last.begin <= end_address) {
                last.begin = (std::min)(last.begin, begin);
                last.end = (std::max)(last.end, end_address);
                last.position = end;
                if (last.kind != kind) {
                    last.kind = WriteKind::Other;
                }
                return;
            }
        }
        if (writes.size() >= MaxWrites) {
            unknown = (std::max)(unknown, end);
            writes.clear();
            return;
        }
        writes.push_back({begin, end_address, end, kind});
    }

    void Release(u64 address, u64 position, u32 value) {
        if (releases.size() == MaxWrites) {
            releases.pop_front();
        }
        releases.push_back({address, position, value});
    }

    [[nodiscard]] std::optional<KnownRelease> ReleaseTo(u64 address, u64 consumed,
                                                       bool writer_set) const {
        const u64 begin = address & ~u64{0xf};
        const u64 target = writer_set ? WriterReadTarget(begin, begin + 16)
                                      : ReadTarget(begin, begin + 16);
        for (auto it = releases.rbegin(); it != releases.rend(); ++it) {
            if (it->position <= consumed) {
                break;
            }
            if (it->address == address) {
                if (target > it->position || unknown >= it->position ||
                    (!writer_set && gpu > it->position)) {
                    return std::nullopt;
                }
                return *it;
            }
        }
        return std::nullopt;
    }

    void Retire(u64 consumed) {
        while (!releases.empty() && releases.front().position <= consumed) {
            releases.pop_front();
        }
        while (!writes.empty() && writes.front().position <= consumed) {
            writes.pop_front();
        }
        while (!draw_epochs.empty() && draw_epochs.front().position <= consumed) {
            draw_epochs.pop_front();
        }
    }

    [[nodiscard]] u64 LastWriteTo(u64 begin, u64 end) const {
        for (auto it = writes.rbegin(); it != writes.rend(); ++it) {
            if (it->begin < end && begin < it->end) {
                return it->position;
            }
        }
        return 0;
    }

    [[nodiscard]] u64 LastWriteTo(u64 begin, u64 end, WriteKind kind) const {
        for (auto it = writes.rbegin(); it != writes.rend(); ++it) {
            if (it->kind == kind && it->begin < end && begin < it->end) {
                return it->position;
            }
        }
        return 0;
    }

    [[nodiscard]] u64 ReadTarget(u64 begin, u64 end) const {
        return (std::max)({unknown, gpu, LastWriteTo(begin, end)});
    }

    [[nodiscard]] u64 WriterReadTarget(u64 begin, u64 end) const {
        return (std::max)({unknown, writer, LastWriteTo(begin, end)});
    }

    [[nodiscard]] bool DrawsValid(u64 consumed, u64 epoch) const {
        for (const EpochRecord& record : draw_epochs) {
            if (record.position > consumed && record.epoch != epoch) {
                return false;
            }
        }
        return true;
    }

    template <typename Pred>
    [[nodiscard]] bool AnyPendingWrite(u64 consumed, u64 limit, Pred&& touches) const {
        for (const PendingWrite& write : writes) {
            if (write.position > limit) {
                break;
            }
            if (write.position > consumed && touches(write.begin, write.end)) {
                return true;
            }
        }
        return false;
    }

    [[nodiscard]] u64 LastWriter() const {
        return writer;
    }
    [[nodiscard]] u64 LastUnknown() const {
        return unknown;
    }
    [[nodiscard]] u64 LastGpu() const {
        return gpu;
    }
    void Reset() {
        writes.clear();
        releases.clear();
        draw_epochs.clear();
        unknown = 0;
        gpu = 0;
        writer = 0;
        entry_epoch = 0;
    }

private:
    struct PendingWrite {
        u64 begin;
        u64 end;
        u64 position;
        WriteKind kind;
    };
    struct EpochRecord {
        u64 position;
        u64 epoch;
    };
    std::deque<PendingWrite> writes;
    std::deque<KnownRelease> releases;
    std::deque<EpochRecord> draw_epochs;
    u64 unknown{};
    u64 gpu{};
    u64 writer{};
    u64 entry_epoch{};
};

}
