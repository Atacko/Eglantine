// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2021 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <array>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <shared_mutex>
#include <vector>
#include <atomic>

#include "common/container/unordered_map.h"

#include "common/common_types.h"
#include "common/input.h"
#include "common/param_package.h"
#include "common/settings.h"
#include "common/vector_math.h"
#include "hid_core/frontend/motion_input.h"
#include "hid_core/hid_types.h"
#include "hid_core/irsensor/irs_types.h"

namespace Core::HID {
const std::size_t max_emulated_controllers = 2;
const std::size_t output_devices_size = 5;
struct ControllerMotionInfo {
    Common::Input::MotionStatus raw_status{};
    MotionInput emulated{};
};

using ButtonDevices =
    std::array<std::unique_ptr<Common::Input::InputDevice>, Settings::NativeButton::NumButtons>;
using StickDevices =
    std::array<std::unique_ptr<Common::Input::InputDevice>, Settings::NativeAnalog::NumAnalogs>;
using ControllerMotionDevices =
    std::array<std::unique_ptr<Common::Input::InputDevice>, Settings::NativeMotion::NumMotions>;
using TriggerDevices =
    std::array<std::unique_ptr<Common::Input::InputDevice>, Settings::NativeTrigger::NumTriggers>;
using ColorDevices =
    std::array<std::unique_ptr<Common::Input::InputDevice>, max_emulated_controllers>;
using BatteryDevices =
    std::array<std::unique_ptr<Common::Input::InputDevice>, max_emulated_controllers>;
using CameraDevices =
    std::array<std::unique_ptr<Common::Input::InputDevice>, max_emulated_controllers>;
using RingAnalogDevices =
    std::array<std::unique_ptr<Common::Input::InputDevice>, max_emulated_controllers>;
using NfcDevices =
    std::array<std::unique_ptr<Common::Input::InputDevice>, max_emulated_controllers>;
using OutputDevices = std::array<std::unique_ptr<Common::Input::OutputDevice>, output_devices_size>;

using ButtonParams = std::array<Common::ParamPackage, Settings::NativeButton::NumButtons>;
using StickParams = std::array<Common::ParamPackage, Settings::NativeAnalog::NumAnalogs>;
using ControllerMotionParams = std::array<Common::ParamPackage, Settings::NativeMotion::NumMotions>;
using TriggerParams = std::array<Common::ParamPackage, Settings::NativeTrigger::NumTriggers>;
using ColorParams = std::array<Common::ParamPackage, max_emulated_controllers>;
using BatteryParams = std::array<Common::ParamPackage, max_emulated_controllers>;
using CameraParams = std::array<Common::ParamPackage, max_emulated_controllers>;
using RingAnalogParams = std::array<Common::ParamPackage, max_emulated_controllers>;
using NfcParams = std::array<Common::ParamPackage, max_emulated_controllers>;
using OutputParams = std::array<Common::ParamPackage, output_devices_size>;

using ButtonValues = std::array<Common::Input::ButtonStatus, Settings::NativeButton::NumButtons>;
using SticksValues = std::array<Common::Input::StickStatus, Settings::NativeAnalog::NumAnalogs>;
using TriggerValues =
    std::array<Common::Input::TriggerStatus, Settings::NativeTrigger::NumTriggers>;
using ControllerMotionValues = std::array<ControllerMotionInfo, Settings::NativeMotion::NumMotions>;
using ColorValues = std::array<Common::Input::BodyColorStatus, max_emulated_controllers>;
using BatteryValues = std::array<Common::Input::BatteryStatus, max_emulated_controllers>;
using CameraValues = Common::Input::CameraStatus;
using RingAnalogValue = Common::Input::AnalogStatus;
using NfcValues = Common::Input::NfcStatus;
using VibrationValues = std::array<Common::Input::VibrationStatus, max_emulated_controllers>;

constexpr s32 HID_JOYSTICK_MAX = 0x7fff;

struct AnalogSticks {
    AnalogStickState left{};
    AnalogStickState right{};
};

struct InjectedInput {
    NpadButton buttons{};
    std::optional<AnalogStickState> left;
    std::optional<AnalogStickState> right;
};

using InputInjector = std::function<std::optional<InjectedInput>()>;

struct ControllerColors {
    NpadControllerColor fullkey{};
    NpadControllerColor left{};
    NpadControllerColor right{};
};

struct BatteryLevelState {
    NpadPowerInfo dual{};
    NpadPowerInfo left{};
    NpadPowerInfo right{};
};

struct CameraState {
    Core::IrSensor::ImageTransferProcessorFormat format{};
    std::vector<u8> data{};
    std::size_t sample{};
};

struct RingSensorForce {
    f32 force;
};

using NfcState = Common::Input::NfcStatus;

struct ControllerMotion {
    Common::Vec<f32, 3> accel{};
    Common::Vec<f32, 3> gyro{};
    Common::Vec<f32, 3> rotation{};
    Common::Vec<f32, 3> euler{};
    std::array<Common::Vec<f32, 3>, 3> orientation{};
    bool is_at_rest{};
};

enum EmulatedDeviceIndex : u8 {
    LeftIndex,
    RightIndex,
    DualIndex,
    AllDevices,
};

using MotionState = std::array<ControllerMotion, 2>;

struct ControllerStatus {
    ButtonValues button_values{};
    SticksValues stick_values{};
    ControllerMotionValues motion_values{};
    TriggerValues trigger_values{};
    ColorValues color_values{};
    BatteryValues battery_values{};
    VibrationValues vibration_values{};
    CameraValues camera_values{};
    RingAnalogValue ring_analog_value{};
    NfcValues nfc_values{};

    HomeButtonState home_button_state{};
    CaptureButtonState capture_button_state{};
    NpadButtonState npad_button_state{};
    DebugPadButton debug_pad_button_state{};
    AnalogSticks analog_stick_state{};
    MotionState motion_state{};
    NpadGcTriggerState gc_trigger_state{};
    ControllerColors colors_state{};
    BatteryLevelState battery_state{};
    CameraState camera_state{};
    RingSensorForce ring_analog_state{};
    NfcState nfc_state{};
    Common::Input::PollingMode left_polling_mode{};
    Common::Input::PollingMode right_polling_mode{};
};

enum class ControllerTriggerType {
    Button,
    Stick,
    Trigger,
    Motion,
    Color,
    Battery,
    Vibration,
    IrSensor,
    RingController,
    Nfc,
    Connected,
    Disconnected,
    Type,
    All,
};

struct ControllerUpdateCallback {
    std::function<void(ControllerTriggerType)> on_change;
    bool is_npad_service;
};

class EmulatedController {
public:
    explicit EmulatedController(NpadIdType npad_id_type_);
    ~EmulatedController();

    YUZU_NON_COPYABLE(EmulatedController);
    YUZU_NON_MOVEABLE(EmulatedController);

    static NpadStyleIndex MapSettingsTypeToNPad(Settings::ControllerType type);

    static Settings::ControllerType MapNPadToSettingsType(NpadStyleIndex type);

    NpadIdType GetNpadIdType() const;

    void SetNpadStyleIndex(NpadStyleIndex npad_type_);

    NpadStyleIndex GetNpadStyleIndex(bool get_temporary_value = false) const;

    void SetSupportedNpadStyleTag(NpadStyleTag supported_styles);

    void Connect(bool use_temporary_value = false);

    void Disconnect();

    bool IsConnected(bool get_temporary_value = false) const;

    void UnloadInput();

    void EnableConfiguration();

    void DisableConfiguration();

    void EnableSystemButtons();

    void DisableSystemButtons();

    void ResetSystemButtons();

    bool IsConfiguring() const;

    void ReloadInput();

    void ReloadFromSettings();

    void ReloadMappingsFromSettings();

    void ReloadColorsFromSettings();

    void SaveCurrentConfig();

    void RestoreConfig();

    std::vector<Common::ParamPackage> GetMappedDevices() const;

    Common::ParamPackage GetButtonParam(std::size_t index) const;

    Common::ParamPackage GetStickParam(std::size_t index) const;

    Common::ParamPackage GetMotionParam(std::size_t index) const;

    void SetButtonParam(std::size_t index, Common::ParamPackage param);

    void SetStickParam(std::size_t index, Common::ParamPackage param);

    void SetMotionParam(std::size_t index, Common::ParamPackage param);

    void StartMotionCalibration();

    ButtonValues GetButtonsValues() const;

    SticksValues GetSticksValues() const;

    TriggerValues GetTriggersValues() const;

    ControllerMotionValues GetMotionValues() const;

    ColorValues GetColorsValues() const;

    BatteryValues GetBatteryValues() const;

    CameraValues GetCameraValues() const;

    RingAnalogValue GetRingSensorValues() const;

    HomeButtonState GetHomeButtons() const;

    CaptureButtonState GetCaptureButtons() const;

    NpadButtonState GetNpadButtons() const;

    DebugPadButton GetDebugPadButtons() const;

    AnalogSticks GetSticks() const;

    NpadGcTriggerState GetTriggers() const;

    void SetInputInjector(InputInjector injector);

    MotionState GetMotions() const;

    ControllerColors GetColors() const;

    BatteryLevelState GetBattery() const;

    const CameraState& GetCamera() const;

    RingSensorForce GetRingSensorForce() const;

    const NfcState& GetNfc() const;

    bool SetVibration(bool should_vibrate);

    bool SetVibration(u32 slot, Core::HID::VibrationGcErmCommand erm_command);

    bool SetVibration(DeviceIndex device_index, const VibrationValue& vibration);

    VibrationValue GetActualVibrationValue(DeviceIndex device_index) const;

    bool IsVibrationEnabled(std::size_t device_index);

    Common::Input::DriverResult SetPollingMode(EmulatedDeviceIndex device_index,
                                               Common::Input::PollingMode polling_mode);
    Common::Input::PollingMode GetPollingMode(EmulatedDeviceIndex device_index) const;

    bool SetCameraFormat(Core::IrSensor::ImageTransferProcessorFormat camera_format);

    Common::ParamPackage GetRingParam() const;

    void SetRingParam(Common::ParamPackage param);

    bool HasNfc() const;

    bool AddNfcHandle();

    bool RemoveNfcHandle();

    bool StartNfcPolling();

    bool StopNfcPolling();

    bool ReadAmiiboData(std::vector<u8>& data);

    bool WriteNfc(const std::vector<u8>& data);

    bool ReadMifareData(const Common::Input::MifareRequest& request,
                        Common::Input::MifareRequest& out_data);

    bool WriteMifareData(const Common::Input::MifareRequest& request);

    LedPattern GetLedPattern() const;

    void SetLedPattern();

    void SetGyroscopeZeroDriftMode(GyroscopeZeroDriftMode mode);

    int SetCallback(ControllerUpdateCallback update_callback);

    void DeleteCallback(int key);

    void StatusUpdate();

private:
    NpadStyleIndex StyleFromSettings(const Settings::PlayerInput& player) const;

    void LoadMappingsFromSettings(const Settings::PlayerInput& player);

    void LoadDevices();

    void LoadTASParams();

    void LoadVirtualGamepadParams();

    bool IsControllerFullkey(bool use_temporary_value = false) const;

    bool IsControllerSupported(bool use_temporary_value = false) const;

    void SetButton(const Common::Input::CallbackStatus& callback, std::size_t index,
                   Common::UUID uuid);

    void SetStick(const Common::Input::CallbackStatus& callback, std::size_t index,
                  Common::UUID uuid);

    void SetTrigger(const Common::Input::CallbackStatus& callback, std::size_t index,
                    Common::UUID uuid);

    void SetMotion(const Common::Input::CallbackStatus& callback, std::size_t index);

    void SetColors(const Common::Input::CallbackStatus& callback, std::size_t index);

    void SetBattery(const Common::Input::CallbackStatus& callback, std::size_t index);

    void SetCamera(const Common::Input::CallbackStatus& callback);

    void SetRingAnalog(const Common::Input::CallbackStatus& callback);

    void SetNfc(const Common::Input::CallbackStatus& callback);

    NpadColor GetNpadColor(u32 color);

    void TriggerOnChange(ControllerTriggerType type, bool is_service_update);

    NpadButton GetTurboButtonMask() const;

    const NpadIdType npad_id_type;
    NpadStyleTag supported_style_tag{NpadStyleSet::All};
    f32 motion_sensitivity{Core::HID::MotionInput::IsAtRestStandard};
    u32 turbo_button_state{0};
    std::size_t nfc_handles{0};
    std::array<VibrationValue, 2> last_vibration_value{DEFAULT_VIBRATION_VALUE,
                                                       DEFAULT_VIBRATION_VALUE};
    std::array<std::chrono::steady_clock::time_point, 2> last_vibration_timepoint{};

    std::atomic<HID::NpadStyleIndex> npad_type{HID::NpadStyleIndex::None};
    std::atomic<HID::NpadStyleIndex> original_npad_type{HID::NpadStyleIndex::None};
    std::atomic<HID::NpadStyleIndex> npad_type_in_settings{HID::NpadStyleIndex::None};
    std::atomic<bool> suspended_single{false};
    std::atomic<bool> connected_in_settings{false};
    std::atomic<HID::NpadStyleIndex> tmp_npad_type{HID::NpadStyleIndex::None};
    std::atomic<bool> tmp_is_connected{false};
    std::atomic<bool> is_connected{false};
    std::atomic<bool> is_configuring{false};
    std::atomic<bool> is_initialized{false};
    std::atomic<bool> system_buttons_enabled{true};

    ButtonParams button_params;
    StickParams stick_params;
    ControllerMotionParams motion_params;
    TriggerParams trigger_params;
    BatteryParams battery_params;
    ColorParams color_params;
    CameraParams camera_params;
    RingAnalogParams ring_params;
    NfcParams nfc_params;
    Common::ParamPackage android_params;
    OutputParams output_params;

    ButtonDevices button_devices;
    StickDevices stick_devices;
    ControllerMotionDevices motion_devices;
    TriggerDevices trigger_devices;
    BatteryDevices battery_devices;
    ColorDevices color_devices;
    CameraDevices camera_devices;
    RingAnalogDevices ring_analog_devices;
    NfcDevices nfc_devices;
    OutputDevices output_devices;

    ButtonParams tas_button_params;
    StickParams tas_stick_params;
    ButtonDevices tas_button_devices;
    StickDevices tas_stick_devices;

    ButtonParams virtual_button_params;
    StickParams virtual_stick_params;
    ControllerMotionParams virtual_motion_params;
    ButtonDevices virtual_button_devices;
    StickDevices virtual_stick_devices;
    ControllerMotionDevices virtual_motion_devices;

    std::optional<InjectedInput> Injected() const;

    mutable std::mutex callback_mutex;
    ::Common::unordered_map<int, ControllerUpdateCallback> callback_list;

    mutable std::mutex injector_mutex;
    InputInjector injector;
    std::atomic<bool> has_injector{};
    int last_callback_key = 0;

    ControllerStatus controller;
};

}
