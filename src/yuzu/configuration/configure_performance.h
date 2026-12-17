// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <filesystem>
#include <functional>
#include <set>
#include <string>
#include <vector>
#include <QObject>
#include <QWidget>
#include "qt_common/util/vk.h"
#include "yuzu/configuration/configuration_shared.h"

class QCheckBox;
class QComboBox;
class QLabel;
class QStackedWidget;

namespace Core {
class System;
}

namespace ConfigurationShared {
class Builder;
class Widget;
}

namespace Performance {

enum class Platform { Nvidia, Amd, Intel, MacOs };

[[nodiscard]] const VkDeviceInfo::Record* PrimaryDevice(
    const std::vector<VkDeviceInfo::Record>& records);

class State : public QObject {
    Q_OBJECT

public:
    explicit State(QObject* parent = nullptr);

    [[nodiscard]] bool IsEnabled(const std::string& line) const;
    void SetEnabled(const std::string& line, bool enabled);
    void Apply() const;
    [[nodiscard]] std::string Fingerprint() const;
    [[nodiscard]] static std::filesystem::path SwitchFilePath();

signals:
    void Changed();

private:
    std::set<std::string> enabled;
};

}

class ConfigurePerformance : public QWidget {
    Q_OBJECT

public:
    explicit ConfigurePerformance(Performance::Platform platform_, Performance::State& state_,
                                  const std::vector<VkDeviceInfo::Record>& records,
                                  QWidget* parent = nullptr);
    ~ConfigurePerformance() override;

private:
    struct Row {
        std::string line;
        QCheckBox* box{};
    };

    void AddDefaults();
    void Refresh();

    Performance::Platform platform;
    Performance::State& state;
    std::vector<Row> rows;
    std::vector<std::string> recommended_lines;
};

class ConfigureGpu : public QWidget {
    Q_OBJECT

public:
    explicit ConfigureGpu(Performance::State& state,
                          const std::vector<VkDeviceInfo::Record>& records,
                          QWidget* parent = nullptr);
    ~ConfigureGpu() override;

private:
    QComboBox* vendor_combo{};
    QStackedWidget* pages{};
};

class ConfigureShaders : public ConfigurationShared::Tab {
    Q_OBJECT

public:
    explicit ConfigureShaders(const Core::System& system_,
                              const ConfigurationShared::Builder& builder,
                              const std::vector<VkDeviceInfo::Record>& records,
                              QWidget* parent = nullptr);
    ~ConfigureShaders() override;

    void ApplyConfiguration() override;
    void SetConfiguration() override;

    static bool IsShaderSetting(u32 id);

    static void SetUpMeshShaderMode(ConfigurationShared::Widget* widget,
                                    const std::vector<VkDeviceInfo::Record>& records,
                                    std::vector<std::function<void(bool)>>& apply_funcs);

private:
    const Core::System& system;
    std::vector<std::function<void(bool)>> apply_funcs;
};

class ConfigureRam : public ConfigurationShared::Tab {
    Q_OBJECT

public:
    explicit ConfigureRam(const Core::System& system_, const ConfigurationShared::Builder& builder,
                          QWidget* parent = nullptr);
    ~ConfigureRam() override;

    void ApplyConfiguration() override;
    void SetConfiguration() override;

private:
    const Core::System& system;
    std::vector<std::function<void(bool)>> apply_funcs;
};
