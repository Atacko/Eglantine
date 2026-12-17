// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <filesystem>
#include <QDialog>
#include "common/net/net.h"
#include "frontend_common/update_checker.h"

class QRadioButton;
namespace Ui {
class UpdateDialog;
}

class UpdateDialog : public QDialog {
    Q_OBJECT

public:
    static constexpr int SkipVersion = 2;

    explicit UpdateDialog(const Common::Net::Release& release, UpdateChecker::Channel channel,
                          QWidget* parent = nullptr);
    ~UpdateDialog();

    static QString ChannelName(UpdateChecker::Channel channel);

#if defined(ENABLE_UPDATE_CHECKER) && defined(__linux__)
    static void Restart(QWidget* window, const QString& target);
#endif

#if defined(ENABLE_UPDATE_CHECKER) && defined(_WIN32)
    static bool LaunchInstaller(QWidget* window, const QString& staging);

    static bool ReportPendingBackup();
#endif

private slots:
    void Download();

private:
    bool DownloadTo(const QString& filename);

#if defined(ENABLE_UPDATE_CHECKER) && defined(__linux__)
    void InstallInPlace(const std::filesystem::path& target);
#endif
#if defined(ENABLE_UPDATE_CHECKER) && defined(_WIN32)
    void InstallOnRestart(const std::filesystem::path& exe);
#endif

    Ui::UpdateDialog* ui;
    QList<QRadioButton*> m_buttons;
    Common::Net::Asset m_asset;
};
