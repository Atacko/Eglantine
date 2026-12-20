// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <atomic>
#include <chrono>
#include <optional>

#include <QThread>
#include "common/common_types.h"
#include "common/logging.h"
#include "common/thread.h"

namespace Core {
class System;
}

namespace VideoCore {
enum class LoadCallbackStage;
}

class EmuThread final : public QThread {
    Q_OBJECT

public:
    explicit EmuThread();
    ~EmuThread() override;

    void run() override;

    void SetRunning(bool should_run) {
        {
            std::unique_lock run_lk{m_should_run_mutex};
            m_should_run = should_run;
            m_should_run_cv.notify_one();
        }

        if (!should_run) {
            m_stopped.Wait();
        }
    }

    bool IsRunning() const {
        return m_should_run;
    }

    void ForceStop() {
        LOG_WARNING(Frontend, "Force stopping EmuThread");
        m_stop_source.request_stop();
    }

    bool HasStopped() const {
        return m_core_stopped.load(std::memory_order_acquire);
    }

    bool WaitForStop(std::chrono::nanoseconds timeout) {
        return m_stopped_event.WaitFor(timeout);
    }

    void RequestDiskShaderCacheReload(u64 program_id) {
        std::unique_lock run_lk{m_should_run_mutex};
        m_pending_shader_cache_title = program_id;
        m_should_run_cv.notify_one();
    }

private:
    void EmulationPaused(std::unique_lock<std::mutex>& lk);
    void EmulationResumed(std::unique_lock<std::mutex>& lk);
    void ReloadDiskShaderCache(u64 program_id);

private:
    std::stop_source m_stop_source;
    std::atomic_bool m_core_stopped{};
    Common::Event m_stopped_event;
    std::mutex m_should_run_mutex;
    std::condition_variable_any m_should_run_cv;
    Common::Event m_stopped;
    bool m_should_run{true};
    std::optional<u64> m_pending_shader_cache_title;

signals:
    void DebugModeEntered();

    void DebugModeLeft();

    void LoadProgress(VideoCore::LoadCallbackStage stage, std::size_t value, std::size_t total);

    void ShaderCacheReloadStarted();
    void ShaderCacheReloadFinished();
};
