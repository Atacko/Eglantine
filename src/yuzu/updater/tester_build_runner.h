// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <atomic>
#include <deque>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>
#include <QByteArray>
#include <QFile>
#include <QObject>
#include <QProcessEnvironment>
#include <QSemaphore>
#include <QString>
#include <QStringList>
#include "common/net/net.h"
#include "frontend_common/tester_build.h"

class TesterBuildRunner : public QObject {
    Q_OBJECT

public:
    enum Result { Success, UpToDate, Failed, Canceled };
    enum Stage { Preparing, Downloading, Fetching, Building, Installing };

    struct Options {
        QString source;
        QString commit;
        bool force{};
        bool yes{};
        bool console{};
    };

    explicit TesterBuildRunner(const Options& options, QObject* parent = nullptr);

    void Run();

    void Cancel();

    void Respond(bool accept);

    static int ExitCode(Result result);

    static QString RemainingText(int done, int total, qint64 elapsed_seconds);

    QString InstalledExePath() const;
    QString LogDirectory() const;
    QStringList LogTail(int lines) const;

signals:
    void SourceResolved(const QString& name);
    void StageChanged(int stage);
    void CommitResolved(const QString& sha, const QString& subject);
    void StepStarted(const QString& label);
    void LogLine(const QString& line);
    void Progress(int done, int total);
    void ConsentNeeded(const QStringList& items, const QString& text, const QString& command,
                       const QString& accept_label, const QString& decline_label);
    void Finished(int result, const QString& message);

private:
    struct Missing {
        std::vector<std::string> provides;
        std::vector<std::string> packages;

        bool Empty() const {
            return provides.empty() && packages.empty();
        }
    };

    Result Execute();
    bool Prepare();
    bool EnsureTools();
    bool EnsureTool(const TesterBuild::ToolDownload& tool);
    bool Download(const std::string& url_text, const std::string& sha256, u64 size,
                  const std::filesystem::path& archive);
    bool Extract(const std::filesystem::path& archive, const std::filesystem::path& staging);
    bool EnsureToolchain();
    bool Detect(Missing& missing);
    void DetectWindows();
    bool OfferClangComponent();
#ifdef _WIN32
    std::optional<int> RunElevatedWindows(const QString& program, const QStringList& args,
                                          const std::filesystem::path& cwd);
#endif
    bool DetectLinux(Missing& missing);
    bool Install(const Missing& missing, bool& manual);
    bool InstallWindows(const Missing& missing);
    bool InstallWithVsBootstrapper(const QStringList& items);
    std::filesystem::path FindInstalledGit() const;
    bool InstallLinux(const Missing& missing, bool& manual);
    bool Consent(const QStringList& items, const QString& text, const QString& command,
                 const QString& accept_label, const QString& decline_label = {});
    bool Fetch(std::string& sha);
    void ChooseQt();
    bool Build();
    bool Finish(const std::string& sha);
    bool Reinstall(const std::string& sha);
    bool Activate(const std::string& sha, const QString& message);
    std::optional<Result> TryInstallCiBuild();
    bool FetchCiBuild(const Common::Net::Release& release, const std::string& sha,
                      const std::filesystem::path& staging);
    void LinkUserFolder(const std::filesystem::path& install);

    TesterBuild::BuildRequest MakeRequest() const;
    QProcessEnvironment BuildEnvironment() const;

    std::optional<int> RunStep(const TesterBuild::Step& step, const QProcessEnvironment& env,
                               QByteArray* captured = nullptr);
    static void KillTree(qint64 pid);
    bool CheckStep(const TesterBuild::Step& step, const std::optional<int>& code);

    bool IsCanceled() const {
        return m_canceled;
    }
    bool Fail(const QString& message);
    void Log(const QString& line);
    void HandleLine(const QString& line, bool capturing);
    void PruneLogs() const;
    bool SaveState();

    Options m_options;
    std::atomic<bool> m_canceled{false};
    QSemaphore m_reply;
    std::atomic<bool> m_reply_accept{false};

    QString m_message;
    QFile m_log;
    std::deque<QString> m_tail;

    TesterBuild::Platform m_platform;
    std::string m_download_platform;
    TesterBuild::Layout m_layout;
    std::filesystem::path m_state_path;
    TesterBuild::State m_state;
    TesterBuild::Source m_source;
    std::string m_commit;
    std::filesystem::path m_system_qt;
    bool m_fresh_configure{};
    TesterBuild::Recipe m_recipe;
    TesterBuild::Toolchain m_tools;
    TesterBuild::PackageManager m_manager{TesterBuild::PackageManager::None};
    bool m_packages_verified{true};

    QProcessEnvironment m_base_env;
    QProcessEnvironment m_vs_env;
    bool m_have_vs_env{};
    std::filesystem::path m_clang_cl;
    std::filesystem::path m_vs_install;
    std::filesystem::path m_cl;
    std::filesystem::path m_compiler;
    bool m_clang_offered{};
    bool m_old_vs{};
    std::filesystem::path m_vulkan_sdk;
    std::filesystem::path m_portable_glslang;
    std::filesystem::path m_portable_git;
    std::filesystem::path m_installed_exe;
    int m_last_percent{-1};
};
