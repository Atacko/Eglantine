// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#include <algorithm>
#include <limits>
#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QSaveFile>
#include <QThread>
#include <QVersionNumber>
#include "common/fs/path_util.h"
#include "common/scm_rev.h"
#include "frontend_common/update_checker.h"
#include "qt_common/config/uisettings.h"
#include "download.h"
#include "tester_build_launcher.h"
#include "qt_common/util/compress.h"
#include "tester_build_runner.h"

#ifdef _WIN32
#include <windows.h>
#include <shellapi.h>
#include <softpub.h>
#include <tlhelp32.h>
#include <wincrypt.h>
#include <wintrust.h>
#else
#include <csignal>
#include <unistd.h>
#endif

namespace fs = std::filesystem;

namespace {

constexpr int MaxLogs = 5;
constexpr std::size_t MaxTail = 200;

QString Q(const std::string& text) {
    return QString::fromUtf8(text.data(), static_cast<qsizetype>(text.size()));
}

std::string Utf8(const QString& text) {
    return text.toStdString();
}

QString ToQ(const fs::path& path) {
    return Q(TesterBuild::PathToUtf8(path));
}

fs::path ToPath(const QString& text) {
    return TesterBuild::PathFromUtf8(Utf8(text));
}

// What to install by hand on Windows when the builder cannot install it.
QString ManualWindowsTools() {
    return TesterBuildRunner::tr(
        "- Visual Studio Build Tools: https://visualstudio.microsoft.com/downloads/ (under "
        "\"Tools for Visual Studio\"), with the \"Desktop development with C++\" workload and the "
        "\"C++ Clang tools for Windows\" component\n"
        "- Git: https://git-scm.com/download/win");
}

// A tool folder records the full digest of the archive it was unpacked from. The folder name holds
// only a prefix of it, so reuse also compares this file: a folder left by another recipe whose
// archive digest merely starts the same is downloaded again instead of trusted.
constexpr const char* ToolDigestFile = ".eglantine-sha256";

bool ToolDigestMatches(const fs::path& dir, const std::string& sha256) {
    QFile file{QString::fromStdWString((dir / ToolDigestFile).wstring())};
    if (!file.open(QIODevice::ReadOnly)) {
        return false;
    }
    return file.readAll().trimmed().toStdString() == sha256;
}

bool WriteToolDigest(const fs::path& dir, const std::string& sha256) {
    QFile file{QString::fromStdWString((dir / ToolDigestFile).wstring())};
    return file.open(QIODevice::WriteOnly | QIODevice::Truncate) &&
           file.write(QByteArray::fromStdString(sha256)) ==
               static_cast<qint64>(sha256.size());
}

// Process output is in the console's code page on Windows.
std::string OutputUtf8(const QByteArray& output) {
    return QString::fromLocal8Bit(output).toStdString();
}

#ifdef _WIN32
constexpr QChar PathSeparator = QLatin1Char(';');
#else
constexpr QChar PathSeparator = QLatin1Char(':');
#endif

std::string PathEnv(const QProcessEnvironment& env) {
    return Utf8(env.value(QStringLiteral("PATH")));
}

void PrependPath(QProcessEnvironment& env, const std::vector<fs::path>& dirs) {
    QStringList entries;
    for (const auto& dir : dirs) {
        if (!dir.empty()) {
            entries << QDir::toNativeSeparators(ToQ(dir));
        }
    }
    const auto old = env.value(QStringLiteral("PATH"));
    if (!old.isEmpty()) {
        entries << old;
    }
    env.insert(QStringLiteral("PATH"), entries.join(PathSeparator));
}

bool SameFile(const fs::path& a, const fs::path& b) {
    std::error_code ec;
    return fs::equivalent(a, b, ec) && !ec;
}

} // namespace

TesterBuildRunner::TesterBuildRunner(const Options& options, QObject* parent)
    : QObject(parent), m_options(options), m_platform(TesterBuild::CurrentPlatform()),
      m_download_platform(
          UpdateChecker::DownloadPlatform(UISettings::values.update_variant.GetValue())),
      m_base_env(QProcessEnvironment::systemEnvironment()) {
    // A missing login must fail the clone, not wait for a prompt nobody can see.
    m_base_env.insert(QStringLiteral("GIT_TERMINAL_PROMPT"), QStringLiteral("0"));
}

int TesterBuildRunner::ExitCode(Result result) {
    switch (result) {
    case Success:
    case UpToDate:
        return 0;
    case Canceled:
        return 2;
    case Failed:
        break;
    }
    return 1;
}

QString TesterBuildRunner::RemainingText(int done, int total, qint64 elapsed_seconds) {
    if (done < 0 || total <= 0 || elapsed_seconds < 0) {
        return {};
    }
    const auto seconds = TesterBuild::EstimateRemaining(
        static_cast<u32>(done), static_cast<u32>(total), static_cast<u64>(elapsed_seconds));
    if (!seconds) {
        return {};
    }
    if (*seconds < 60) {
        return tr("less than a minute left");
    }
    const auto minutes = (*seconds + 59) / 60;
    if (minutes < 60) {
        return tr("about %1 min left").arg(minutes);
    }
    return tr("about %1 h %2 min left").arg(minutes / 60).arg(minutes % 60);
}

QString TesterBuildRunner::InstalledExePath() const {
    return ToQ(m_installed_exe);
}

QString TesterBuildRunner::LogDirectory() const {
    return ToQ(m_layout.logs);
}

QStringList TesterBuildRunner::LogTail(int lines) const {
    QStringList tail;
    const auto count = static_cast<std::size_t>(std::max(lines, 0));
    for (auto it = m_tail.size() > count ? m_tail.end() - static_cast<std::ptrdiff_t>(count)
                                         : m_tail.begin();
         it != m_tail.end(); ++it) {
        tail << *it;
    }
    return tail;
}

void TesterBuildRunner::Cancel() {
    m_canceled = true;
    m_reply.release();
}

void TesterBuildRunner::Respond(bool accept) {
    m_reply_accept = accept;
    m_reply.release();
}

void TesterBuildRunner::Run() {
    const auto result = Execute();
    if (m_message.isEmpty()) {
        m_message = result == Canceled ? tr("Canceled.") : tr("Done.");
    }
    Log(m_message);
    m_log.close();
    emit Finished(result, m_message);
}

bool TesterBuildRunner::Fail(const QString& message) {
    if (m_message.isEmpty()) {
        m_message = message;
    }
    return false;
}

void TesterBuildRunner::Log(const QString& line) {
    if (m_log.isOpen()) {
        m_log.write(line.toUtf8() + '\n');
        m_log.flush();
    }
    m_tail.push_back(line);
    if (m_tail.size() > MaxTail) {
        m_tail.pop_front();
    }
    emit LogLine(line);
}

void TesterBuildRunner::HandleLine(const QString& line, bool capturing) {
    if (line.isEmpty()) {
        return;
    }
    if (!capturing) {
        Log(line);
    }
    if (const auto progress = TesterBuild::ParseNinjaProgress(Utf8(line))) {
        emit Progress(static_cast<int>(progress->first), static_cast<int>(progress->second));
    }
}

bool TesterBuildRunner::CheckStep(const TesterBuild::Step& step, const std::optional<int>& code) {
    if (IsCanceled()) {
        return false;
    }
    if (!code) {
        return Fail(tr("Could not start %1.").arg(ToQ(step.program.filename())));
    }
    if (*code != 0) {
        return Fail(tr("%1 failed with exit code %2. The end of the log is below.")
                        .arg(Q(step.label), QString::number(*code)));
    }
    return true;
}

void TesterBuildRunner::KillTree(qint64 pid) {
#ifdef _WIN32
    // cmake's ninja and the compilers survive killing the direct child.
    QProcess killer;
    killer.setProgram(QStringLiteral("taskkill"));
    killer.setArguments({QStringLiteral("/T"), QStringLiteral("/F"), QStringLiteral("/PID"),
                         QString::number(pid)});
    killer.setStandardOutputFile(QProcess::nullDevice());
    killer.setStandardErrorFile(QProcess::nullDevice());
    killer.start();
    killer.waitForFinished(15000);
#else
    ::kill(-static_cast<pid_t>(pid), SIGTERM);
    QThread::msleep(300);
    ::kill(-static_cast<pid_t>(pid), SIGKILL);
#endif
}

std::optional<int> TesterBuildRunner::RunStep(const TesterBuild::Step& step,
                                              const QProcessEnvironment& env,
                                              QByteArray* captured) {
    QString program = ToQ(step.program);
    QStringList args;
    for (const auto& arg : step.args) {
        args << Q(arg);
    }
#ifndef _WIN32
    if (step.elevated) {
        const auto resolved = TesterBuild::FindProgram(Utf8(program), PathEnv(env));
        const auto elevator = TesterBuild::FindProgram(m_options.console ? "sudo" : "pkexec",
                                                       PathEnv(env));
        args.prepend(resolved.empty() ? program : ToQ(resolved));
        program = elevator.empty() ? QString::fromLatin1(m_options.console ? "sudo" : "pkexec")
                                   : ToQ(elevator);
    }
#endif
    Log(QStringLiteral("$ ") + program + QLatin1Char(' ') + args.join(QLatin1Char(' ')));
#ifdef _WIN32
    if (step.elevated) {
        return RunElevatedWindows(program, args, step.cwd);
    }
#endif

    QProcess process;
    process.setProcessEnvironment(env);
    if (!step.cwd.empty()) {
        process.setWorkingDirectory(ToQ(step.cwd));
    }
    process.setProgram(program);
#ifdef _WIN32
    // A command line meant for cmd.exe has its own quotes, which Qt would escape.
    if (QFileInfo{program}.fileName().compare(QStringLiteral("cmd.exe"), Qt::CaseInsensitive) ==
        0) {
        process.setNativeArguments(args.join(QLatin1Char(' ')));
    } else {
        process.setArguments(args);
    }
#else
    process.setArguments(args);
    // Its own process group, so that canceling reaches everything it started.
    process.setChildProcessModifier([] { ::setsid(); });
    if (step.elevated && m_options.console) {
        process.setInputChannelMode(QProcess::ForwardedInputChannel);
    }
#endif

    process.start();
    if (!process.waitForStarted(30000)) {
        Log(tr("Could not start: %1").arg(process.errorString()));
        return std::nullopt;
    }
    const qint64 pid = process.processId();

    QByteArray out_pending;
    QByteArray err_pending;
    const auto split = [this](QByteArray& pending, const QByteArray& data, bool quiet) {
        pending.append(data);
        for (;;) {
            const auto end = pending.indexOf('\n');
            const auto cr = pending.indexOf('\r');
            const auto cut = end < 0 ? cr : (cr < 0 ? end : std::min(end, cr));
            if (cut < 0) {
                break;
            }
            HandleLine(QString::fromLocal8Bit(pending.left(cut)), quiet);
            pending.remove(0, cut + 1);
        }
    };
    const auto drain = [&] {
        const auto out = process.readAllStandardOutput();
        if (captured) {
            captured->append(out);
        }
        split(out_pending, out, captured != nullptr);
        split(err_pending, process.readAllStandardError(), false);
    };

    while (process.state() != QProcess::NotRunning) {
        if (!process.waitForReadyRead(100)) {
            process.waitForFinished(20);
        }
        drain();
        if (IsCanceled()) {
            KillTree(pid);
            process.kill();
            process.waitForFinished(10000);
            return std::nullopt;
        }
    }
    drain();
    split(out_pending, "\n", captured != nullptr);
    split(err_pending, "\n", false);

    const int code = process.exitStatus() == QProcess::NormalExit ? process.exitCode() : 1;
    if (code != 0) {
        Log(tr("Exited with code %1").arg(code));
    }
    return code;
}

bool TesterBuildRunner::SaveState() {
    std::error_code ec;
    if (!TesterBuild::SaveState(m_state_path, m_state, ec)) {
        return Fail(tr("Could not save %1: %2")
                        .arg(ToQ(m_state_path), QString::fromStdString(ec.message())));
    }
    return true;
}

void TesterBuildRunner::PruneLogs() const {
    const QDir dir{ToQ(m_layout.logs)};
    const auto names = dir.entryList({QStringLiteral("build-*.log")}, QDir::Files,
                                     QDir::Name | QDir::Reversed);
    for (int i = MaxLogs; i < names.size(); ++i) {
        QFile::remove(dir.filePath(names[i]));
    }
}

bool TesterBuildRunner::Prepare() {
    const auto root = TesterLauncher::Root();
    if (root.empty()) {
        return Fail(tr("Could not find a folder to build in. Set EGLANTINE_TESTER_ROOT."));
    }
    m_layout = TesterBuild::MakeLayout(root);
    std::error_code ec;
    fs::create_directories(m_layout.tools, ec);
    if (!ec) {
        fs::create_directories(m_layout.logs, ec);
    }
    if (ec) {
        return Fail(tr("Could not create %1: %2")
                        .arg(ToQ(root), QString::fromStdString(ec.message())));
    }

    m_log.setFileName(ToQ(m_layout.logs) + QStringLiteral("/build-") +
                      QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-HHmmss")) +
                      QStringLiteral(".log"));
    if (!m_log.open(QIODevice::WriteOnly | QIODevice::Append)) {
        return Fail(tr("Could not create the log file %1.").arg(m_log.fileName()));
    }
    PruneLogs();
    Log(tr("Experimental build in %1").arg(ToQ(root)));

    m_state_path = TesterBuild::StatePath(
        Common::FS::GetEdenPath(Common::FS::EdenPath::ConfigDir));
    m_state = TesterBuild::LoadState(m_state_path);
    if (!m_options.source.isEmpty()) {
        const auto source =
            TesterBuild::ParseSource(Utf8(m_options.source), Common::g_build_auto_update_repo);
        if (!source) {
            return Fail(tr("\"%1\" is not a branch name or pull request.").arg(m_options.source));
        }
        m_state.source = source;
    }
    if (!m_state.source) {
        return Fail(tr("No branch or pull request is set. Pass --source <branch or PR number>."));
    }
    m_source = *m_state.source;
    if (!m_options.commit.isEmpty()) {
        const auto commit = TesterBuild::ParseRevParse(Utf8(m_options.commit));
        if (!commit) {
            return Fail(tr("\"%1\" is not a full commit hash.").arg(m_options.commit));
        }
        m_commit = *commit;
    }
    emit SourceResolved(Q(m_source.DisplayName()));

    // Where "Release" in the settings leads back to, unless this is itself a tester build.
    const auto image = qEnvironmentVariable("APPIMAGE");
    const auto self = ToPath(image.isEmpty() ? QCoreApplication::applicationFilePath() : image);
    if (!TesterBuild::IsTesterInstall(self, root)) {
        m_state.release_exe = Utf8(ToQ(self));
    }
    if (!SaveState()) {
        return false;
    }

    const auto recipe =
        TesterBuild::ParseRecipe(TesterBuild::EmbeddedRecipe(), m_platform);
    if (!recipe) {
        return Fail(tr("The build recipe is not valid."));
    }
    m_recipe = *recipe;
    return true;
}

bool TesterBuildRunner::EnsureTools() {
    const auto path = PathEnv(m_base_env);
    // macOS ships neither CMake nor Ninja. Prefer the user's tools when present, and only download
    // the recipe's Darwin builds when they are not.
    if (m_platform == TesterBuild::Platform::MacOS) {
        m_tools.cmake = TesterBuild::FindProgram("cmake", path);
        m_tools.ninja = TesterBuild::FindProgram("ninja", path);
    }
    for (const auto& tool : m_recipe.tools) {
        if (!tool.when_missing.empty() &&
            !(tool.when_missing == "git" ? FindInstalledGit()
                                         : TesterBuild::FindProgram(tool.when_missing, path))
                 .empty()) {
            continue;
        }
        if (m_platform == TesterBuild::Platform::MacOS &&
            ((tool.name == "cmake" && !m_tools.cmake.empty()) ||
             (tool.name == "ninja" && !m_tools.ninja.empty()))) {
            continue;
        }
        if (!EnsureTool(tool)) {
            return false;
        }
    }
    if (m_tools.cmake.empty()) {
        m_tools.cmake = TesterBuild::FindProgram("cmake", path);
    }
    if (m_tools.ninja.empty()) {
        m_tools.ninja = TesterBuild::FindProgram("ninja", path);
    }
    if (m_tools.cmake.empty() || m_tools.ninja.empty()) {
        return Fail(tr("The recipe does not provide CMake and Ninja."));
    }
    // A checkout's recipe can pin another portable Git than the one found before the checkout;
    // an installed Git still comes first.
    if (!m_portable_git.empty() && FindInstalledGit().empty()) {
        m_tools.git = m_portable_git;
    }
    Log(tr("Platform %1 (%2): cmake %3, ninja %4")
            .arg(Q(TesterBuild::PlatformName(m_platform)),
                 Q(TesterBuild::ToolArtifactKey(m_platform)), ToQ(m_tools.cmake),
                 ToQ(m_tools.ninja)));
    return true;
}

bool TesterBuildRunner::EnsureTool(const TesterBuild::ToolDownload& tool) {
    // The platform is part of the folder so a tool downloaded for another platform (an ELF from
    // the old macOS fallback, for example) is never reused, and so is the archive's digest, so a
    // tool left by another recipe with the same name and version but a different archive is not.
    const auto dir = m_layout.tools / (tool.name + "-" + tool.version + "-" +
                                       TesterBuild::ToolArtifactKey(m_platform) + "-" +
                                       tool.sha256.substr(0, 12));
    const auto bin = dir / TesterBuild::PathFromUtf8(tool.bin);
    const auto exe_name = m_platform == TesterBuild::Platform::Windows ? tool.name + ".exe"
                                                                         : tool.name;
    const auto remember = [&](const fs::path& bin_dir) {
        if (tool.name == "cmake") {
            m_tools.cmake = bin_dir / exe_name;
        } else if (tool.name == "ninja") {
            m_tools.ninja = bin_dir / exe_name;
        } else if (tool.name == "git") {
            m_portable_git = bin_dir / exe_name;
        } else if (tool.name == "glslang") {
            // The build looks for glslangValidator, which the glslang releases no longer ship
            // under that name.
            const auto validator = bin_dir / (m_platform == TesterBuild::Platform::Windows
                                                  ? "glslangValidator.exe"
                                                  : "glslangValidator");
            std::error_code copy_ec;
            if (!fs::exists(validator, copy_ec)) {
                fs::copy_file(bin_dir / exe_name, validator, copy_ec);
            }
            if (fs::is_regular_file(validator, copy_ec)) {
                m_portable_glslang = validator;
            }
        }
    };
    std::error_code ec;
    if (fs::is_regular_file(bin / exe_name, ec) && ToolDigestMatches(dir, tool.sha256)) {
        remember(bin);
        return true;
    }

    emit StepStarted(tr("Downloading %1 %2").arg(Q(tool.name), Q(tool.version)));
    emit Progress(0, 0);
    const auto filename = tool.url.substr(tool.url.rfind('/') + 1);
    const auto archive = m_layout.tools / TesterBuild::PathFromUtf8(filename);
    const auto staging = fs::path{dir}.concat(".tmp");
    const auto cleanup = [&] {
        std::error_code ignored;
        fs::remove(archive, ignored);
        fs::remove_all(staging, ignored);
    };
    cleanup();
    if (!Download(tool.url, tool.sha256, 0, archive)) {
        cleanup();
        return false;
    }

    emit StepStarted(tr("Unpacking %1 %2").arg(Q(tool.name), Q(tool.version)));
    emit Progress(0, 0);
    fs::create_directories(staging, ec);
    if (ec || !Extract(archive, staging) ||
        !fs::is_regular_file(staging / TesterBuild::PathFromUtf8(tool.bin) / exe_name, ec) ||
        !WriteToolDigest(staging, tool.sha256)) {
        cleanup();
        return Fail(tr("Could not unpack %1.").arg(Q(filename)));
    }
#ifndef _WIN32
    const auto staged_exe = ToQ(staging / TesterBuild::PathFromUtf8(tool.bin) / exe_name);
    QFile::setPermissions(staged_exe, QFile::permissions(staged_exe) | QFile::ExeOwner |
                                          QFile::ExeGroup | QFile::ExeOther);
#endif
    fs::remove_all(dir, ec);
    fs::rename(staging, dir, ec);
    if (ec) {
        cleanup();
        return Fail(tr("Could not install %1: %2")
                        .arg(Q(tool.name), QString::fromStdString(ec.message())));
    }
    fs::remove(archive, ec);
    remember(bin);
    return true;
}

bool TesterBuildRunner::Download(const std::string& url_text, const std::string& sha256, u64 size,
                                 const fs::path& archive) {
    const auto url = Q(url_text);
    const auto host_end = url.indexOf(QLatin1Char('/'), url.indexOf(QStringLiteral("://")) + 3);
    if (host_end < 0) {
        return Fail(tr("The download address %1 is not valid.").arg(url));
    }
    Log(tr("Downloading %1").arg(url));

    QSaveFile file{ToQ(archive)};
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        return Fail(tr("Could not write %1.").arg(ToQ(archive)));
    }

    UpdateDownload::Callbacks callbacks;
    callbacks.progress = [this](u64 processed, u64 total) {
        if (total != 0) {
            const auto percent = static_cast<int>(processed * 100 / total);
            if (percent != m_last_percent) {
                m_last_percent = percent;
                emit Progress(percent, 100);
            }
        }
        return !IsCanceled();
    };
    callbacks.retry = [this](int attempt, int attempts) {
        Log(tr("Download interrupted, trying again (%1 of %2)").arg(attempt).arg(attempts));
        for (int i = 0; i < 20 * (attempt - 1) && !IsCanceled(); ++i) {
            QThread::msleep(100);
        }
        return !IsCanceled();
    };

    m_last_percent = -1;
    const auto outcome = UpdateDownload::Download(
        {Utf8(url.left(host_end)), Utf8(url.mid(host_end)), sha256, size}, file, callbacks);
    switch (outcome.status) {
    case UpdateDownload::Status::Ok:
        break;
    case UpdateDownload::Status::Canceled:
        file.cancelWriting();
        return false;
    case UpdateDownload::Status::WriteFailed:
        file.cancelWriting();
        return Fail(tr("Could not write %1.").arg(ToQ(archive)));
    case UpdateDownload::Status::Network:
        file.cancelWriting();
        Log(tr("Download error: %1").arg(Q(outcome.error)));
        return Fail(tr("Could not download %1. Check your internet connection and try again.")
                        .arg(url));
    case UpdateDownload::Status::HttpError:
        file.cancelWriting();
        return Fail(tr("Could not download %1 (error %2).").arg(url).arg(outcome.http_status));
    case UpdateDownload::Status::BadChecksum:
        file.cancelWriting();
        return Fail(tr("The download of %1 does not match the expected SHA-256, so it was "
                       "discarded.")
                        .arg(url));
    }
    if (!file.commit()) {
        return Fail(tr("Could not write %1.").arg(ToQ(archive)));
    }
    if (!sha256.empty()) {
        Log(tr("Verified SHA-256 %1").arg(Q(sha256)));
    }
    return true;
}

bool TesterBuildRunner::Extract(const fs::path& archive, const fs::path& staging) {
    const auto name = TesterBuild::PathToUtf8(archive.filename());
    if (name.ends_with(".zip")) {
        const auto files = QtCommon::Compress::extractDir(
            ToQ(archive), ToQ(staging), [this](std::size_t total, std::size_t done) {
                if (total != 0) {
                    emit Progress(static_cast<int>(done * 100 / total), 100);
                }
                return !IsCanceled();
            });
        return !files.isEmpty();
    }
    if (name.ends_with(".tar.gz")) {
        const TesterBuild::Step step{"untar",
                                     "Unpacking",
                                     TesterBuild::FindProgram("tar", PathEnv(m_base_env)),
                                     {"-xzf", TesterBuild::PathToUtf8(archive), "-C",
                                      TesterBuild::PathToUtf8(staging)},
                                     {},
                                     false,
                                     false};
        return RunStep(step, m_base_env) == 0;
    }
    return false;
}

bool TesterBuildRunner::EnsureToolchain() {
    bool installed = false;
    for (;;) {
        Missing missing;
        if (!Detect(missing)) {
            return false;
        }
        if (missing.Empty()) {
            return m_platform != TesterBuild::Platform::Windows || OfferClangComponent();
        }
        if (installed) {
            QStringList names;
            for (const auto& name : missing.provides) {
                names << Q(name);
            }
            for (const auto& name : missing.packages) {
                names << Q(name);
            }
            if (m_platform == TesterBuild::Platform::Windows) {
                Log(tr("What to install by hand:\n%1").arg(ManualWindowsTools()));
            }
            return Fail(tr("Still missing after installing: %1. Install them yourself and run "
                           "the experimental build again.")
                            .arg(names.join(QStringLiteral(", "))));
        }
        bool manual = false;
        if (!Install(missing, manual)) {
            return false;
        }
        installed = !manual;
    }
}

bool TesterBuildRunner::Detect(Missing& missing) {
    emit StepStarted(tr("Looking for build tools"));
    emit Progress(0, 0);

    const auto path = PathEnv(m_base_env);
    m_tools.git = FindInstalledGit();
    if (m_tools.git.empty()) {
        m_tools.git = m_portable_git;
    }
    m_tools.glslang = m_portable_glslang.empty()
                          ? TesterBuild::FindProgram("glslangValidator", path)
                          : m_portable_glslang;
    m_vulkan_sdk.clear();
    if (m_platform == TesterBuild::Platform::Windows) {
        if (m_tools.glslang.empty()) {
            std::vector<QString> sdks;
            if (const auto sdk = qEnvironmentVariable("VULKAN_SDK"); !sdk.isEmpty()) {
                sdks.push_back(sdk);
            }
            QDir root{QStringLiteral("C:/VulkanSDK")};
            auto versions = root.entryList(QDir::Dirs | QDir::NoDotAndDotDot);
            std::ranges::sort(versions, [](const QString& a, const QString& b) {
                return QVersionNumber::fromString(a) > QVersionNumber::fromString(b);
            });
            for (const auto& version : versions) {
                sdks.push_back(root.filePath(version));
            }
            for (const auto& sdk : sdks) {
                m_tools.glslang = TesterBuild::FindProgram(
                    "glslangValidator", Utf8(QDir::toNativeSeparators(sdk + QStringLiteral("/Bin"))));
                if (!m_tools.glslang.empty()) {
                    m_vulkan_sdk = ToPath(sdk);
                    break;
                }
            }
        }
        DetectWindows();
        missing.provides = TesterBuild::MissingProvides(m_tools);
        return !IsCanceled();
    }
    return DetectLinux(missing);
}

void TesterBuildRunner::DetectWindows() {
    m_have_vs_env = false;
    m_old_vs = false;
    m_clang_cl.clear();
    m_vs_install.clear();
    m_cl.clear();
    m_tools.compiler = false;
    if (!fs::exists(TesterBuild::VsWherePath())) {
        return;
    }
    // The prebuilt static Qt only links with a toolset at least as new as the one that built it.
    std::string min_version;
    for (const auto& package : m_recipe.winget) {
        if (package.provides == "msvc") {
            min_version = package.min_version;
        }
    }
    QByteArray output;
    auto code = RunStep(TesterBuild::VsWhereStep(min_version), m_base_env, &output);
    if (!code || *code != 0) {
        return;
    }
    const auto install = TesterBuild::ParseVsWhere(OutputUtf8(output));
    if (install.empty()) {
        if (!min_version.empty()) {
            output.clear();
            const auto any = RunStep(TesterBuild::VsWhereStep(), m_base_env, &output);
            m_old_vs = any == 0 && !TesterBuild::ParseVsWhere(OutputUtf8(output)).empty();
            if (m_old_vs) {
                Log(tr("The installed Visual Studio is older than version %1.")
                        .arg(Q(min_version)));
            }
        }
        return;
    }
    output.clear();
    code = RunStep(TesterBuild::VcVarsStep(install), m_base_env, &output);
    if (!code || *code != 0) {
        return;
    }
    QProcessEnvironment env;
    for (const auto& [name, value] : TesterBuild::ParseEnvironment(OutputUtf8(output))) {
        env.insert(Q(name), Q(value));
    }
    if (auto cl = TesterBuild::FindProgram("cl", PathEnv(env)); !cl.empty()) {
        m_vs_env = env;
        m_have_vs_env = true;
        m_tools.compiler = true;
        m_vs_install = install;
        m_cl = std::move(cl);
        // Release builds use Visual Studio's clang-cl; without its Clang component, fall back to
        // cl.exe (Build Tools installed before the recipe asked for the component).
        std::error_code ec;
        if (const auto clang_cl = TesterBuild::VsClangClPath(install); fs::exists(clang_cl, ec)) {
            m_clang_cl = clang_cl;
            Log(tr("Compiler: clang-cl from Visual Studio (%1).")
                    .arg(QDir::toNativeSeparators(ToQ(clang_cl))));
        } else {
            Log(tr("Compiler: cl.exe (%1). Visual Studio's \"C++ Clang tools for Windows\" "
                   "component is not installed.")
                    .arg(QDir::toNativeSeparators(ToQ(m_cl))));
        }
    }
}

bool TesterBuildRunner::OfferClangComponent() {
    if (!m_clang_cl.empty() || m_vs_install.empty() || m_clang_offered) {
        return !IsCanceled();
    }
    m_clang_offered = true;

    // The installer puts the component next to the installation and caches its download on the
    // system drive.
    std::error_code ec;
    std::uintmax_t free_bytes = std::numeric_limits<std::uintmax_t>::max();
    const auto system_drive =
        qEnvironmentVariable("SystemDrive", QStringLiteral("C:")) + QStringLiteral("\\");
    for (const auto& path : {m_vs_install, ToPath(system_drive)}) {
        if (const auto space = fs::space(path, ec); !ec) {
            free_bytes = (std::min)(free_bytes, space.available);
        }
    }
    constexpr double GiB = 1024.0 * 1024.0 * 1024.0;
    if (free_bytes < TesterBuild::VsClangMinFreeBytes) {
        Log(tr("Only %1 GB of disk space is free, and adding Visual Studio's Clang tools needs "
               "about %2 GB, so they are not offered; building with cl.exe.")
                .arg(static_cast<double>(free_bytes) / GiB, 0, 'f', 1)
                .arg(static_cast<double>(TesterBuild::VsClangMinFreeBytes) / GiB, 0, 'f', 0));
        return !IsCanceled();
    }

    const QStringList items{tr("C++ Clang tools for Windows - %1")
                                .arg(Q(std::string{TesterBuild::VsClangComponent}))};
    const bool accepted = Consent(
        items,
        tr("Release builds are compiled with clang-cl. Your Visual Studio Build Tools do not "
           "have its Clang component, so this build would use cl.exe, which can stop on errors "
           "that release builds do not have. The Visual Studio Installer can add the component "
           "to your installation; nothing else is changed or removed. This can download a few "
           "GB and needs administrator approval: Windows will ask for it."),
        {}, tr("Add Clang Tools"), tr("Build with cl.exe"));
    if (IsCanceled()) {
        return false;
    }
    if (!accepted) {
        Log(tr("Building with cl.exe."));
        return true;
    }

    const auto step = TesterBuild::VsAddComponentStep(m_vs_install, TesterBuild::VsClangComponent);
    emit StepStarted(Q(step.label));
    emit Progress(0, 0);
    const auto code = RunStep(step, m_base_env);
    if (IsCanceled()) {
        return false;
    }
    // 3010: installed, and Windows wants a restart, which building does not need.
    if (code && *code != 0 && *code != 3010) {
        Log(tr("The Visual Studio Installer exited with code %1.").arg(*code));
    }
    DetectWindows();
    if (m_clang_cl.empty()) {
        Log(tr("Visual Studio's Clang tools are still missing; building with cl.exe."));
    }
    return !IsCanceled();
}

#ifdef _WIN32
std::optional<int> TesterBuildRunner::RunElevatedWindows(const QString& program,
                                                         const QStringList& args,
                                                         const fs::path& cwd) {
    QStringList quoted;
    for (const auto& arg : args) {
        quoted << (arg.isEmpty() || arg.contains(QLatin1Char(' '))
                       ? QLatin1Char('"') + arg + QLatin1Char('"')
                       : arg);
    }
    const auto file = QDir::toNativeSeparators(program).toStdWString();
    const auto parameters = quoted.join(QLatin1Char(' ')).toStdWString();
    const auto directory = cwd.wstring();

    SHELLEXECUTEINFOW info{};
    info.cbSize = sizeof(info);
    info.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC;
    info.lpVerb = L"runas";
    info.lpFile = file.c_str();
    info.lpParameters = parameters.c_str();
    info.lpDirectory = directory.empty() ? nullptr : directory.c_str();
    info.nShow = SW_SHOWNORMAL;
    if (!ShellExecuteExW(&info) || info.hProcess == nullptr) {
        const auto error = GetLastError();
        Log(error == ERROR_CANCELLED ? tr("Administrator approval was declined.")
                                     : tr("Could not start: Windows error %1").arg(error));
        return std::nullopt;
    }
    // An elevated process cannot be stopped from here; canceling only stops waiting for it.
    while (WaitForSingleObject(info.hProcess, 250) == WAIT_TIMEOUT) {
        if (IsCanceled()) {
            CloseHandle(info.hProcess);
            return std::nullopt;
        }
    }
    DWORD code = 1;
    GetExitCodeProcess(info.hProcess, &code);
    CloseHandle(info.hProcess);
    return static_cast<int>(code);
}
#endif

bool TesterBuildRunner::DetectLinux(Missing& missing) {
    const auto path = PathEnv(m_base_env);
    m_tools.compiler = !TesterBuild::FindProgram("g++", path).empty() ||
                       !TesterBuild::FindProgram("c++", path).empty();

    QFile release{QStringLiteral("/etc/os-release")};
    if (release.open(QIODevice::ReadOnly)) {
        m_manager = TesterBuild::ParseOsRelease(OutputUtf8(release.readAll()));
    }
    const auto list = m_recipe.linux_packages.find(m_manager);
    if (m_manager != TesterBuild::PackageManager::None && list != m_recipe.linux_packages.end() &&
        !list->second.packages.empty()) {
        m_packages_verified = list->second.verified;
        const auto step = TesterBuild::InstalledQueryStep(m_manager, list->second.packages);
        QByteArray output;
        const auto code = RunStep(step, m_base_env, &output);
        if (IsCanceled()) {
            return false;
        }
        if (!code) {
            Log(tr("The installed packages could not be checked."));
            return true;
        }
        missing.packages =
            TesterBuild::ParseMissing(m_manager, OutputUtf8(output), list->second.packages);
        return true;
    }
    if (!m_tools.compiler) {
        missing.provides.emplace_back("g++");
    }
    if (m_tools.git.empty()) {
        missing.provides.emplace_back("git");
    }
    if (m_tools.glslang.empty()) {
        missing.provides.emplace_back("glslangValidator");
    }
    return true;
}

bool TesterBuildRunner::Consent(const QStringList& items, const QString& text,
                                const QString& command, const QString& accept_label,
                                const QString& decline_label) {
    m_reply.tryAcquire(m_reply.available());
    emit ConsentNeeded(items, text, command, accept_label, decline_label);
    m_reply.acquire();
    return !IsCanceled() && m_reply_accept;
}

bool TesterBuildRunner::Install(const Missing& missing, bool& manual) {
    if (m_platform == TesterBuild::Platform::Windows) {
        return InstallWindows(missing);
    }
    if (m_platform == TesterBuild::Platform::MacOS) {
        // macOS has no package manager this build can drive; the Xcode command line tools and
        // Homebrew are the user's choice.
        manual = true;
        QStringList items;
        for (const auto& name : missing.provides) {
            items << Q(name);
        }
        Consent(items,
                tr("These tools are needed to build Eglantine and were not found. Install the "
                   "Xcode command line tools and, for CMake, Ninja or glslang, Homebrew, then "
                   "press Check again."),
                {}, {});
        return Fail(tr("Missing tools: %1").arg(items.join(QStringLiteral(", "))));
    }
    return InstallLinux(missing, manual);
}

bool TesterBuildRunner::InstallWindows(const Missing& missing) {
    QStringList items;
    for (const auto& name : missing.provides) {
        const auto package = std::ranges::find(m_recipe.winget, name,
                                               &TesterBuild::WingetPackage::provides);
        QString label = name == "msvc" && m_old_vs
                            ? tr("Visual Studio Build Tools (C++ compiler): the installed Visual "
                                 "Studio is too old, a newer one is required")
                        : name == "msvc"   ? tr("Visual Studio Build Tools (C++ compiler)")
                        : name == "git"  ? tr("Git")
                        : name == "glslang" ? tr("Vulkan SDK (shader compiler)")
                                            : Q(name);
        if (package != m_recipe.winget.end()) {
            label += QStringLiteral(" - ") + Q(package->id);
        }
        items << label;
    }

    const auto winget = TesterBuild::FindProgram("winget", PathEnv(m_base_env));
    if (winget.empty()) {
        // Everything but the compiler comes as a portable download, so only Build Tools can be
        // missing here in practice.
        const bool only_msvc = std::ranges::all_of(
            missing.provides, [](const std::string& name) { return name == "msvc"; });
        if (only_msvc && !m_recipe.vs_bootstrapper.empty()) {
            return InstallWithVsBootstrapper(items);
        }
        Consent(items,
                tr("These tools are needed to build Eglantine, and winget, which would install "
                   "them, was not found. Install them yourself, then run the experimental build "
                   "again:\n") +
                    ManualWindowsTools(),
                {}, {});
        Log(tr("Install these yourself, then run the experimental build again:\n%1")
                .arg(ManualWindowsTools()));
        return Fail(tr("Missing tools: %1").arg(items.join(QStringLiteral(", "))));
    }

    const auto accepted =
        Consent(items,
                tr("These tools are needed to build Eglantine and are not installed. They will be "
                   "installed with winget. This can download several GB and needs administrator "
                   "approval: Windows will ask for it. Nothing is installed until you accept."),
                {}, tr("Install"));
    if (!accepted) {
        if (IsCanceled()) {
            return false;
        }
        return Fail(m_options.console && !m_options.yes
                        ? tr("Nothing was installed. Run again with --yes to install the tools "
                             "listed above.")
                        : tr("The tools were not installed, so the build cannot continue."));
    }

    for (auto step : TesterBuild::WingetSteps(m_recipe, missing.provides)) {
        step.program = winget;
        emit StepStarted(Q(step.label));
        emit Progress(0, 0);
        const auto code = RunStep(step, m_base_env);
        if (IsCanceled()) {
            return false;
        }
        if (!code) {
            return Fail(tr("Could not start winget."));
        }
        // Whether it worked is decided by looking for the tools again.
        if (*code != 0) {
            Log(tr("winget exited with code %1; checking what was installed.").arg(*code));
        }
    }
    return true;
}

fs::path TesterBuildRunner::FindInstalledGit() const {
    auto git = TesterBuild::FindProgram("git", PathEnv(m_base_env));
    if (m_platform == TesterBuild::Platform::Windows) {
        for (const auto* variable : {"ProgramFiles", "ProgramW6432"}) {
            const auto base = qEnvironmentVariable(variable);
            if (git.empty() && !base.isEmpty()) {
                git = TesterBuild::FindProgram(
                    "git", Utf8(QDir::toNativeSeparators(base + QStringLiteral("/Git/cmd"))));
            }
        }
    }
    return git;
}

namespace {

#ifdef _WIN32
// Opens `file` so that nothing can write, rename or delete it while the handle is open. Holding it
// from the signature check until the installer has started keeps the checked file the one that
// runs; reading and running it stay allowed.
class LockedFile {
public:
    explicit LockedFile(const fs::path& file)
        : handle{CreateFileW(file.wstring().c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                             OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr)} {}
    ~LockedFile() {
        Close();
    }
    LockedFile(const LockedFile&) = delete;
    LockedFile& operator=(const LockedFile&) = delete;
    HANDLE Get() const {
        return handle;
    }
    bool Valid() const {
        return handle != INVALID_HANDLE_VALUE;
    }
    void Close() {
        if (Valid()) {
            CloseHandle(handle);
            handle = INVALID_HANDLE_VALUE;
        }
    }

private:
    HANDLE handle;
};

// Whether the open `file` carries a valid Authenticode signature whose signer is Microsoft.
bool SignedByMicrosoft(const fs::path& file, HANDLE handle, QString& error) {
    const auto path = file.wstring();
    WINTRUST_FILE_INFO file_info{};
    file_info.cbStruct = sizeof(file_info);
    file_info.pcwszFilePath = path.c_str();
    file_info.hFile = handle;
    WINTRUST_DATA data{};
    data.cbStruct = sizeof(data);
    data.dwUIChoice = WTD_UI_NONE;
    data.fdwRevocationChecks = WTD_REVOKE_NONE;
    data.dwUnionChoice = WTD_CHOICE_FILE;
    data.pFile = &file_info;
    data.dwStateAction = WTD_STATEACTION_VERIFY;
    GUID action = WINTRUST_ACTION_GENERIC_VERIFY_V2;
    const LONG status = WinVerifyTrust(static_cast<HWND>(INVALID_HANDLE_VALUE), &action, &data);
    QString signer;
    if (status == ERROR_SUCCESS) {
        if (auto* provider = WTHelperProvDataFromStateData(data.hWVTStateData)) {
            if (auto* signer_info = WTHelperGetProvSignerFromChain(provider, 0, FALSE, 0);
                signer_info != nullptr && signer_info->csCertChain > 0) {
                wchar_t name[256]{};
                CertGetNameStringW(signer_info->pasCertChain[0].pCert,
                                   CERT_NAME_SIMPLE_DISPLAY_TYPE, 0, nullptr, name, 256);
                signer = QString::fromWCharArray(name);
            }
        }
    }
    data.dwStateAction = WTD_STATEACTION_CLOSE;
    WinVerifyTrust(static_cast<HWND>(INVALID_HANDLE_VALUE), &action, &data);
    if (status != ERROR_SUCCESS) {
        error = QStringLiteral("signature check failed (0x%1)")
                    .arg(static_cast<quint32>(status), 8, 16, QLatin1Char('0'));
        return false;
    }
    if (signer != QStringLiteral("Microsoft Corporation")) {
        error = QStringLiteral("signed by \"%1\", not Microsoft").arg(signer);
        return false;
    }
    return true;
}

// A Visual Studio installer that is still running, for example one started by a build that was
// canceled while it waited: canceling can't stop an elevated process, and a second install
// would run on top of it.
bool VsInstallerRunning() {
    const HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE) {
        return false;
    }
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    bool found = false;
    for (BOOL more = Process32FirstW(snapshot, &entry); more && !found;
         more = Process32NextW(snapshot, &entry)) {
        for (const wchar_t* name : {L"vs_buildtools.exe", L"vs_setup_bootstrapper.exe",
                                    L"vs_installer.exe", L"vs_installershell.exe"}) {
            if (_wcsicmp(entry.szExeFile, name) == 0) {
                found = true;
                break;
            }
        }
    }
    CloseHandle(snapshot);
    return found;
}
#endif

} // namespace

bool TesterBuildRunner::InstallWithVsBootstrapper(const QStringList& items) {
#ifdef _WIN32
    if (VsInstallerRunning()) {
        return Fail(tr("A Visual Studio installer is still running (perhaps started by an earlier "
                       "build that was canceled). Wait for it to finish or close it, then run "
                       "the build again."));
    }
    const auto url = Q(m_recipe.vs_bootstrapper);
    const auto accepted = Consent(
        items,
        tr("These tools are needed to build Eglantine and are not installed. winget is not "
           "available, so Microsoft's Visual Studio Build Tools installer will be downloaded from "
           "%1 and run with the components the build needs. This can download several GB and "
           "needs administrator approval: Windows will ask for it. Nothing is installed until you "
           "accept.")
            .arg(url),
        {}, tr("Install"));
    if (!accepted) {
        if (IsCanceled()) {
            return false;
        }
        return Fail(m_options.console && !m_options.yes
                        ? tr("Nothing was installed. Run again with --yes to install the tools "
                             "listed above.")
                        : tr("The tools were not installed, so the build cannot continue."));
    }

    const auto installer = m_layout.tools / "vs_buildtools.exe";
    std::error_code ec;
    fs::create_directories(m_layout.tools, ec);
    emit StepStarted(tr("Downloading the Visual Studio Build Tools installer"));
    emit Progress(0, 0);
    // The installer changes with every Visual Studio release, so there is no fixed hash: its
    // Microsoft signature is checked instead.
    if (!Download(m_recipe.vs_bootstrapper, {}, 0, installer)) {
        fs::remove(installer, ec);
        Log(tr("Install these yourself, then run the experimental build again:\n%1")
                .arg(ManualWindowsTools()));
        return false;
    }
    const auto manual = [&] {
        Log(tr("Install these yourself, then run the experimental build again:\n%1")
                .arg(ManualWindowsTools()));
    };
    LockedFile locked{installer};
    QString signature_error;
    if (!locked.Valid()) {
        signature_error = tr("it could not be opened");
    }
    if (!locked.Valid() || !SignedByMicrosoft(installer, locked.Get(), signature_error)) {
        locked.Close();
        fs::remove(installer, ec);
        manual();
        return Fail(tr("The downloaded Visual Studio installer was not used: %1.")
                        .arg(signature_error));
    }
    Log(tr("The installer is signed by Microsoft."));

    const auto step = TesterBuild::VsBootstrapperStep(m_recipe, installer);
    if (step.program.empty()) {
        locked.Close();
        fs::remove(installer, ec);
        manual();
        return Fail(tr("The build recipe does not say which Visual Studio components to install."));
    }
    emit StepStarted(Q(step.label));
    emit Progress(0, 0);
    const auto code = RunStep(step, m_base_env);
    locked.Close();
    fs::remove(installer, ec);
    if (IsCanceled()) {
        Log(tr("Canceled. If Windows started the Visual Studio installer, it keeps running; "
               "let it finish before starting another build."));
        return false;
    }
    if (!code) {
        manual();
        return Fail(tr("Could not start the Visual Studio installer."));
    }
    // 3010: installed, and Windows wants a restart, which building does not need. Whether it
    // worked is decided by looking for the tools again.
    if (*code != 0 && *code != 3010) {
        Log(tr("The Visual Studio installer exited with code %1; checking what was installed.")
                .arg(*code));
    }
    return true;
#else
    return Fail(tr("Missing tools: %1").arg(items.join(QStringLiteral(", "))));
#endif
}

bool TesterBuildRunner::InstallLinux(const Missing& missing, bool& manual) {
    QStringList items;
    for (const auto& name : missing.packages) {
        items << Q(name);
    }
    if (missing.packages.empty()) {
        for (const auto& name : missing.provides) {
            items << Q(name);
        }
        Consent(items,
                tr("These tools are needed to build Eglantine and are not installed. Your "
                   "distribution is not one the experimental build can install packages for: install "
                   "them yourself and run the experimental build again."),
                {}, {});
        return Fail(tr("Missing tools: %1").arg(items.join(QStringLiteral(", "))));
    }

    auto step = TesterBuild::InstallPackagesStep(m_manager, missing.packages);
    QString text = tr("These packages are needed to build Eglantine and are not installed. They "
                      "will be installed with your package manager, which needs administrator "
                      "approval. This can download several GB. Nothing is installed until you "
                      "accept.");
    if (!m_packages_verified) {
        text += QStringLiteral("\n\n") +
                tr("This package list has not been tested on your distribution.");
    }

    const auto path = PathEnv(m_base_env);
    const bool graphical = !qEnvironmentVariable("DISPLAY").isEmpty() ||
                           !qEnvironmentVariable("WAYLAND_DISPLAY").isEmpty();
    const bool can_elevate =
        m_options.console ? !TesterBuild::FindProgram("sudo", path).empty()
                          : (graphical && !TesterBuild::FindProgram("pkexec", path).empty());
    if (!can_elevate && !m_options.console) {
        manual = true;
        return Consent(items,
                       text + QStringLiteral("\n\n") +
                           tr("Run this command in a terminal, then press Check again:"),
                       Q(TesterBuild::InstallCommandText(step)), tr("Check again"));
    }
    const auto accepted = Consent(items, text, Q(TesterBuild::InstallCommandText(step)),
                                  can_elevate ? tr("Install") : QString{});
    if (!accepted) {
        if (IsCanceled()) {
            return false;
        }
        return Fail(m_options.console && !m_options.yes
                        ? tr("Nothing was installed. Run again with --yes to install the "
                             "packages listed above.")
                        : tr("The packages were not installed, so the build cannot continue."));
    }
    emit StepStarted(Q(step.label));
    emit Progress(0, 0);
    const auto code = RunStep(step, m_base_env);
    if (IsCanceled()) {
        return false;
    }
    if (!code) {
        return Fail(tr("Could not start the package manager."));
    }
    if (*code != 0) {
        Log(tr("The package manager exited with code %1; checking what was installed.")
                .arg(*code));
    }
    return true;
}

TesterBuild::BuildRequest TesterBuildRunner::MakeRequest() const {
    TesterBuild::BuildRequest request;
    request.layout = m_layout;
    request.source = m_source;
    request.repo = Common::g_build_auto_update_repo;
    request.clone_url = std::string{Common::g_build_auto_update_website} + "/" + request.repo + ".git";
    request.recipe = m_recipe;
    request.tools = m_tools;
    // A build compiled here is never a PGO build.
    request.platform = UpdateChecker::DownloadPlatform(Settings::UpdateVariant::Standard);
    request.commit = m_commit;
    request.system_qt = m_system_qt;
    request.fresh = m_fresh_configure;
    request.c_compiler = m_compiler;
    return request;
}

QProcessEnvironment TesterBuildRunner::BuildEnvironment() const {
    auto env = m_have_vs_env ? m_vs_env : m_base_env;
    PrependPath(env, {m_tools.cmake.parent_path(), m_tools.ninja.parent_path(),
                      m_tools.git.parent_path(), m_tools.glslang.parent_path()});
    if (!m_vulkan_sdk.empty() && !env.contains(QStringLiteral("VULKAN_SDK"))) {
        env.insert(QStringLiteral("VULKAN_SDK"), QDir::toNativeSeparators(ToQ(m_vulkan_sdk)));
    }
    env.insert(QStringLiteral("GIT_TERMINAL_PROMPT"), QStringLiteral("0"));
    return env;
}

bool TesterBuildRunner::Fetch(std::string& sha) {
    std::error_code ec;
    // A clone that was interrupted leaves a folder that is not a repository.
    if (fs::exists(m_layout.src, ec) && !fs::exists(m_layout.src / ".git", ec)) {
        fs::remove_all(m_layout.src, ec);
    }
    const auto env = BuildEnvironment();
    for (const auto& step : TesterBuild::FetchSteps(MakeRequest())) {
        emit StepStarted(Q(step.label));
        emit Progress(0, 0);
        QByteArray output;
        const auto code = RunStep(step, env, step.capture ? &output : nullptr);
        if (!CheckStep(step, code)) {
            if (step.id == "clone") {
                fs::remove_all(m_layout.src, ec);
            }
            return false;
        }
        if (step.capture) {
            const auto parsed = TesterBuild::ParseRevParse(output.toStdString());
            if (!parsed) {
                return Fail(tr("Could not read the commit that was checked out."));
            }
            sha = *parsed;
        }
    }
    Log(tr("Commit %1").arg(Q(sha)));
    QString subject;
    QByteArray log;
    const auto log_step = TesterBuild::LogStep(m_layout, m_tools.git, "HEAD", 1);
    if (const auto code = RunStep(log_step, env, &log); code && *code == 0) {
        if (const auto commits = TesterBuild::ParseLog(log.toStdString()); !commits.empty()) {
            subject = Q(commits.front().message).section(QLatin1Char('\n'), 0, 0);
        }
    }
    emit CommitResolved(Q(sha), subject);
    return true;
}

void TesterBuildRunner::ChooseQt() {
    m_system_qt.clear();
    m_fresh_configure = false;
    if (m_platform != TesterBuild::Platform::Linux) {
        return;
    }
    // qtpaths6 and qmake6 answer the same queries; distributions ship one or both, not always
    // on PATH.
    const auto search = PathEnv(m_base_env) + ":/usr/lib/qt6/bin:/usr/lib64/qt6/bin:" +
                        "/usr/lib/x86_64-linux-gnu/qt6/bin:/usr/lib/aarch64-linux-gnu/qt6/bin";
    QByteArray version;
    QByteArray libs;
    for (const char* tool : {"qtpaths6", "qmake6"}) {
        const auto program = TesterBuild::FindProgram(tool, search);
        if (program.empty()) {
            continue;
        }
        const std::string query = std::string_view{tool} == "qmake6" ? "-query" : "--query";
        const TesterBuild::Step version_step{
            "qt-version", "Looking for the system Qt", program, {query, "QT_VERSION"}, {},
            false,        true};
        const TesterBuild::Step libs_step{
            "qt-libs", "Looking for the system Qt", program, {query, "QT_INSTALL_LIBS"}, {},
            false,     true};
        version.clear();
        libs.clear();
        if (RunStep(version_step, m_base_env, &version) == 0 &&
            RunStep(libs_step, m_base_env, &libs) == 0) {
            m_system_qt = TesterBuild::UsableSystemQt(version.toStdString(), libs.toStdString());
            if (!m_system_qt.empty()) {
                break;
            }
        }
    }
    if (m_system_qt.empty()) {
        Log(tr("No complete system Qt 6.11 or newer found; building with the bundled Qt, which "
               "does not follow the desktop theme."));
    } else {
        Log(tr("Building with the system Qt %1, so the build follows the desktop theme.")
                .arg(QString::fromUtf8(version).trimmed()));
    }
    // A cache made with the bundled Qt keeps pointing at it.
    if (const auto bundled = TesterBuild::ConfiguredWithBundledQt(m_layout);
        bundled && *bundled && !m_system_qt.empty()) {
        m_fresh_configure = true;
    }
}

bool TesterBuildRunner::Build() {
    ChooseQt();
    // Build each commit with the compiler its own CI uses: commits from before the switch to
    // clang-cl have code that only cl.exe accepts.
    m_compiler = m_cl;
    if (!m_clang_cl.empty()) {
        if (TesterBuild::SourceBuildsWithClangCl(m_layout)) {
            m_compiler = m_clang_cl;
        } else {
            Log(tr("This commit's release builds use cl.exe, so it is built with cl.exe."));
        }
    }
    // CMake keeps the compiler of an existing cache, so switching needs a fresh configure.
    if (TesterBuild::CompilerChanged(TesterBuild::ConfiguredCxxCompiler(m_layout), m_compiler)) {
        Log(tr("The build folder was configured with another compiler; configuring it again."));
        m_fresh_configure = true;
    }
    const auto env = BuildEnvironment();
    for (const auto& step : TesterBuild::BuildSteps(MakeRequest())) {
        emit StepStarted(Q(step.label));
        emit Progress(0, 0);
        if (!CheckStep(step, RunStep(step, env))) {
            return false;
        }
    }
    return true;
}

void TesterBuildRunner::LinkUserFolder(const fs::path& install) {
#ifdef _WIN32
    // A portable release keeps settings and saves in a user folder beside it; sharing that folder
    // makes the tester build see the same ones.
    if (m_state.release_exe.empty()) {
        return;
    }
    std::error_code ec;
    const auto user = TesterBuild::PathFromUtf8(m_state.release_exe).parent_path() / "user";
    const auto link = install / "user";
    if (!fs::is_directory(user, ec) || fs::exists(link, ec)) {
        return;
    }
    const TesterBuild::Step step{
        "junction",
        "Sharing the user folder",
        "cmd.exe",
        {"/d", "/s", "/c",
         "\"mklink /J \"" + TesterBuild::PathToUtf8(link) + "\" \"" +
             TesterBuild::PathToUtf8(user) + "\"\""},
        {},
        false,
        false};
    const auto code = RunStep(step, m_base_env);
    if (!code || *code != 0) {
        Log(tr("Could not share the user folder; the experimental build will not see your settings."));
    }
#else
    Q_UNUSED(install);
#endif
}

bool TesterBuildRunner::Finish(const std::string& sha) {
    emit StepStarted(tr("Installing"));
    emit Progress(0, 0);
    const auto destination = m_layout.InstallDir(sha);
    if (!m_state.current_install.empty() &&
        SameFile(TesterBuild::PathFromUtf8(m_state.current_install), destination)) {
        return Reinstall(sha);
    }

    std::error_code ec;
    if (!TesterBuild::Promote(m_layout, sha, m_state, ec)) {
        return Fail(tr("Could not install the build: %1").arg(QString::fromStdString(ec.message())));
    }
    return Activate(sha,
                    tr("Installed %1 (%2).").arg(Q(m_source.DisplayName()), Q(sha.substr(0, 10))));
}

namespace {
// Whether a process runs `exe`. Windows needs no answer: there a running exe's folder cannot be
// moved, which Reinstall finds out by itself.
bool IsExeRunning([[maybe_unused]] const fs::path& exe) {
#ifdef _WIN32
    return false;
#else
    std::error_code ec;
    const auto target = fs::weakly_canonical(exe, ec);
    for (const auto& entry : fs::directory_iterator{"/proc", ec}) {
        std::error_code link_ec;
        auto running = fs::read_symlink(entry.path() / "exe", link_ec).string();
        if (link_ec) {
            continue;
        }
        if (constexpr std::string_view deleted = " (deleted)"; running.ends_with(deleted)) {
            running.resize(running.size() - deleted.size());
        }
        if (fs::path{running} == target) {
            return true;
        }
    }
    return false;
#endif
}
} // namespace

bool TesterBuildRunner::Reinstall(const std::string& sha) {
    const auto destination = m_layout.InstallDir(sha);
    const auto keep = [&] {
        m_installed_exe = TesterBuild::InstalledExe(destination);
        m_message = tr("Built %1, but that build is running, so the install was not replaced. "
                       "Close it and rebuild.")
                        .arg(Q(sha.substr(0, 10)));
        return true;
    };
    if (IsExeRunning(TesterBuild::InstalledExe(destination))) {
        return keep();
    }
    // Moved aside rather than deleted, so a failed install can put it back.
    const auto old = fs::path{destination}.concat(".old");
    std::error_code ec;
    fs::remove_all(old, ec);
    fs::rename(destination, old, ec);
    if (ec) {
        return keep();
    }
    const auto previous = m_state.previous_install;
    m_state.current_install.clear();
    if (!TesterBuild::Promote(m_layout, sha, m_state, ec)) {
        std::error_code ignored;
        fs::rename(old, destination, ignored);
        m_state.current_install = TesterBuild::PathToUtf8(destination);
        return Fail(tr("Could not install the build: %1").arg(QString::fromStdString(ec.message())));
    }
    m_state.previous_install = previous;
    fs::remove_all(old, ec);
    return Activate(sha, tr("Reinstalled %1 (%2).")
                             .arg(Q(m_source.DisplayName()), Q(sha.substr(0, 10))));
}

bool TesterBuildRunner::Activate(const std::string& sha, const QString& message) {
    const auto destination = m_layout.InstallDir(sha);
    LinkUserFolder(destination);
    std::error_code info_ec;
    if (!TesterBuild::WriteInstallInfo(
            destination, m_source, sha, m_state.built_at,
            TesterBuild::HasVersionManager(TesterBuild::InstalledExe(destination)), info_ec)) {
        Log(tr("Could not describe the install: %1").arg(QString::fromStdString(info_ec.message())));
    }
    if (!SaveState()) {
        return false;
    }
    TesterBuild::PruneInstalls(m_layout, m_state);
    m_installed_exe = TesterBuild::InstalledExe(destination);
    m_message = message;
    emit Progress(100, 100);
    return true;
}

bool TesterBuildRunner::FetchCiBuild(const Common::Net::Release& release, const std::string& sha,
                                     const fs::path& staging) {
    const auto package = m_platform == TesterBuild::Platform::Linux
                             ? Common::Net::LinuxPackage::AppImage
                             : Common::Net::LinuxPackage::Any;
    const auto assets = release.GetPlatformAssets(m_download_platform, package);
    if (assets.empty()) {
        return false;
    }
    const auto& asset = assets.front();

    emit StageChanged(Downloading);
    emit StepStarted(tr("Downloading the CI build of %1").arg(Q(m_source.DisplayName())));
    emit Progress(0, 0);
    std::error_code ec;
    fs::remove_all(staging, ec);
    fs::create_directories(staging, ec);
    if (ec) {
        Log(tr("Could not create %1: %2").arg(ToQ(staging), QString::fromStdString(ec.message())));
        return false;
    }
    const auto url = asset.url + asset.path;
    if (m_platform == TesterBuild::Platform::Linux) {
        const auto exe = TesterBuild::InstalledExe(staging);
        if (!Download(url, asset.sha256, asset.size, exe)) {
            return false;
        }
        const auto text = ToQ(exe);
        QFile::setPermissions(text, QFile::permissions(text) | QFile::ExeOwner | QFile::ExeGroup |
                                        QFile::ExeOther);
        return true;
    }

    const auto archive = m_layout.tools / TesterBuild::PathFromUtf8(asset.filename);
    fs::remove(archive, ec);
    const bool downloaded = Download(url, asset.sha256, asset.size, archive);
    if (downloaded) {
        emit StepStarted(tr("Unpacking the CI build"));
        emit Progress(0, 0);
    }
    const bool unpacked = downloaded && Extract(archive, staging);
    fs::remove(archive, ec);
    if (downloaded && !unpacked) {
        Log(tr("Could not unpack the CI build of %1.").arg(Q(sha.substr(0, 10))));
    }
    return unpacked;
}

std::optional<TesterBuildRunner::Result> TesterBuildRunner::TryInstallCiBuild() {
    emit StepStarted(tr("Looking for a CI build"));
    emit Progress(0, 0);
    const auto remote = TesterLauncher::FetchRemote(m_source);
    if (IsCanceled()) {
        return Canceled;
    }
    if (!remote.info || remote.info->sha.empty()) {
        Log(tr("Could not read the newest commit (HTTP status %1); building from source.")
                .arg(remote.status));
        return std::nullopt;
    }
    const std::string sha = remote.info->sha;
    emit CommitResolved(Q(sha), Q(remote.info->title));
    if (sha == m_state.built_sha && TesterBuild::HasInstall(m_state)) {
        m_installed_exe =
            TesterBuild::InstalledExe(TesterBuild::PathFromUtf8(m_state.current_install));
        m_message = tr("Already up to date (%1).").arg(Q(sha.substr(0, 10)));
        return UpToDate;
    }
    if (m_download_platform.empty()) {
        return std::nullopt;
    }

    const auto list = Common::Net::GetReleases();
    if (IsCanceled()) {
        return Canceled;
    }
    if (!list.ok) {
        Log(tr("Could not read the list of CI builds (HTTP status %1); building from source.")
                .arg(list.status));
        return std::nullopt;
    }
    const auto package = m_platform == TesterBuild::Platform::Linux
                             ? Common::Net::LinuxPackage::AppImage
                             : Common::Net::LinuxPackage::Any;
    const auto release = Common::Net::FindReleaseForCommit(
        list.releases, sha, m_download_platform, package);
    if (!release) {
        Log(tr("There is no CI build of %1; building from source.").arg(Q(sha.substr(0, 10))));
        return std::nullopt;
    }
    Log(tr("Found the CI build %1.").arg(Q(release->tag)));

    const auto staging = fs::path{m_layout.InstallDir(sha)}.concat(".tmp");
    std::error_code ec;
    const auto give_up = [&](const QString& reason) -> std::optional<Result> {
        fs::remove_all(staging, ec);
        if (IsCanceled()) {
            return Canceled;
        }
        // The compile path reports its own failures.
        const auto failure = std::exchange(m_message, QString{});
        Log(reason + QStringLiteral(" ") + failure + QStringLiteral(" ") +
            tr("Building from source."));
        return std::nullopt;
    };
    fs::create_directories(m_layout.installs, ec);
    if (!FetchCiBuild(*release, sha, staging)) {
        return give_up(tr("The CI build could not be installed."));
    }
    emit StageChanged(Installing);
    emit StepStarted(tr("Installing"));
    emit Progress(0, 0);
    if (!TesterBuild::PromoteStaged(m_layout, staging, sha, m_state, ec)) {
        return give_up(tr("The CI build could not be installed: %1")
                           .arg(QString::fromStdString(ec.message())));
    }
    if (!Activate(sha, tr("Installed %1 (%2) from a CI build.")
                           .arg(Q(m_source.DisplayName()), Q(sha.substr(0, 10))))) {
        return Failed;
    }
    return Success;
}

TesterBuildRunner::Result TesterBuildRunner::Execute() {
    const auto stopped = [this] { return IsCanceled() ? Canceled : Failed; };
    emit StageChanged(Preparing);
    if (!Prepare()) {
        return stopped();
    }
    // CI builds exist only for the newest commit.
    if (!m_options.force && m_commit.empty()) {
        if (const auto installed = TryInstallCiBuild()) {
            return *installed;
        }
        emit StageChanged(Preparing);
    }
    if (!EnsureTools() || !EnsureToolchain()) {
        return stopped();
    }

    std::string sha;
    emit StageChanged(Fetching);
    if (!Fetch(sha)) {
        return stopped();
    }
    if (!m_options.force && sha == m_state.built_sha && !m_state.current_install.empty()) {
        const auto exe = TesterBuild::InstalledExe(TesterBuild::PathFromUtf8(m_state.current_install));
        std::error_code ec;
        if (fs::is_regular_file(exe, ec)) {
            m_installed_exe = exe;
            m_message = tr("Already up to date (%1).").arg(Q(sha.substr(0, 10)));
            return UpToDate;
        }
    }

    std::error_code ec;
    if (!TesterBuild::WriteStamp(m_layout, m_source, sha, ec)) {
        Fail(tr("Could not write the version stamp: %1").arg(QString::fromStdString(ec.message())));
        return stopped();
    }
    m_recipe = TesterBuild::LoadRecipe(m_layout.src, m_platform,
                                       m_source.kind == TesterBuild::Source::Kind::Branch);
    if (!EnsureTools() ||
        (m_platform == TesterBuild::Platform::Linux && !EnsureToolchain())) {
        return stopped();
    }
    emit StageChanged(Building);
    if (!Build()) {
        return stopped();
    }
    emit StageChanged(Installing);
    if (!Finish(sha)) {
        return stopped();
    }
    return Success;
}
