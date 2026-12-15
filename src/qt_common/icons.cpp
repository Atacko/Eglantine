// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#include "qt_common/icons.h"

#include <utility>

#include <QFile>
#include <QGuiApplication>
#include <QIconEngine>
#include <QImageReader>
#include <QPainter>
#include <QPalette>
#include <QPixmapCache>

namespace QtCommon::Icons {
namespace {

QString ResourcePath(const QString& name) {
    return QStringLiteral(":/ui/icons/") + name + QStringLiteral(".png");
}

QColor ResolveColor(QIcon::Mode mode, const QColor& fixed) {
    QColor color = fixed;
    if (!color.isValid()) {
        const QPalette& palette = QGuiApplication::palette();
        switch (mode) {
        case QIcon::Disabled:
            color = palette.color(QPalette::Disabled, QPalette::Text);
            break;
        case QIcon::Selected:
            color = palette.color(QPalette::HighlightedText);
            break;
        default:
            color = palette.color(QPalette::Text);
            break;
        }
    }
    if (mode == QIcon::Disabled) {
        color.setAlphaF(color.alphaF() * 0.45f);
    }
    return color;
}

QPixmap Render(const QString& name, int pixels, const QColor& color) {
    if (pixels <= 0) {
        return {};
    }

    const QString key = QStringLiteral("eglantine-icon-%1-%2-%3")
                            .arg(name)
                            .arg(color.rgba())
                            .arg(pixels);
    QPixmap cached;
    if (QPixmapCache::find(key, &cached)) {
        return cached;
    }

    QImageReader reader(ResourcePath(name));
    if (!reader.canRead()) {
        return {};
    }
    reader.setScaledSize(QSize(pixels, pixels));
    const QImage image = reader.read();
    if (image.isNull()) {
        return {};
    }

    QPixmap pixmap(pixels, pixels);
    pixmap.fill(Qt::transparent);
    {
        QPainter painter(&pixmap);
        painter.drawImage(0, 0, image);
        painter.setCompositionMode(QPainter::CompositionMode_SourceIn);
        painter.fillRect(pixmap.rect(), color);
    }
    QPixmapCache::insert(key, pixmap);
    return pixmap;
}

class LucideIconEngine final : public QIconEngine {
public:
    LucideIconEngine(QString name, QColor color) : name{std::move(name)}, color{color} {}

    void paint(QPainter* painter, const QRect& rect, QIcon::Mode mode, QIcon::State) override {
        const qreal dpr = painter->device() ? painter->device()->devicePixelRatioF() : 1.0;
        const int pixels = qRound(qMin(rect.width(), rect.height()) * dpr);
        const QPixmap pixmap = Render(name, pixels, ResolveColor(mode, color));
        if (pixmap.isNull()) {
            return;
        }
        QPixmap scaled = pixmap;
        scaled.setDevicePixelRatio(dpr);
        painter->drawPixmap(rect.topLeft(), scaled);
    }

    QPixmap pixmap(const QSize& size, QIcon::Mode mode, QIcon::State) override {
        return Render(name, qMin(size.width(), size.height()), ResolveColor(mode, color));
    }

    QPixmap scaledPixmap(const QSize& size, QIcon::Mode mode, QIcon::State,
                         qreal scale) override {
        const int pixels = qRound(qMin(size.width(), size.height()) * scale);
        QPixmap pixmap = Render(name, pixels, ResolveColor(mode, color));
        pixmap.setDevicePixelRatio(scale);
        return pixmap;
    }

    QIconEngine* clone() const override {
        return new LucideIconEngine(name, color);
    }

    QString key() const override {
        return QStringLiteral("eglantine:") + name + QLatin1Char(':') +
               color.name(QColor::HexArgb);
    }

    QSize actualSize(const QSize& size, QIcon::Mode, QIcon::State) override {
        return size;
    }

    bool isNull() override {
        return !QFile::exists(ResourcePath(name));
    }

private:
    QString name;
    QColor color;
};

} // namespace

QIcon Get(const QString& name) {
    return Get(name, {});
}

QIcon Get(const QString& name, const QColor& color) {
    return QIcon(new LucideIconEngine(name, color));
}

QPixmap Pixmap(const QString& name, int size, const QColor& color) {
    const qreal dpr = qApp ? qApp->devicePixelRatio() : 1.0;
    QPixmap pixmap = Render(name, qRound(size * dpr), ResolveColor(QIcon::Normal, color));
    pixmap.setDevicePixelRatio(dpr);
    return pixmap;
}

} // namespace QtCommon::Icons
