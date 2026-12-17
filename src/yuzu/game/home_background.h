// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <QColor>
#include <QImage>
#include <QObject>
#include <QPixmap>
#include <QString>

#include "common/common_types.h"

class QMovie;
class QPainter;
class QRect;
class QSize;

#if YUZU_USE_QT_MULTIMEDIA
class QMediaPlayer;
class QVideoSink;
#endif

class HomeBackground : public QObject {
    Q_OBJECT

public:
    enum class Kind : int { Picture, Solid, Gradient };

    explicit HomeBackground(QObject* parent = nullptr);
    ~HomeBackground() override;

    bool SetSource(const QString& path);
    void SetSolid(const QColor& color);
    void SetGradient(const QColor& start, const QColor& end);
    const QString& Source() const {
        return source;
    }
    Kind GetKind() const {
        return kind;
    }
    const QColor& Color() const {
        return color;
    }
    const QColor& Color2() const {
        return color2;
    }
    bool IsEmpty() const {
        return kind == Kind::Picture && frame.isNull();
    }
    const QImage& Frame() const {
        return frame;
    }

    void SetActive(bool active);

    static bool IsVideo(const QString& path);
    static bool CanLoad(const QString& path);
    static QString FileDialogFilter();
    static QImage LoadThumbnail(const QString& path, const QSize& size);
    static void PaintCover(QPainter& painter, const QRect& target, const QImage& image);
    static QPixmap ScaledHero(u64 program_id, const QSize& target, qreal dpr);
    static Kind KindFromInt(int value) {
        return value == 1 ? Kind::Solid : value == 2 ? Kind::Gradient : Kind::Picture;
    }
    static QColor ColorFromString(const QString& name);

signals:
    void FrameChanged();

private:
    void Clear();
    void UpdatePlayback();

    Kind kind = Kind::Picture;
    QColor color;
    QColor color2;
    QString source;
    QImage frame;
    bool active = true;

    QMovie* movie = nullptr;
#if YUZU_USE_QT_MULTIMEDIA
    QMediaPlayer* player = nullptr;
    QVideoSink* sink = nullptr;
#endif
};
