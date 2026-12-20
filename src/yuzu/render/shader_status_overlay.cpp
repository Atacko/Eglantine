// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#include <algorithm>

#include <QFontDatabase>
#include <QGuiApplication>
#include <QPainter>

#include "yuzu/render/game_overlay_surface.h"
#include "yuzu/render/shader_status_overlay.h"

namespace {
constexpr int Margin = 12;
constexpr int PaddingX = 10;
constexpr int PaddingY = 6;
constexpr int PanelGap = 8;
}

ShaderStatusOverlay::ShaderStatusOverlay(QWidget* render_window_)
    : QWidget(render_window_), render_window{render_window_},
      embedded{QGuiApplication::platformName().startsWith(QStringLiteral("wayland"))} {
    if (!embedded) {
        setWindowFlags(Qt::Tool | Qt::FramelessWindowHint | Qt::WindowDoesNotAcceptFocus);
        setAttribute(Qt::WA_TranslucentBackground);
        setAttribute(Qt::WA_ShowWithoutActivating);
    }
    auto overlay_font = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    overlay_font.setPixelSize(13);
    setFont(overlay_font);
}

ShaderStatusOverlay::~ShaderStatusOverlay() {
    delete surface.data();
}

void ShaderStatusOverlay::SetStatus(const QString& status, const QRect& performance_geometry) {
    QWidget* const top = render_window->window();
    QWindow* const parent_window = top->windowHandle();
    if (status.isEmpty() || !render_window->isVisible() || top->isMinimized() ||
        (embedded && (!parent_window || !GameOverlaySurface::IsGameSurfaceExposed(*render_window)))) {
        delete surface.data();
        hide();
        return;
    }

    if (text != status) {
        text = status;
        const auto metrics = fontMetrics();
        resize(metrics.horizontalAdvance(text) + 2 * PaddingX, metrics.height() + 2 * PaddingY);
    }
    const QPoint render_origin = render_window->mapToGlobal(QPoint{});
    const QPoint offset{std::max(0, render_window->width() - width() - Margin),
                        std::max(0, render_window->height() - height() - Margin)};
    QRect panel{render_origin + offset, size()};
    if (panel.intersects(performance_geometry)) {
        const int above = performance_geometry.top() - height() - PanelGap;
        if (above >= render_origin.y()) {
            panel.moveTop(above);
        } else {
            const int left = performance_geometry.left() - width() - PanelGap;
            if (left >= render_origin.x()) {
                panel.moveLeft(left);
            }
        }
    }

    if (!embedded) {
        move(panel.topLeft());
        show();
        update();
        return;
    }
    if (surface && surface->parent() != parent_window) {
        delete surface.data();
    }
    if (!surface) {
        surface = new GameOverlaySurface(parent_window, [this](QPainter& painter, const QSize& size) {
            Paint(painter, size);
        });
        surface->setFlag(Qt::WindowDoesNotAcceptFocus);
    }
    surface->setPosition(render_window->mapTo(top, panel.topLeft() - render_origin));
    surface->resize(size());
    surface->show();
    surface->update();
}

bool ShaderStatusOverlay::event(QEvent* event) {
    if (event->type() == QEvent::Enter || event->type() == QEvent::Leave) {
        update();
    }
    return QWidget::event(event);
}

void ShaderStatusOverlay::paintEvent(QPaintEvent*) {
    QPainter painter(this);
    PrepareGameOverlayPaint(painter, size(), underMouse());
    Paint(painter, size());
}

void ShaderStatusOverlay::Paint(QPainter& painter, const QSize& panel_size) const {
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(Qt::NoPen);
    painter.setBrush(QColor{10, 12, 16, 218});
    painter.drawRoundedRect(QRect(QPoint(), panel_size), 6, 6);
    painter.setFont(font());
    painter.setPen(QColor{236, 238, 242});
    painter.drawText(QRect(QPoint(), panel_size).adjusted(PaddingX, 0, -PaddingX, 0),
                     Qt::AlignVCenter | Qt::AlignLeft, text);
}
