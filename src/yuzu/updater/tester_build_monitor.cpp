// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#include <QMessageBox>
#include <QPushButton>
#include <QtConcurrent>
#include "common/logging.h"
#include "qt_common/config/uisettings.h"
#include "tester_build_monitor.h"

namespace {
constexpr int CheckIntervalMilliseconds = 30 * 60 * 1000;
}

TesterBuildMonitor::TesterBuildMonitor(std::function<bool()> game_running, QWidget* window)
    : QObject(window), m_game_running(std::move(game_running)), m_window(window) {
    connect(&m_watcher, &QFutureWatcher<TesterLauncher::RemoteResult>::finished, this,
            &TesterBuildMonitor::OnResult);
    m_timer.setInterval(CheckIntervalMilliseconds);
    connect(&m_timer, &QTimer::timeout, this, [this] { Check(false); });
}

void TesterBuildMonitor::Start() {
    Check(false);
    m_timer.start();
}

void TesterBuildMonitor::CheckNow() {
    Check(true);
}

void TesterBuildMonitor::Check(bool manual) {
    if (m_running) {
        m_manual |= manual;
        return;
    }
    if (!manual && (!UISettings::values.check_for_updates.GetValue() || m_game_running())) {
        return;
    }
    const auto state = TesterBuild::LoadState(TesterLauncher::StateFile());
    if (!state.source) {
        if (manual) {
            QMessageBox::information(m_window, tr("Check for Updates"),
                                     tr("No branch or pull request is being followed."));
        }
        return;
    }
    LOG_INFO(Frontend, "Tester build: checking {} for a new commit",
             state.source->DisplayName());
    m_running = true;
    m_manual = manual;
    m_source = state.source;
    m_future = QtConcurrent::run(
        [source = *state.source] { return TesterLauncher::FetchRemote(source); });
    m_watcher.setFuture(m_future);
}

void TesterBuildMonitor::OnResult() {
    const bool manual = std::exchange(m_manual, false);
    m_running = false;
    const auto result = m_future.result();
    const auto title = tr("Check for Updates");

    const auto state = TesterBuild::LoadState(TesterLauncher::StateFile());
    if (state.source != m_source) {
        Check(manual);
        return;
    }
    if (!result.info) {
        LOG_WARNING(Frontend, "Tester build: could not read {} from GitHub (HTTP {})",
                    state.source->DisplayName(), result.status);
        if (manual) {
            QMessageBox::warning(
                m_window, title,
                result.status != 0
                    ? tr("GitHub answered with HTTP error %1. Please try again later.")
                          .arg(result.status)
                    : tr("Could not reach GitHub. Check your internet connection and try again."));
        }
        return;
    }
    const auto name = QString::fromStdString(state.source->DisplayName());
    const auto current = TesterLauncher::CurrentCommit(state);
    LOG_INFO(Frontend, "Tester build: {} is at {}, this build is {}", state.source->DisplayName(),
             result.info->sha, current.value_or("unknown"));
    if (!current) {
        if (manual) {
            QMessageBox::information(m_window, title,
                                     tr("No experimental build of %1 is installed yet.").arg(name));
        }
        return;
    }
    if (result.info->sha == *current) {
        if (manual) {
            QMessageBox::information(
                m_window, title,
                tr("%1 is up to date (%2).")
                    .arg(name, QString::fromStdString(TesterBuild::ShortSha(*current))));
        }
        return;
    }
    if (manual || result.info->sha != m_offered_sha) {
        m_offered_sha = result.info->sha;
        OfferBuild(name);
    }
}

void TesterBuildMonitor::OfferBuild(const QString& name) {
    auto* box = new QMessageBox(QMessageBox::Question, tr("Experimental build"),
                                tr("%1 has a new commit. Build it now?").arg(name), {}, m_window);
    box->setAttribute(Qt::WA_DeleteOnClose);
    auto* build = box->addButton(tr("Build"), QMessageBox::AcceptRole);
    box->addButton(tr("Later"), QMessageBox::RejectRole);
    connect(build, &QPushButton::clicked, this, [] {
        const auto state = TesterBuild::LoadState(TesterLauncher::StateFile());
        TesterLauncher::StartBuilder(TesterLauncher::BuilderExe(state), false);
    });
    box->setModal(false);
    box->show();
}
