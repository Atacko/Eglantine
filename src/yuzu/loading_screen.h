// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2019 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <chrono>
#include <memory>
#include <QString>
#include <QWidget>
#include <QtGlobal>

#if !QT_CONFIG(movie)
#define YUZU_QT_MOVIE_MISSING 1
#endif

namespace Loader {
class AppLoader;
}

namespace VideoCore {
enum class LoadCallbackStage;
}

class QBuffer;
class QByteArray;
class QGraphicsOpacityEffect;
class QLabel;
class QMovie;
class QPropertyAnimation;
class LoadingProgressBar;
class LoadingBackdrop;

class LoadingScreen : public QWidget {
    Q_OBJECT

public:
    explicit LoadingScreen(QWidget* parent = nullptr);

    ~LoadingScreen();

    void Prepare(Loader::AppLoader& loader);

    void Clear();

    void OnLoadProgress(VideoCore::LoadCallbackStage stage, std::size_t value, std::size_t total);

    void OnLoadComplete();

signals:
    void LoadProgress(VideoCore::LoadCallbackStage stage, std::size_t value, std::size_t total);
    void Hidden();

protected:
    void paintEvent(QPaintEvent* event) override;
    void changeEvent(QEvent* event) override;

private:
    using Clock = std::chrono::steady_clock;

    void ApplyPalette();
    void ShowBusy(const QString& text);
    void UpdateBuildText(std::size_t value, std::size_t total, Clock::time_point now);
    QString FormatRemaining(std::chrono::seconds remaining) const;

#ifndef YUZU_QT_MOVIE_MISSING
    std::unique_ptr<QMovie> animation;
    std::unique_ptr<QBuffer> backing_buf;
    std::unique_ptr<QByteArray> backing_mem;
#endif

    LoadingBackdrop* fade_parent = nullptr;
    QLabel* logo = nullptr;
    QLabel* icon = nullptr;
    QLabel* title = nullptr;
    QLabel* stage_label = nullptr;
    LoadingProgressBar* progress_bar = nullptr;
    QLabel* detail = nullptr;
    QLabel* banner = nullptr;

    QGraphicsOpacityEffect* opacity_effect = nullptr;
    std::unique_ptr<QPropertyAnimation> fadeout_animation;

    VideoCore::LoadCallbackStage previous_stage;

    Clock::time_point build_start;
    Clock::time_point last_sample_time;
    Clock::time_point last_text_update;
    std::size_t last_sample_value = 0;
    double pipelines_per_second = 0.0;
};

#if QT_VERSION < QT_VERSION_CHECK(6, 0, 0)
Q_DECLARE_METATYPE(VideoCore::LoadCallbackStage);
#endif
