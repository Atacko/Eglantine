// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <QWidget>

class QCheckBox;
class QLineEdit;
class QSpinBox;
class QWidget;

class ConfigureMcp : public QWidget {
    Q_OBJECT

public:
    explicit ConfigureMcp(QWidget* parent = nullptr);
    ~ConfigureMcp() override;

    void ApplyConfiguration();

private:
    void SetConfiguration();
    void UpdateEnabledState();

    QCheckBox* enable = nullptr;
    QSpinBox* port = nullptr;
    QCheckBox* writes = nullptr;
    QLineEdit* token = nullptr;
    QWidget* details = nullptr;
    QCheckBox* debug_server = nullptr;
    QSpinBox* debug_server_port = nullptr;
};
