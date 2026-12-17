// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <filesystem>
#include <optional>
#include <QString>
#include <QStringList>
#include "frontend_common/tester_build.h"

class QWidget;

namespace TesterLauncher {

std::filesystem::path StateFile();

std::filesystem::path Root();
std::filesystem::path RootSettingFile();

bool IsRunningInstall(const TesterBuild::InstallInfo& install);

QString LaunchQuestion(const TesterBuild::InstallInfo& install);

bool SwitchAndLaunch(const TesterBuild::InstallInfo& install, QWidget* main_window);

QString SelfExe();

bool IsTesterBuild();

std::optional<std::string> FollowedBranchCommit(const TesterBuild::State& state);

std::optional<std::string> CurrentCommit(const TesterBuild::State& state);

QString BuilderExe(const TesterBuild::State& state);

struct RemoteResult {
    std::optional<TesterBuild::RemoteInfo> info;
    int status{};
};

RemoteResult FetchRemote(const TesterBuild::Source& source);

bool StartDetached(const QString& program, const QStringList& args,
                   const QString& working_dir = {});

bool StartBuilder(const QString& exe, bool force, const QString& source = {},
                  bool close_caller = true, const QString& commit = {});

class CallerProcess {
public:
    CallerProcess() = default;
    explicit CallerProcess(qint64 pid);
    ~CallerProcess();
    CallerProcess(const CallerProcess&) = delete;
    CallerProcess& operator=(const CallerProcess&) = delete;

    bool Running() const;
    void RequestClose() const;

private:
#ifdef _WIN32
    void* m_handle{};
#else
    int m_fd{-1};
#endif
};

std::optional<int> Run(int argc, char** argv);

}
