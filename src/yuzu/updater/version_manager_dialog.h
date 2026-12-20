// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <map>
#include <optional>
#include <string>
#include <vector>
#include <QDialog>
#include <QFutureWatcher>
#include "common/net/net.h"
#include "frontend_common/tester_build.h"

class QLabel;
class QListWidget;
class QPushButton;

class VersionManagerDialog : public QDialog {
    Q_OBJECT

public:
    explicit VersionManagerDialog(QWidget* parent = nullptr);
    ~VersionManagerDialog() override;

private:
    struct CommitList {
        std::string key;
        std::vector<Common::Net::Commit> commits;
        bool local{};
        int status{};
    };

    struct Branch {
        std::optional<TesterBuild::Source> source;
        std::vector<TesterBuild::InstallInfo> installs;
        bool release{};

        std::string Key() const;
    };

    void Reload();
    void FillBranches(const std::string& keep);
    bool IsStarting(const TesterBuild::InstallInfo& install) const;
    bool ReleaseIsRunning() const;
    void LaunchRelease();
    void OnBranchSelected();
    void ShowCommits(const CommitList& list);
    void UpdateButtons();

    void AddBranch();
    void ShowBranchMenu(const QPoint& pos);
    void SelectSource(const TesterBuild::Source& source);
    void SaveSources();

    void BuildSelected();
    void DeleteSelected();
    void LaunchSelected();

    const Branch* SelectedBranch() const;
    std::optional<Common::Net::Commit> SelectedCommit() const;
    const TesterBuild::InstallInfo* SelectedInstall() const;
    bool IsRunning(const TesterBuild::InstallInfo& install) const;
    bool SaveState();

    TesterBuild::Layout m_layout;
    TesterBuild::State m_state;
    std::vector<Branch> m_branches;
    QString m_release_exe;
    std::vector<TesterBuild::Source> m_saved;
    QStringList m_branch_names;
    std::map<std::string, CommitList> m_cache;
    std::vector<Common::Net::Commit> m_shown;
    bool m_first_is_latest{};

    QListWidget* m_branch_list;
    QPushButton* m_add_branch;
    QListWidget* m_commit_list;
    QLabel* m_status;
    QPushButton* m_build;
    QPushButton* m_delete;
    QPushButton* m_launch;
    QFutureWatcher<CommitList> m_watcher;
};
