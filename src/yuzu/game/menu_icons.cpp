// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#include <cmath>
#include <numbers>

#include <QApplication>
#include <QPainter>
#include <QPainterPath>
#include <QPalette>
#include <QPixmap>
#include <QPolygonF>

#include "yuzu/game/menu_icons.h"

namespace MenuIcons {
namespace {

constexpr int Grid = 20;
constexpr int IconSize = 16;
constexpr qreal StrokeWidth = 1.7;

QPolygonF Star() {
    QPolygonF polygon;
    for (int i = 0; i < 10; ++i) {
        const qreal radius = i % 2 == 0 ? 8.5 : 3.6;
        const qreal angle = -std::numbers::pi / 2 + i * std::numbers::pi / 5;
        polygon << QPointF(10 + radius * std::cos(angle), 10.6 + radius * std::sin(angle));
    }
    return polygon;
}

QPainterPath Sparkle(qreal cx, qreal cy, qreal radius) {
    const qreal waist = radius * 0.16;
    QPainterPath path;
    path.moveTo(cx, cy - radius);
    path.quadTo(cx + waist, cy - waist, cx + radius, cy);
    path.quadTo(cx + waist, cy + waist, cx, cy + radius);
    path.quadTo(cx - waist, cy + waist, cx - radius, cy);
    path.quadTo(cx - waist, cy - waist, cx, cy - radius);
    return path;
}

void DrawGlyph(QPainter& p, Glyph glyph, const QColor& color) {
    p.setRenderHint(QPainter::Antialiasing);
    p.scale(IconSize / qreal{Grid}, IconSize / qreal{Grid});

    const QPen stroke{color, StrokeWidth, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin};
    const auto outline = [&] {
        p.setPen(stroke);
        p.setBrush(Qt::NoBrush);
    };
    const auto filled = [&] {
        p.setPen(Qt::NoPen);
        p.setBrush(color);
    };

    switch (glyph) {
    case Glyph::StarOutline:
        outline();
        p.drawPolygon(Star());
        break;
    case Glyph::StarFilled:
        filled();
        p.drawPolygon(Star());
        break;
    case Glyph::Play:
        filled();
        p.drawPolygon(QPolygonF{QPointF(6, 3.5), QPointF(6, 16.5), QPointF(16.5, 10)});
        break;
    case Glyph::Configure:
        filled();
        for (int i = 0; i < 3; ++i) {
            const qreal y = 4.5 + i * 5.5;
            const qreal knob = i == 1 ? 13 : (i == 0 ? 6.5 : 9);
            p.drawRoundedRect(QRectF(2.5, y - 0.9, 15, 1.8), 0.9, 0.9);
            p.drawEllipse(QPointF(knob, y), 2.4, 2.4);
        }
        break;
    case Glyph::Folder: {
        outline();
        QPainterPath path;
        path.moveTo(2.8, 15.6);
        path.lineTo(2.8, 5.6);
        path.lineTo(7.9, 5.6);
        path.lineTo(9.6, 7.6);
        path.lineTo(17.2, 7.6);
        path.lineTo(17.2, 15.6);
        path.closeSubpath();
        p.drawPath(path);
        break;
    }
    case Glyph::SaveData:
        outline();
        p.drawRoundedRect(QRectF(3.2, 3.2, 13.6, 13.6), 1.8, 1.8);
        filled();
        p.drawRect(QRectF(6.8, 3.4, 6.4, 4.2));
        p.drawRoundedRect(QRectF(6.0, 10.4, 8.0, 6.2), 0.8, 0.8);
        break;
    case Glyph::ModData: {
        filled();
        p.save();
        p.translate(10.5, 9.5);
        p.rotate(45);
        p.drawRoundedRect(QRectF(-1.5, -10.5, 3.0, 8.0), 1.5, 1.5);
        p.drawRoundedRect(QRectF(-2.6, -2.0, 5.2, 3.2), 0.8, 0.8);
        QPainterPath bristles;
        bristles.moveTo(-2.8, 1.9);
        bristles.lineTo(2.8, 1.9);
        bristles.cubicTo(3.2, 5.0, 1.6, 7.6, -0.6, 9.4);
        bristles.cubicTo(-0.2, 7.2, -3.4, 5.6, -2.8, 1.9);
        p.drawPath(bristles);
        p.restore();
        break;
    }
    case Glyph::PipelineCache:
        outline();
        p.drawRoundedRect(QRectF(5.0, 5.0, 10.0, 10.0), 1.8, 1.8);
        filled();
        p.drawRoundedRect(QRectF(8.3, 8.3, 3.4, 3.4), 0.7, 0.7);
        for (int i = 0; i < 3; ++i) {
            const qreal offset = 7.3 + i * 2.7;
            p.drawRoundedRect(QRectF(offset - 0.8, 2.4, 1.6, 2.6), 0.8, 0.8);
            p.drawRoundedRect(QRectF(offset - 0.8, 15.0, 1.6, 2.6), 0.8, 0.8);
            p.drawRoundedRect(QRectF(2.4, offset - 0.8, 2.6, 1.6), 0.8, 0.8);
            p.drawRoundedRect(QRectF(15.0, offset - 0.8, 2.6, 1.6), 0.8, 0.8);
        }
        break;
    case Glyph::Sparkles:
        filled();
        p.drawPath(Sparkle(7.6, 11.2, 6.4));
        p.drawPath(Sparkle(15.4, 5.4, 3.0));
        break;
    case Glyph::Trash:
        outline();
        p.drawLine(QPointF(4.4, 6.2), QPointF(15.6, 6.2));
        p.drawPolyline(QPolygonF{QPointF(8.0, 6.2), QPointF(8.0, 3.8), QPointF(12.0, 3.8),
                                 QPointF(12.0, 6.2)});
        p.drawPolyline(QPolygonF{QPointF(5.8, 6.2), QPointF(6.8, 16.4), QPointF(13.2, 16.4),
                                 QPointF(14.2, 6.2)});
        p.drawLine(QPointF(8.8, 9.0), QPointF(8.8, 13.6));
        p.drawLine(QPointF(11.2, 9.0), QPointF(11.2, 13.6));
        break;
    case Glyph::Clock:
        outline();
        p.drawEllipse(QPointF(10, 10), 7.0, 7.0);
        p.drawPolyline(QPolygonF{QPointF(10, 5.8), QPointF(10, 10), QPointF(13.4, 11.8)});
        break;
    case Glyph::Dump:
        outline();
        p.drawLine(QPointF(10, 3.2), QPointF(10, 12.2));
        p.drawPolyline(QPolygonF{QPointF(6.4, 8.8), QPointF(10, 12.4), QPointF(13.6, 8.8)});
        p.drawPolyline(QPolygonF{QPointF(4.0, 14.4), QPointF(4.0, 16.4), QPointF(16.0, 16.4),
                                 QPointF(16.0, 14.4)});
        break;
    case Glyph::Verify: {
        outline();
        QPainterPath shield;
        shield.moveTo(10, 2.9);
        shield.lineTo(16.2, 5.3);
        shield.lineTo(16.2, 9.8);
        shield.cubicTo(16.2, 13.4, 13.8, 15.9, 10, 17.2);
        shield.cubicTo(6.2, 15.9, 3.8, 13.4, 3.8, 9.8);
        shield.lineTo(3.8, 5.3);
        shield.closeSubpath();
        p.drawPath(shield);
        p.drawPolyline(QPolygonF{QPointF(6.9, 9.9), QPointF(9.2, 12.3), QPointF(13.4, 7.2)});
        break;
    }
    case Glyph::Copy:
        outline();
        p.drawRoundedRect(QRectF(3.4, 7.6, 8.8, 8.8), 1.5, 1.5);
        p.drawPolyline(
            QPolygonF{QPointF(8.4, 3.4), QPointF(16.6, 3.4), QPointF(16.6, 11.6)});
        break;
    case Glyph::Convert:
        outline();
        p.drawLine(QPointF(3.4, 7.2), QPointF(15.0, 7.2));
        p.drawPolyline(QPolygonF{QPointF(12.4, 4.6), QPointF(16.2, 7.2), QPointF(12.4, 9.8)});
        p.drawLine(QPointF(16.6, 12.8), QPointF(5.0, 12.8));
        p.drawPolyline(QPolygonF{QPointF(7.6, 10.2), QPointF(3.8, 12.8), QPointF(7.6, 15.4)});
        break;
    case Glyph::Shortcut: {
        outline();
        QPainterPath bracket;
        bracket.moveTo(9.4, 4.2);
        bracket.lineTo(6.2, 4.2);
        bracket.quadTo(4.2, 4.2, 4.2, 6.2);
        bracket.lineTo(4.2, 13.8);
        bracket.quadTo(4.2, 15.8, 6.2, 15.8);
        bracket.lineTo(13.8, 15.8);
        bracket.quadTo(15.8, 15.8, 15.8, 13.8);
        bracket.lineTo(15.8, 10.6);
        p.drawPath(bracket);
        p.drawLine(QPointF(10.8, 9.2), QPointF(16.0, 4.0));
        p.drawPolyline(
            QPolygonF{QPointF(11.8, 3.8), QPointF(16.2, 3.8), QPointF(16.2, 8.2)});
        break;
    }
    case Glyph::Pencil:
        filled();
        p.save();
        p.translate(10.0, 10.0);
        p.rotate(45);
        p.drawRoundedRect(QRectF(-2.2, -9.4, 4.4, 9.8), 0.9, 0.9);
        p.drawPolygon(
            QPolygonF{QPointF(-2.2, 1.0), QPointF(2.2, 1.0), QPointF(0.0, 5.4)});
        p.restore();
        break;
    case Glyph::Info:
        outline();
        p.drawEllipse(QPointF(10, 10), 7.0, 7.0);
        filled();
        p.drawEllipse(QPointF(10, 6.6), 1.1, 1.1);
        outline();
        p.drawLine(QPointF(10, 9.4), QPointF(10, 13.6));
        break;
    case Glyph::Archive: {
        outline();
        p.drawRoundedRect(QRectF(3.2, 4.6, 13.6, 3.6), 1.0, 1.0);
        QPainterPath body;
        body.moveTo(4.4, 8.2);
        body.lineTo(4.4, 14.0);
        body.quadTo(4.4, 15.8, 6.2, 15.8);
        body.lineTo(13.8, 15.8);
        body.quadTo(15.6, 15.8, 15.6, 14.0);
        body.lineTo(15.6, 8.2);
        p.drawPath(body);
        p.drawLine(QPointF(8.2, 11.2), QPointF(11.8, 11.2));
        break;
    }
    }
}

QPixmap Render(Glyph glyph, const QColor& color, qreal dpr) {
    QPixmap pixmap(QSize(IconSize, IconSize) * dpr);
    pixmap.setDevicePixelRatio(dpr);
    pixmap.fill(Qt::transparent);

    QPainter p(&pixmap);
    DrawGlyph(p, glyph, color);
    return pixmap;
}

}

QIcon Make(Glyph glyph) {
    const QPalette palette = QApplication::palette();
    const QColor ink = palette.color(QPalette::WindowText);
    const QColor selected_ink = palette.color(QPalette::HighlightedText);

    QIcon icon;
    for (const qreal dpr : {1.0, 2.0, 3.0}) {
        const QPixmap normal = Render(glyph, ink, dpr);
        const QPixmap selected = Render(glyph, selected_ink, dpr);
        for (const auto state : {QIcon::Off, QIcon::On}) {
            icon.addPixmap(normal, QIcon::Normal, state);
            icon.addPixmap(normal, QIcon::Active, state);
            icon.addPixmap(selected, QIcon::Selected, state);
        }
    }
    return icon;
}

}
