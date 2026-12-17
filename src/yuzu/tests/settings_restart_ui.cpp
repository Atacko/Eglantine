// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#include <algorithm>
#include <filesystem>
#include <memory>
#include <string>

#include <QAbstractButton>
#include <QApplication>
#include <QDir>
#include <QFile>
#include <QMessageBox>
#include <QPushButton>
#include <QStringList>
#include <QTemporaryDir>
#include <QTest>
#include <QTextStream>
#include <QTimer>
#include <QWidget>

#include "common/fs/path_util.h"
#include "common/settings.h"
#include "common/settings_restart.h"
#include "qt_common/config/qt_config.h"
#include "qt_common/config/uisettings.h"
#include "settings_restart_ui.h"
#include "yuzu/configuration/configuration_shared.h"

namespace {

QString EvidenceDir() {
    return qEnvironmentVariable("EGLANTINE_UI_EVIDENCE_DIR");
}

void AppendEvidence(const QString& name, const QString& text) {
    const QString directory = EvidenceDir();
    if (directory.isEmpty()) {
        return;
    }
    QDir{}.mkpath(directory);
    QFile file{directory + QStringLiteral("/") + name};
    if (!file.open(QIODevice::WriteOnly | QIODevice::Append | QIODevice::Text)) {
        return;
    }
    QTextStream stream{&file};
    stream << text << Qt::endl;
}

void SavePromptScreenshot(QMessageBox* box, const QString& name) {
    const QString directory = EvidenceDir();
    if (directory.isEmpty() || box == nullptr) {
        return;
    }
    QDir{}.mkpath(directory);
    box->grab().save(directory + QStringLiteral("/") + name);
}

QMessageBox* FindVisibleMessageBox() {
    for (QWidget* widget : QApplication::topLevelWidgets()) {
        auto* box = qobject_cast<QMessageBox*>(widget);
        if (box != nullptr && box->isVisible()) {
            return box;
        }
    }
    return nullptr;
}

QStringList ButtonTexts(const QMessageBox* box) {
    QStringList texts;
    for (const QAbstractButton* button : box->buttons()) {
        texts.append(button->text());
    }
    return texts;
}

struct PromptObservation {
    bool found{};
    QString object_name;
    QString title;
    QString text;
    QStringList buttons;
    QString default_button_object;
    QString clicked_button_object;
    bool clicked{};
    QString result;
};

QString RestartChoiceName(ConfigurationShared::RestartChoice choice) {
    switch (choice) {
    case ConfigurationShared::RestartChoice::Emulator:
        return QStringLiteral("Emulator");
    case ConfigurationShared::RestartChoice::Game:
        return QStringLiteral("Game");
    case ConfigurationShared::RestartChoice::Later:
        return QStringLiteral("Later");
    }
    return QStringLiteral("Unknown");
}

PromptObservation DrivePrompt(const Settings::RestartChanges& changes, bool game_running,
                              const QString& button_object, const QString& screenshot,
                              bool press_escape = false) {
    PromptObservation observation;
    QTimer::singleShot(0, [&]() {
        QMessageBox* const box = FindVisibleMessageBox();
        if (box == nullptr) {
            return;
        }
        observation.found = true;
        observation.object_name = box->objectName();
        observation.title = box->windowTitle();
        observation.text = box->text();
        observation.buttons = ButtonTexts(box);
        if (const QPushButton* const default_button = box->defaultButton()) {
            observation.default_button_object = default_button->objectName();
        }
        SavePromptScreenshot(box, screenshot);
        if (press_escape) {
            QTest::keyClick(box, Qt::Key_Escape);
            return;
        }
        auto* const button = box->findChild<QPushButton*>(button_object);
        if (button == nullptr) {
            return;
        }
        observation.clicked_button_object = button->objectName();
        observation.clicked = true;
        QTest::mouseClick(button, Qt::LeftButton);
    });
    const auto choice = ConfigurationShared::AskRestart(nullptr, changes, game_running);
    observation.result = RestartChoiceName(choice);
    QString summary;
    QTextStream stream{&summary};
    stream << "case=" << screenshot << '\n'
           << "game_running=" << (game_running ? "true" : "false") << '\n'
           << "emulator_restart=" << (changes.RequiresEmulatorRestart() ? "true" : "false")
           << '\n'
           << "game_restart=" << (changes.RequiresGameRestart() ? "true" : "false") << '\n'
           << "dialog_found=" << (observation.found ? "true" : "false") << '\n'
           << "dialog_object=" << observation.object_name << '\n'
           << "title=" << observation.title << '\n'
           << "text=" << observation.text << '\n'
           << "buttons=" << observation.buttons.join(QStringLiteral(",")) << '\n'
           << "default_button=" << observation.default_button_object << '\n'
           << "clicked_button=" << observation.clicked_button_object << '\n'
           << "clicked=" << (observation.clicked ? "true" : "false") << '\n'
           << "result=" << observation.result << "\n\n";
    AppendEvidence(QStringLiteral("restart-prompt.txt"), summary);
    return observation;
}

}

void SettingsRestartUiTest::snapshotClassifiesRestartRequirements() {
    auto settings = std::make_unique<Settings::Values>();
    const auto before = Settings::CaptureSettings({&settings->linkage});

    settings->volume.SetValue(80);
    settings->log_filter.SetValue("*:Debug");
    const auto none_changes = Settings::CompareSettings(before, Settings::CaptureSettings(
                                                                       {&settings->linkage}));
    QVERIFY(none_changes.Empty());

    const auto original_resolution = settings->resolution_setup.GetValue();
    const auto other_resolution = original_resolution == Settings::ResolutionSetup::Res1X
                                      ? Settings::ResolutionSetup::Res2X
                                      : Settings::ResolutionSetup::Res1X;
    settings->resolution_setup.SetValue(other_resolution);
    settings->private_driver_shader_cache.SetValue(
        !settings->private_driver_shader_cache.GetValue());
    const auto changes =
        Settings::CompareSettings(before, Settings::CaptureSettings({&settings->linkage}));
    QVERIFY(changes.RequiresEmulatorRestart());
    QVERIFY(changes.RequiresGameRestart());
    QVERIFY(std::ranges::find(changes.changed, "resolution_setup") != changes.changed.end());
    QVERIFY(std::ranges::find(changes.changed, "private_driver_shader_cache") !=
            changes.changed.end());

    settings->resolution_setup.SetValue(original_resolution);
    settings->private_driver_shader_cache.SetValue(
        !settings->private_driver_shader_cache.GetValue());
    QVERIFY(Settings::CompareSettings(before, Settings::CaptureSettings({&settings->linkage}))
                .Empty());
}

void SettingsRestartUiTest::restartPromptShowsEmulatorRestartAndAccepts() {
    Settings::RestartChanges changes;
    changes.emulator_restart = true;
    changes.changed.push_back("private_driver_shader_cache");

    const PromptObservation observation =
        DrivePrompt(changes, false, QStringLiteral("restartNowButton"),
                    QStringLiteral("restart-prompt-emulator.png"));
    QCOMPARE(observation.found, true);
    QCOMPARE(observation.object_name, QStringLiteral("restartRequiredDialog"));
    QCOMPARE(observation.title, QStringLiteral("Restart Required"));
    QVERIFY(observation.text.contains(QStringLiteral("Restart Eglantine now?")));
    QVERIFY(observation.buttons.contains(QStringLiteral("Restart Now")));
    QVERIFY(observation.buttons.contains(QStringLiteral("Later")));
    QCOMPARE(observation.default_button_object, QStringLiteral("restartLaterButton"));
    QCOMPARE(observation.clicked_button_object, QStringLiteral("restartNowButton"));
    QCOMPARE(observation.clicked, true);
    QCOMPARE(observation.result, QStringLiteral("Emulator"));

    Settings::RestartChanges no_changes;
    QCOMPARE(ConfigurationShared::AskRestart(nullptr, no_changes, true),
             ConfigurationShared::RestartChoice::Later);
}

void SettingsRestartUiTest::restartPromptDefaultsToLaterOnEscape() {
    Settings::RestartChanges changes;
    changes.emulator_restart = true;
    changes.changed.push_back("private_driver_shader_cache");

    const PromptObservation observation =
        DrivePrompt(changes, false, QStringLiteral("restartLaterButton"),
                    QStringLiteral("restart-prompt-later.png"), true);
    QCOMPARE(observation.found, true);
    QCOMPARE(observation.default_button_object, QStringLiteral("restartLaterButton"));
    QCOMPARE(observation.clicked, false);
    QCOMPARE(observation.result, QStringLiteral("Later"));
}

void SettingsRestartUiTest::gameRestartPromptIsSuppressedWithoutRunningGame() {
    Settings::RestartChanges changes;
    changes.game_restart = true;
    changes.changed.push_back("resolution_setup");

    QCOMPARE(ConfigurationShared::AskRestart(nullptr, changes, false),
             ConfigurationShared::RestartChoice::Later);
    QCOMPARE(FindVisibleMessageBox(), nullptr);
}

void SettingsRestartUiTest::gameRestartPromptReturnsGameWhenRunning() {
    Settings::RestartChanges changes;
    changes.game_restart = true;
    changes.changed.push_back("resolution_setup");

    const PromptObservation observation =
        DrivePrompt(changes, true, QStringLiteral("restartNowButton"),
                    QStringLiteral("restart-prompt-game.png"));
    QCOMPARE(observation.found, true);
    QVERIFY(observation.text.contains(QStringLiteral("Restart the game now?")));
    QVERIFY(observation.buttons.contains(QStringLiteral("Restart Now")));
    QCOMPARE(observation.default_button_object, QStringLiteral("restartLaterButton"));
    QCOMPARE(observation.clicked_button_object, QStringLiteral("restartNowButton"));
    QCOMPARE(observation.result, QStringLiteral("Game"));
}

void SettingsRestartUiTest::emulatorRestartPromptWarnsWhenGameRunning() {
    Settings::RestartChanges changes;
    changes.emulator_restart = true;
    changes.game_restart = true;
    changes.changed.push_back("private_driver_shader_cache");

    const PromptObservation observation =
        DrivePrompt(changes, true, QStringLiteral("restartLaterButton"),
                    QStringLiteral("restart-prompt-emulator-running.png"));
    QCOMPARE(observation.found, true);
    QVERIFY(observation.text.contains(QStringLiteral("Restart Eglantine now?")));
    QVERIFY(observation.text.contains(
        QStringLiteral("Restarting Eglantine stops the running game.")));
    QCOMPARE(observation.clicked_button_object, QStringLiteral("restartLaterButton"));
    QCOMPARE(observation.result, QStringLiteral("Later"));
}

void SettingsRestartUiTest::configSavePersistsChangedSetting() {
    auto config = std::make_unique<QtConfig>();
    const bool original = Settings::values.private_driver_shader_cache.GetValue();
    Settings::values.private_driver_shader_cache.SetValue(!original);
    config->SaveAllValues();

    const std::string path = config->GetConfigFilePath();
    QFile file{QString::fromStdString(path)};
    QVERIFY2(file.open(QIODevice::ReadOnly | QIODevice::Text),
             qPrintable(QString::fromStdString(path)));
    const QByteArray contents = file.readAll();
    const QByteArray expected = original ? QByteArrayLiteral("false") : QByteArrayLiteral("true");
    QVERIFY(contents.contains("private_driver_shader_cache"));
    QVERIFY(contents.contains(expected));

    const QString evidence_directory = EvidenceDir();
    if (!evidence_directory.isEmpty()) {
        QDir{}.mkpath(evidence_directory);
        const QString evidence_path = evidence_directory + QStringLiteral("/qt-config.ini");
        QFile::remove(evidence_path);
        QVERIFY(QFile::copy(QString::fromStdString(path), evidence_path));
        AppendEvidence(QStringLiteral("restart-prompt.txt"),
                       QStringLiteral("config_path=%1\nconfig_copy=%2\nsaved_value=%3\n\n")
                           .arg(QString::fromStdString(path), evidence_path,
                                QString::fromLatin1(expected)));
    }

    Settings::values.private_driver_shader_cache.SetValue(original);
}

int main(int argc, char** argv) {
    QTemporaryDir scratch;
    if (!scratch.isValid()) {
        return 1;
    }
    qputenv("XDG_CONFIG_HOME", (scratch.path() + QStringLiteral("/config")).toUtf8());
    qputenv("XDG_DATA_HOME", (scratch.path() + QStringLiteral("/data")).toUtf8());
    qputenv("XDG_CACHE_HOME", (scratch.path() + QStringLiteral("/cache")).toUtf8());
    qputenv("HOME", scratch.path().toUtf8());
    if (qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM")) {
        qputenv("QT_QPA_PLATFORM", "offscreen");
    }
    std::error_code error;
    std::filesystem::current_path(scratch.path().toStdString(), error);
    Common::FS::CreateEdenPaths();

    QApplication app{argc, argv};
    SettingsRestartUiTest test;
    return QTest::qExec(&test, argc, argv);
}
