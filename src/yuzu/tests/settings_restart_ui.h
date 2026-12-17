// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <QObject>

class SettingsRestartUiTest : public QObject {
    Q_OBJECT

private slots:
    void snapshotClassifiesRestartRequirements();
    void restartPromptShowsEmulatorRestartAndAccepts();
    void restartPromptDefaultsToLaterOnEscape();
    void gameRestartPromptIsSuppressedWithoutRunningGame();
    void gameRestartPromptReturnsGameWhenRunning();
    void emulatorRestartPromptWarnsWhenGameRunning();
    void configSavePersistsChangedSetting();
};
