// SPDX-FileCopyrightText: 2016 Citra Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <memory>
#include <vector>
#include <QString>
#include <QWidget>
#include <qobjectdefs.h>
#include "common/settings_restart.h"

class QObject;

namespace ConfigurationShared {

enum class RestartChoice {
    Later,
    Emulator,
    Game,
};

[[nodiscard]] RestartChoice AskRestart(QWidget* parent, const Settings::RestartChanges& changes,
                                       bool game_running);

class Tab : public QWidget {
    Q_OBJECT

public:
    explicit Tab(std::shared_ptr<std::vector<Tab*>> group, QWidget* parent = nullptr);
    ~Tab();

    virtual void ApplyConfiguration() = 0;
    virtual void SetConfiguration() = 0;
};

}
