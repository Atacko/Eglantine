// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

struct PerfThreadGroup {
    std::string name;
    int count = 0;
    double busy_max = 0.0;
};

struct PerfHostSnapshot {
    std::vector<PerfThreadGroup> threads;
    std::optional<double> gpu_busy;
    bool gpu_busy_device_wide = false;
    std::optional<double> process_cpu;
    std::optional<unsigned long long> ram_used;
    std::string cpu_name;
    std::optional<double> cpu_temp;
    std::optional<double> gpu_temp;
};

class PerfSampler {
public:
    PerfSampler();
    ~PerfSampler();

    PerfSampler(const PerfSampler&) = delete;
    PerfSampler& operator=(const PerfSampler&) = delete;

    PerfHostSnapshot Snapshot() const;

private:
    struct Impl;

    void Run(std::stop_token stop);

    std::unique_ptr<Impl> impl;
    mutable std::mutex mutex;
    PerfHostSnapshot snapshot;
    std::jthread thread;
};
