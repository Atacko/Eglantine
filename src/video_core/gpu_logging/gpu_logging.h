// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <array>
#include <chrono>
#include <memory>
#include <mutex>
#include <set>
#include <span>
#include <string>
#include "common/container/unordered_map.h"
#include <vector>

#include "common/common_types.h"

namespace Common::FS {
class IOFile;
}

namespace Vulkan {
class Device;
}

namespace GPU::Logging {

enum class LogLevel : u8 {
    Off = 0,
    Errors = 1,
    Standard = 2,
    Verbose = 3,
    All = 4,
};

enum class DriverType : u8 {
    Unknown,
    Turnip,
    Qualcomm,
};

struct VulkanCallEntry {
    std::chrono::microseconds timestamp;
    std::string call_name;
    std::string parameters;
    int result;
    u32 thread_id;
};

struct MemoryAllocationEntry {
    uintptr_t memory_handle;
    u64 size;
    u32 memory_flags;
    std::chrono::microseconds timestamp;
    bool is_device_local;
    bool is_host_visible;
};

struct GPUStateSnapshot {
    std::vector<VulkanCallEntry> recent_calls;
    std::vector<std::string> active_shaders;
    std::string pipeline_state;
    std::string memory_status;
    std::string driver_debug_info;
    std::chrono::microseconds timestamp;
    DriverType driver_type;
};

class GPULogger {
public:
    static GPULogger& GetInstance();

    GPULogger(const GPULogger&) = delete;
    GPULogger& operator=(const GPULogger&) = delete;

    void Initialize(LogLevel level, DriverType detected_driver = DriverType::Unknown);
    void Shutdown();

    void LogVulkanCall(const std::string& call_name, const std::string& params, int result);
    void LogMemoryAllocation(uintptr_t memory, u64 size, u32 memory_flags);
    void LogMemoryDeallocation(uintptr_t memory);
    void LogShaderCompilation(const std::string& shader_name, const std::string& shader_info);
    void LogPipelineStateChange(const std::string& state_info);
    void LogDriverDebugInfo(const std::string& debug_info);

    void LogExtensionUsage(const std::string& extension_name, const std::string& function_name);

    void LogRenderPassBegin(const std::string& render_pass_info);
    void LogRenderPassEnd();

    void LogPipelineBind(bool is_compute, const std::string& pipeline_info);

    void LogDescriptorSetBind(const std::string& descriptor_info);

    void LogPipelineBarrier(const std::string& barrier_info);

    void LogImageOperation(const std::string& operation, const std::string& image_info);

    void LogClearOperation(const std::string& clear_info);

    GPUStateSnapshot GetCurrentSnapshot();
    void DumpStateToFile(const std::string& crash_reason);

    void SetLogLevel(LogLevel level);
    void EnableVulkanCallTracking(bool enabled);
    void EnableMemoryTracking(bool enabled);
    void EnableDriverDebugInfo(bool enabled);
    void SetRingBufferSize(size_t entries);

    LogLevel GetLogLevel() const;
    DriverType GetDriverType() const;
    std::string GetStatistics() const;
    bool IsInitialized() const;

private:
    GPULogger();
    ~GPULogger();

    void WriteToLog(const std::string& message);
    void RotateLogFile();
    std::string FormatTimestamp(std::chrono::microseconds timestamp) const;
    std::string FormatMemorySize(u64 bytes) const;

    bool initialized = false;
    LogLevel current_level = LogLevel::Off;
    DriverType detected_driver = DriverType::Unknown;

    std::vector<VulkanCallEntry> call_ring_buffer;
    size_t ring_buffer_index = 0;
    size_t ring_buffer_size = 512;
    mutable std::mutex ring_buffer_mutex;

    ::Common::unordered_map<uintptr_t, MemoryAllocationEntry> memory_allocations;
    mutable std::mutex memory_mutex;

    u64 total_vulkan_calls = 0;
    u64 total_allocations = 0;
    u64 total_deallocations = 0;
    u64 current_allocated_bytes = 0;
    u64 peak_allocated_bytes = 0;

    std::unique_ptr<Common::FS::IOFile> gpu_log_file;
    mutable std::mutex file_mutex;
    u64 bytes_written = 0;

    bool track_vulkan_calls = true;
    bool track_memory = false;
    bool capture_driver_debug = false;

    std::set<std::string> used_extensions;
    mutable std::mutex extension_mutex;

    std::string stored_driver_debug_info;
    std::string stored_pipeline_state;
    mutable std::mutex state_mutex;
};

[[nodiscard]] bool IsActive() noexcept;

void DumpSpirvShader(u64 shader_hash, std::span<const u32> spirv_code);

inline const char* GetShaderStageName(size_t stage_index) {
    static constexpr std::array<const char*, 5> stage_names{
        "vertex", "tess_control", "tess_eval", "geometry", "fragment"
    };
    return stage_index < stage_names.size() ? stage_names[stage_index] : "unknown";
}

}
