// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <algorithm>
#include <functional>
#include <utility>

#include <QEvent>
#include <QPainter>
#include <QRasterWindow>
#include <QSurfaceFormat>
#include <QWidget>

inline constexpr qreal GameOverlayHoverOpacity = 0.10;

inline void PrepareGameOverlayPaint(QPainter& painter, const QSize& size, bool hovered) {
    painter.setCompositionMode(QPainter::CompositionMode_Source);
    painter.fillRect(QRect(QPoint(), size), Qt::transparent);
    painter.setCompositionMode(QPainter::CompositionMode_SourceOver);
    painter.setOpacity(hovered ? GameOverlayHoverOpacity : 1.0);
}

class GameOverlaySurface : public QRasterWindow {
public:
    using PaintOverlay = std::function<void(QPainter&, const QSize&)>;

    GameOverlaySurface(QWindow* parent, PaintOverlay paint_overlay)
        : QRasterWindow(parent), paint{std::move(paint_overlay)} {
        QSurfaceFormat surface_format = format();
        surface_format.setAlphaBufferSize(8);
        setFormat(surface_format);
    }

    static bool IsGameSurfaceExposed(const QWidget& render_window) {
        const auto children = render_window.findChildren<QWidget*>(Qt::FindDirectChildrenOnly);
        return std::ranges::any_of(children, [](const QWidget* child) {
            return child->windowHandle() && child->windowHandle()->isExposed();
        });
    }

protected:
    bool event(QEvent* event) override {
        if (event->type() == QEvent::Enter || event->type() == QEvent::Leave) {
            hovered = event->type() == QEvent::Enter;
            update();
        }
        return QRasterWindow::event(event);
    }

    void paintEvent(QPaintEvent*) override {
        QPainter painter(this);
        PrepareGameOverlayPaint(painter, size(), hovered);
        paint(painter, size());
    }

private:
    PaintOverlay paint;
    bool hovered = false;
};
