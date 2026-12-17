// SPDX-FileCopyrightText: 2016 Citra Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include <memory>
#include <type_traits>
#include <vector>
#include <QCoreApplication>
#include <QMessageBox>
#include <QPushButton>
#include "yuzu/configuration/configuration_shared.h"

namespace ConfigurationShared {

RestartChoice AskRestart(QWidget* parent, const Settings::RestartChanges& changes,
                         bool game_running) {
    const bool emulator = changes.RequiresEmulatorRestart();
    if (!emulator && (!changes.RequiresGameRestart() || !game_running)) {
        return RestartChoice::Later;
    }

    const auto translate = [](const char* text) {
        return QCoreApplication::translate("ConfigurationShared", text);
    };

    QMessageBox box{parent};
    box.setObjectName(QStringLiteral("restartRequiredDialog"));
    box.setWindowTitle(translate("Restart Required"));
    box.setIcon(QMessageBox::Question);
    if (emulator) {
        QString text = translate("Some changed settings take effect only after Eglantine "
                                 "restarts.\n\nRestart Eglantine now?");
        if (game_running) {
            text += translate("\n\nRestarting Eglantine stops the running game. You will be "
                              "asked to confirm before unsaved progress is lost.");
        }
        box.setText(text);
    } else {
        box.setText(translate("Some changed settings take effect only after the game restarts."
                              "\n\nRestart the game now? You will be asked to confirm before "
                              "unsaved progress is lost."));
    }

    auto* const restart = box.addButton(translate("Restart Now"), QMessageBox::AcceptRole);
    restart->setObjectName(QStringLiteral("restartNowButton"));
    auto* const later = box.addButton(translate("Later"), QMessageBox::RejectRole);
    later->setObjectName(QStringLiteral("restartLaterButton"));
    box.setDefaultButton(later);
    box.setEscapeButton(later);
    box.exec();
    if (box.clickedButton() != restart) {
        return RestartChoice::Later;
    }
    return emulator ? RestartChoice::Emulator : RestartChoice::Game;
}

Tab::Tab(std::shared_ptr<std::vector<Tab*>> group, QWidget* parent) : QWidget(parent) {
    if (group != nullptr) {
        group->push_back(this);
    }
}

Tab::~Tab() = default;

}
