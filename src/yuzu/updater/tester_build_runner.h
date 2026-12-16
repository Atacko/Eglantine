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

// Runs a tester build from fetching the source to installing it. Run() blocks and is meant for a
// worker thread; everything it reports comes out as signals, so a window and the console front end
// only have to listen.
class TesterBuildRunner : public QObject {
    Q_OBJECT

public:
    enum Result { Success, UpToDate, Failed, Canceled };
    // The coarse part of the run a window can name; StepStarted gives the detail.
    enum Stage { Preparing, Downloading, Fetching, Building, Installing };

    struct Options {
        QString source;
        // A commit of the source to build instead of its newest one (--commit).
        QString commit;
        // Rebuild even when the fetched commit is the one already built.
        bool force{};
        // The user agreed beforehand to install missing tools (--yes).
        bool yes{};
        // No window: elevate with sudo and use the terminal.
        bool console{};
    };

    explicit TesterBuildRunner(const Options& options, QObject* parent = nullptr);

    void Run();

    // Thread-safe: stops the running process tree and makes Run() return Canceled.
    void Cancel();

    // Thread-safe: the answer to ConsentNeeded; true installs or checks again.
    void Respond(bool accept);

    static int ExitCode(Result result);

    // "about 12 min left" for a step that has run `elapsed_seconds`; empty while it cannot be told.
    static QString RemainingText(int done, int total, qint64 elapsed_seconds);

    // Valid once Run() has returned.
    QString InstalledExePath() const;
    QString LogDirectory() const;
    QStringList LogTail(int lines) const;

signals:
    void SourceResolved(const QString& name);
    void StageChanged(int stage);
    // The commit being built; `subject` is empty when it is not known.
    void CommitResolved(const QString& sha, const QString& subject);
    void StepStarted(const QString& label);
    void LogLine(const QString& line);
    // `total` is 0 while there is nothing to measure.
    void Progress(int done, int total);
    // `accept_label` is empty when there is nothing to accept and the build must stop. A
    // non-empty `decline_label` offers a way on without it: the answer is Respond(false).
    void ConsentNeeded(const QStringList& items, const QString& text, const QString& command,
                       const QString& accept_label, const QString& decline_label);
    void Finished(int result, const QString& message);

private:
    struct Missing {
        // Windows: the recipe's "provides" names. Linux: package names, or tool names when the
        // distribution is unknown.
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
    // Windows: offers to add Visual Studio's Clang component when the installation lacks it.
    // Declining, too little disk space or a failed install keep cl.exe. False when canceled.
    bool OfferClangComponent();
#ifdef _WIN32
    // QProcess cannot start a program that needs administrator rights: this goes through
    // ShellExecuteEx "runas", which shows the UAC prompt. Its output is not captured.
    std::optional<int> RunElevatedWindows(const QString& program, const QStringList& args,
                                          const std::filesystem::path& cwd);
#endif
    bool DetectLinux(Missing& missing);
    bool Install(const Missing& missing, bool& manual);
    bool InstallWindows(const Missing& missing);
    // Windows without winget: downloads Microsoft's Build Tools installer, checks its signature and
    // runs it with the recipe's components.
    bool InstallWithVsBootstrapper(const QStringList& items);
    // Git on PATH or in its usual folder (this process's PATH misses a Git installed after it
    // started); empty when Git is not installed.
    std::filesystem::path FindInstalledGit() const;
    bool InstallLinux(const Missing& missing, bool& manual);
    bool Consent(const QStringList& items, const QString& text, const QString& command,
                 const QString& accept_label, const QString& decline_label = {});
    bool Fetch(std::string& sha);
    // Linux: builds with the system Qt when it can, so the build follows the desktop theme.
    void ChooseQt();
    bool Build();
    bool Finish(const std::string& sha);
    // Replaces the current install with a new build of its commit, unless that build is running.
    bool Reinstall(const std::string& sha);
    // Link the user folder, save the state and prune once `sha` is the current install.
    bool Activate(const std::string& sha, const QString& message);
    // Installs the CI build of the source's newest commit when there is one. Nothing is returned
    // when the build has to be compiled instead.
    std::optional<Result> TryInstallCiBuild();
    // Downloads and unpacks `release`'s asset into `staging`; failures are logged, not reported.
    bool FetchCiBuild(const Common::Net::Release& release, const std::string& sha,
                      const std::filesystem::path& staging);
    void LinkUserFolder(const std::filesystem::path& install);

    TesterBuild::BuildRequest MakeRequest() const;
    QProcessEnvironment BuildEnvironment() const;

    // The exit code, or nothing when the process could not start or the build was canceled.
    std::optional<int> RunStep(const TesterBuild::Step& step, const QProcessEnvironment& env,
                               QByteArray* captured = nullptr);
    static void KillTree(qint64 pid);
    // Fails with a message unless the step ran and exited with 0.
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
    // The release asset platform of the CI builds to download.
    std::string m_download_platform;
    TesterBuild::Layout m_layout;
    std::filesystem::path m_state_path;
    TesterBuild::State m_state;
    TesterBuild::Source m_source;
    // The commit to build instead of the source's newest; empty for the newest.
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
    // Visual Studio's clang-cl when its Clang component is installed; empty builds with cl.exe.
    std::filesystem::path m_clang_cl;
    // The Visual Studio installation in use and its cl.exe.
    std::filesystem::path m_vs_install;
    std::filesystem::path m_cl;
    // The compiler of the current build: clang-cl when the source builds with it, else cl.exe.
    std::filesystem::path m_compiler;
    // The Clang component offer is made once per run.
    bool m_clang_offered{};
    // A Visual Studio is installed, but older than the recipe's minimum.
    bool m_old_vs{};
    std::filesystem::path m_vulkan_sdk;
    std::filesystem::path m_portable_glslang;
    // Windows: MinGit from the recipe, when no Git is installed.
    std::filesystem::path m_portable_git;
    std::filesystem::path m_installed_exe;
    int m_last_percent{-1};
};
