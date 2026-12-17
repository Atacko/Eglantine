// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <string>

#include <QApplication>
#ifdef Q_OS_LINUX
#include <QFont>
#include <QProcess>
#include <QRegularExpression>
#include <QSettings>
#include <QStandardPaths>
#endif

#include "common/driver_shader_cache.h"
#include "common/fs/path_util.h"
#include "common/settings.h"
#include "frontend_common/config.h"
#include "startup_checks.h"
#include "video_core/renderer_vulkan/nvn/nvn_debug.h"
#include "yuzu/nx2_switches.h"

#if YUZU_ROOM
#include <cstring>
#include "dedicated_room/yuzu_room.h"
#endif
#ifdef __unix__
#include "qt_common/gui_settings.h"
#endif

#ifndef _WIN32
#include <sys/resource.h>
#endif

#if defined(__APPLE__)
#include <climits>
#include <cstdlib>
#include <cstring>
#endif

#include "main_window.h"

#ifdef ENABLE_UPDATE_CHECKER
#include "updater/tester_build_launcher.h"
#include "updater/tester_build_main.h"
#endif

#ifdef YUZU_CRASH_DUMPS
#include "yuzu/breakpad.h"
#endif

#ifdef _WIN32
#include <QScreen>
#endif

#ifdef Q_OS_LINUX
static void ApplyDesktopInterfaceFont() {
    const auto desktops = qEnvironmentVariable("XDG_CURRENT_DESKTOP").split(QLatin1Char(':'));
    if (desktops.contains(QStringLiteral("KDE"), Qt::CaseInsensitive)) {
        const auto path = QStandardPaths::locate(QStandardPaths::GenericConfigLocation,
                                                 QStringLiteral("kdeglobals"));
        if (!path.isEmpty()) {
            const QSettings settings(path, QSettings::IniFormat);
            QFont font;
            const auto description =
                settings.value(QStringLiteral("font")).toStringList().join(QLatin1Char(','));
            if (!description.isEmpty() && font.fromString(description)) {
                QApplication::setFont(font);
            }
        }
        return;
    }
    if (!desktops.contains(QStringLiteral("GNOME"), Qt::CaseInsensitive)) {
        return;
    }

    QProcess settings;
    settings.start(QStringLiteral("gsettings"),
                   {QStringLiteral("get"), QStringLiteral("org.gnome.desktop.interface"),
                    QStringLiteral("font-name")});
    if (!settings.waitForFinished(350)) {
        if (settings.state() != QProcess::NotRunning) {
            settings.kill();
            settings.waitForFinished();
        }
        return;
    }
    if (settings.exitStatus() != QProcess::NormalExit || settings.exitCode() != 0) {
        return;
    }

    const QRegularExpression description(QStringLiteral(R"(^'(.+) ([0-9]+(?:\.[0-9]+)?)'$)"));
    const auto match =
        description.match(QString::fromUtf8(settings.readAllStandardOutput()).trimmed());
    if (match.hasMatch() && match.captured(2).toDouble() > 0) {
        QFont font = QApplication::font();
        auto families = font.families();
        families.prepend(QStringLiteral("Noto Sans"));
        families.prepend(match.captured(1));
        font.setFamilies(families);
        font.setPointSizeF(match.captured(2).toDouble());
        QApplication::setFont(font);
    }
}
#endif

static Qt::HighDpiScaleFactorRoundingPolicy GetHighDpiRoundingPolicy() {
#ifdef _WIN32

    int temp_argc = 0;
    char** temp_argv = nullptr;
    QApplication temp{temp_argc, temp_argv};

    const QScreen* primary_screen = QGuiApplication::primaryScreen();
    if (primary_screen == nullptr) {
        return Qt::HighDpiScaleFactorRoundingPolicy::PassThrough;
    }

    const QRect screen_rect = primary_screen->geometry();
    const qreal real_ratio = primary_screen->devicePixelRatio();
    const qreal real_width = std::trunc(screen_rect.width() * real_ratio);
    const qreal real_height = std::trunc(screen_rect.height() * real_ratio);

    constexpr qreal minimum_width = 1350.0;
    constexpr qreal minimum_height = 900.0;

    const qreal width_ratio = std::max(1.0, real_width / minimum_width);
    const qreal height_ratio = std::max(1.0, real_height / minimum_height);

    const qreal max_ratio = std::trunc(std::min(width_ratio, height_ratio));
    return max_ratio > real_ratio ? Qt::HighDpiScaleFactorRoundingPolicy::Round
                                  : Qt::HighDpiScaleFactorRoundingPolicy::Floor;
#else
    return Qt::HighDpiScaleFactorRoundingPolicy::PassThrough;
#endif
}

static void ParseSwitchFile(const std::filesystem::path& path,
                            std::map<std::string, std::string>& entries) {
    std::ifstream file{path};
    if (!file) {
        return;
    }
    constexpr const char* blank = " \t\r";
    std::string line;
    while (std::getline(file, line)) {
        line.erase(0, line.find_first_not_of(blank));
        line.erase(line.find_last_not_of(blank) + 1);
        if (line.empty() || line[0] == '#') {
            continue;
        }
        const auto eq = line.find('=');
        if (eq == std::string::npos) {
            continue;
        }
        std::string name = line.substr(0, eq);
        std::string value = line.substr(eq + 1);
        name.erase(name.find_last_not_of(blank) + 1);
        value.erase(0, value.find_first_not_of(blank));
        if (value.size() >= 2 && value.front() == '"' && value.back() == '"') {
            value = value.substr(1, value.size() - 2);
        }
        if (!name.empty()) {
            entries.insert_or_assign(std::move(name), std::move(value));
        }
    }
}

static std::filesystem::path GetSwitchExeDirectory(const char* argv0) {
#ifdef _WIN32
    return Common::FS::GetExeDirectory();
#else
    std::error_code ec;
#ifdef __linux__
    if (auto exe = std::filesystem::read_symlink("/proc/self/exe", ec); !ec) {
        return exe.parent_path();
    }
#endif
    const auto exe = std::filesystem::absolute(argv0, ec);
    return ec ? std::filesystem::path{} : exe.parent_path();
#endif
}

static void LoadNx2Switches(const char* argv0) {
    std::map<std::string, std::string> entries;
    if (const auto exe_dir = GetSwitchExeDirectory(argv0); !exe_dir.empty()) {
        ParseSwitchFile(exe_dir / "nx2_switches.txt", entries);
    }
    ParseSwitchFile(Nx2Switches::UserFilePath(), entries);
    for (const auto& [name, value] : entries) {
        if (std::getenv(name.c_str()) != nullptr) {
            continue;
        }
#ifdef _WIN32
        _putenv_s(name.c_str(), value.c_str());
#else
        setenv(name.c_str(), value.c_str(), 1);
#endif
    }
}

int main(int argc, char* argv[]) {
#ifdef ENABLE_UPDATE_CHECKER
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--tester-build") == 0) {
            return RunTesterBuild(argc, argv);
        }
    }
#endif
    LoadNx2Switches(argv[0]);
    Vulkan::Nvn::Debug::Reload();
    Config::ReadGlobalSettingEarly("qt-config", Settings::values.private_driver_shader_cache);
    Config::ReadGlobalSettingEarly("qt-config", Settings::values.driver_shader_cache_size);
    Common::ConfigureDriverShaderCache(Settings::values.private_driver_shader_cache.GetValue(),
                                       Settings::values.driver_shader_cache_size.GetValue());
#if YUZU_ROOM
    bool launch_room = false;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--room") == 0) {
            launch_room = true;
        }
    }

    if (launch_room) {
        LaunchRoom(argc, argv, true);
        return 0;
    }
#endif

    bool has_broken_vulkan = false;
    bool is_child = false;
    if (CheckEnvVars(&is_child)) {
        return 0;
    }

#ifdef ENABLE_UPDATE_CHECKER
    if (const auto handled = TesterLauncher::Run(argc, argv)) {
        return *handled;
    }
#endif

    if (StartupChecks(argv[0], &has_broken_vulkan,
                      Settings::values.perform_vulkan_check.GetValue())) {
        return 0;
    }

#ifdef YUZU_CRASH_DUMPS
    Breakpad::InstallCrashHandler();
#endif

    QCoreApplication::setOrganizationName(QStringLiteral("eden"));
    QCoreApplication::setApplicationName(QStringLiteral("Eglantine"));

#ifdef _WIN32
#ifdef __MSVCRT__
    _setmaxstdio(2048);
#else
    _setmaxstdio(8192);
#endif
#elif defined(__unix__) || defined(__APPLE__)
    struct rlimit rl;
    if (getrlimit(RLIMIT_NOFILE, &rl) == 0) {
        rl.rlim_cur = std::min<rlim_t>(1048576, rl.rlim_max);
        setrlimit(RLIMIT_NOFILE, &rl);
    }
#endif

#if defined(__APPLE__)
    char resolved[PATH_MAX];
    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "-u") == 0 || strcmp(argv[i], "-input-profile") == 0) {
            ++i;
        } else if (argv[i][0] != '-' && argv[i][0] != '/' && realpath(argv[i], resolved)) {
            argv[i] = strdup(resolved);
        }
    }

    const auto bin_path = Common::FS::GetBundleDirectory() / "..";
    chdir(Common::FS::PathToUTF8String(bin_path).c_str());
#endif

#ifdef __unix__
    if (QString::fromLocal8Bit(qgetenv("DISPLAY")).isEmpty()) {
        qputenv("DISPLAY", ":0");
    }

    if (GraphicsBackend::GetForceX11() && qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM"))
        qputenv("QT_QPA_PLATFORM", "xcb");

    QGuiApplication::setDesktopFileName(QStringLiteral("dev.eglantine.eglantine"));
#endif

    auto rounding_policy = GetHighDpiRoundingPolicy();
    QApplication::setHighDpiScaleFactorRoundingPolicy(rounding_policy);

#if QT_VERSION < QT_VERSION_CHECK(6, 0, 0)
    QCoreApplication::setAttribute(Qt::AA_DisableWindowContextHelpButton);
#endif

    QCoreApplication::setAttribute(Qt::AA_DontCheckOpenGLContextThreadAffinity);

    QApplication app(argc, argv);
    QApplication::setStyle(QStringLiteral("Fusion"));
#ifdef Q_OS_LINUX
    ApplyDesktopInterfaceFont();
#endif

#if QT_VERSION < QT_VERSION_CHECK(6, 0, 0)
    const QLocale locale = QLocale::system();
    if (QStringLiteral("\u3008") == locale.toString(1)) {
        QLocale::setDefault(QLocale::system().name());
    }
#endif

    setlocale(LC_ALL, "C");

    MainWindow main_window{has_broken_vulkan};
    main_window.show();

    app.connect(&app, &QGuiApplication::applicationStateChanged, &main_window, &MainWindow::OnAppFocusStateChanged);
    return app.exec();
}
