// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <functional>
#include <optional>
#include <string>
#include <QFuture>
#include <QFutureWatcher>
#include <QObject>
#include <QTimer>
#include "tester_build_launcher.h"

class QWidget;

class TesterBuildMonitor : public QObject {
    Q_OBJECT

public:
    TesterBuildMonitor(std::function<bool()> game_running, QWidget* window);

    void Start();

    void CheckNow();

private:
    void Check(bool manual);
    void OnResult();
    void OfferBuild(const QString& name);

    std::function<bool()> m_game_running;
    QWidget* m_window;
    QTimer m_timer;
    QFuture<TesterLauncher::RemoteResult> m_future;
    QFutureWatcher<TesterLauncher::RemoteResult> m_watcher;
    bool m_running{};
    bool m_manual{};
    std::optional<TesterBuild::Source> m_source;
    std::string m_offered_sha;
};
