// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include <SDL3/SDL.h>

#include "common/input.h"

namespace InputCommon {

bool IsRenHDrumBuilt();

bool IsRenHDrumLoaded();

int GetRenHDrumConnectedTransport();

int GetRenHDrumConnectedKind();

int GetRenHDrumXboxTriggers();

bool GetRenHDrumXboxNeedsRawInput();

struct RenHDrumOption {
    std::string key;
    std::string label;
    std::string help;
    std::vector<std::string> choices;
    int kind{};
    int min{};
    int max{};
    int step{};
    int def{};
    unsigned devices{};
    int tier{};
    int link{};
    int requires_row{};
};

std::vector<RenHDrumOption> GetRenHDrumOptions();

class RenHDrumPad {
public:
    static std::shared_ptr<RenHDrumPad> Create(SDL_Joystick* joystick, SDL_Gamepad* gamepad);

    ~RenHDrumPad();

    RenHDrumPad(const RenHDrumPad&) = delete;
    RenHDrumPad& operator=(const RenHDrumPad&) = delete;

    void Shutdown();

    bool IsActive() const;

    bool Vibrate(std::int64_t now_us, bool is_right, const Common::Input::VibrationStatus& status);

    void Tick(std::int64_t now_us);

private:
    struct Impl;
    explicit RenHDrumPad(std::unique_ptr<Impl> impl_);

    std::unique_ptr<Impl> impl;
};

struct RenHDrumDevice {
    std::uint16_t vendor_id;
    std::uint16_t product_id;
    const char* official_name;
    const char* features;
    enum class Kind { Switch, DualSense } kind;
};

const std::vector<RenHDrumDevice>& RenHDrumDeviceList();

}
