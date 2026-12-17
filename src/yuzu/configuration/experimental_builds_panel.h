// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <vector>
#include <QFutureWatcher>
#include <QWidget>
#include "frontend_common/tester_build.h"

class QLabel;
class QLineEdit;
class QPushButton;
class QTreeWidget;

class ExperimentalBuildsPanel : public QWidget {
    Q_OBJECT

public:
    explicit ExperimentalBuildsPanel(QWidget* parent = nullptr);
    ~ExperimentalBuildsPanel() override;

signals:
    void OpenVersionManagerRequested();
    void LaunchRequested(const QString& install_dir);

private:
    void Browse();
    void ChangeFolder(const QString& folder);
    void Refresh();
    void DeleteBuilds();
    const TesterBuild::InstallInfo* SelectedInstall() const;
    void UpdateSelectionButtons();
    void LaunchSelected();
    void DeleteSelected();

    QLineEdit* m_folder;
    QPushButton* m_browse;
    QTreeWidget* m_builds;
    QLabel* m_empty;
    QWidget* m_selection_buttons;
    QPushButton* m_launch;
    QPushButton* m_delete_one;
    QPushButton* m_open;
    QPushButton* m_delete;
    QFutureWatcher<quint64> m_size_watcher;
    std::vector<TesterBuild::InstallInfo> m_installs;
};
