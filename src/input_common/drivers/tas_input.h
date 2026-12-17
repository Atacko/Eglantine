// SPDX-FileCopyrightText: Copyright 2020 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <array>
#include <string>
#include <vector>

#include "common/common_types.h"
#include "input_common/input_engine.h"


namespace InputCommon::TasInput {

constexpr size_t PLAYER_NUMBER = 10;

enum class TasButton : u64 {
    BUTTON_A = 1U << 0,
    BUTTON_B = 1U << 1,
    BUTTON_X = 1U << 2,
    BUTTON_Y = 1U << 3,
    STICK_L = 1U << 4,
    STICK_R = 1U << 5,
    TRIGGER_L = 1U << 6,
    TRIGGER_R = 1U << 7,
    TRIGGER_ZL = 1U << 8,
    TRIGGER_ZR = 1U << 9,
    BUTTON_PLUS = 1U << 10,
    BUTTON_MINUS = 1U << 11,
    BUTTON_LEFT = 1U << 12,
    BUTTON_UP = 1U << 13,
    BUTTON_RIGHT = 1U << 14,
    BUTTON_DOWN = 1U << 15,
    BUTTON_SL = 1U << 16,
    BUTTON_SR = 1U << 17,
    BUTTON_HOME = 1U << 18,
    BUTTON_CAPTURE = 1U << 19,
};

struct TasAnalog {
    float x{};
    float y{};
};

enum class TasState {
    Running,
    Recording,
    Stopped,
};

class Tas final : public InputEngine {
public:
    explicit Tas(std::string input_engine_);
    ~Tas() override;

    void RecordInput(u64 buttons, TasAnalog left_axis, TasAnalog right_axis);

    void UpdateThread();

    void StartStop();

    void Stop();

    void Reset();

    bool Record();

    void SaveRecording(bool overwrite_file);

    std::tuple<TasState, size_t, std::array<size_t, PLAYER_NUMBER>> GetStatus() const;

private:
    enum class TasAxis : u8;

    struct TASCommand {
        u64 buttons{};
        TasAnalog l_axis{};
        TasAnalog r_axis{};
    };

    void LoadTasFiles();

    void LoadTasFile(size_t player_index, size_t file_index);

    void WriteTasFile(std::u8string_view file_name);

    TasAnalog ReadCommandAxis(const std::string& line) const;

    u64 ReadCommandButtons(const std::string& line) const;

    void ClearInput();

    std::string WriteCommandButtons(u64 buttons) const;

    std::string WriteCommandAxis(TasAnalog analog) const;

    void SetTasAxis(const PadIdentifier& identifier, TasAxis axis, f32 value);

    size_t script_length{0};
    bool is_recording{false};
    bool is_running{false};
    bool needs_reset{false};
    std::array<std::vector<TASCommand>, PLAYER_NUMBER> commands{};
    std::vector<TASCommand> record_commands{};
    size_t current_command{0};
    TASCommand last_input{};
};
}
