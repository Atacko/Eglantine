// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <functional>
#include <optional>
#include <span>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "common/common_types.h"
#include "shader_recompiler/backend/bindings.h"
#include "shader_recompiler/environment.h"
#include "shader_recompiler/frontend/ir/program.h"
#include "shader_recompiler/runtime_info.h"

namespace VideoCommon {

class StageCache {
public:
    struct Emitted {
        std::vector<u8> runtime_key;
        std::vector<u32> spirv;
        Shader::IR::Program program;
        Shader::Backend::Bindings bindings_out;
    };

    struct Translation {
        std::vector<u8> signature;
        struct Read {
            u8 kind;
            u32 a, b, c;
            u64 value;
        };
        std::vector<Read> reads;
        Shader::IR::Program program;

        mutable std::mutex emitted_mutex;
        mutable std::vector<std::shared_ptr<const Emitted>> emitted;

        mutable std::atomic<u64> last_used{};
        mutable std::atomic<size_t> bytes{};
    };

    class Recorder final : public Shader::Environment {
    public:
        explicit Recorder(Shader::Environment& inner);

        u64 ReadInstruction(u32 address) override;
        bool IsNativeProgram() const override;
        std::optional<Shader::Ampere::NativeAmpereView> NativeAmpereProgram() const override;
        bool IsCbufStorageBufferPointer(u32 index, u32 offset) override;
        bool IsCbufIndirectStorageBufferPointer(u32 index, u32 offset, u32 indirect) override;
        u32 ReadCbufValue(u32 index, u32 offset) override;
        Shader::TextureType ReadTextureType(u32 handle) override;
        Shader::TexturePixelFormat ReadTexturePixelFormat(u32 handle) override;
        bool IsTexturePixelFormatInteger(u32 handle) override;
        u32 ReadViewportTransformState() override;
        u32 TextureBoundBuffer() const override;
        u32 LocalMemorySize() const override;
        u32 SharedMemorySize() const override;
        std::array<u32, 3> WorkgroupSize() const override;
        bool HasHLEMacroState() const override;
        std::optional<Shader::ReplaceConstant> GetReplaceConstBuffer(u32 bank, u32 offset) override;
        void Dump(u64 pipeline_hash, u64 shader_hash) override;

        std::vector<Translation::Read> TakeReads() {
            return std::move(reads);
        }

    private:
        u64 Log(u8 kind, u32 a, u32 b, u32 c, u64 value);

        Shader::Environment& inner;
        std::vector<Translation::Read> reads;
        std::unordered_set<u64> logged;
    };

    class InFlight {
    public:
        InFlight() = default;
        InFlight(StageCache* cache, std::vector<u64> hashes);
        ~InFlight();
        InFlight(InFlight&& other) noexcept;
        InFlight& operator=(InFlight&& other) noexcept;
        InFlight(const InFlight&) = delete;
        InFlight& operator=(const InFlight&) = delete;

        void Release();

    private:
        StageCache* cache{};
        std::vector<u64> hashes;
    };

    StageCache();

    [[nodiscard]] bool Enabled() const noexcept {
        return enabled;
    }

    [[nodiscard]] bool Verify() const noexcept {
        return verify;
    }

    [[nodiscard]] static std::vector<u8> Signature(Shader::Environment& env, u64 unique_hash,
                                                   size_t slot);

    [[nodiscard]] static u64 SignatureHash(const std::vector<u8>& signature);

    bool WaitForInFlight(std::span<const u64> hashes, std::chrono::milliseconds limit,
                         const std::function<bool()>& help = {});

    [[nodiscard]] InFlight ClaimInFlight(std::span<const u64> hashes);

    [[nodiscard]] std::shared_ptr<const Translation> Find(const std::vector<u8>& signature,
                                                          Shader::Environment& env);

    [[nodiscard]] std::shared_ptr<const Emitted> FindEmitted(const Translation& translation,
                                                             const std::vector<u8>& runtime_key);

    void Insert(std::shared_ptr<Translation> translation, std::shared_ptr<const Emitted> emitted);

    void AddEmitted(const Translation& translation, std::shared_ptr<const Emitted> emitted);

    [[nodiscard]] static std::vector<u8> RuntimeKey(const Shader::RuntimeInfo& info,
                                                    const Shader::Backend::Bindings& bindings);

    [[nodiscard]] static Shader::IR::Program Summary(const Shader::IR::Program& program);

    [[nodiscard]] static bool SameSummary(const Shader::IR::Program& a,
                                          const Shader::IR::Program& b);

    void CountReuse(bool emitted);
    void CountTranslated();
    void CountVerifyMismatch(u64 unique_hash);
    void CountInFlightWait(size_t stages, size_t reused);

private:
    void Account(const Translation& translation, size_t added);
    void Log();

    bool enabled{};
    bool verify{};

    std::mutex mutex;
    std::unordered_map<u64, std::vector<std::shared_ptr<const Translation>>> translations;
    size_t bytes{};

    std::atomic<u64> reused_emitted{};
    std::atomic<u64> reused_translation{};
    std::atomic<u64> translated{};
    std::atomic<u64> verify_mismatches{};
    std::atomic<u64> use_clock{};
    std::atomic<u64> evicted{};
    std::atomic<u64> deduplicated{};
    std::atomic<u64> in_flight_waits{};
    std::atomic<u64> in_flight_waited_stages{};
    std::atomic<u64> in_flight_reused{};
    std::atomic<u64> in_flight_helped{};

    std::mutex in_flight_mutex;
    std::condition_variable in_flight_cv;
    std::unordered_set<u64> in_flight;
    std::atomic<s64> last_log{};
};

}
