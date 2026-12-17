// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <functional>
#include <QPixmap>
#include <QRectF>
#include <QSizeF>
#include <QStyledItemDelegate>

class GameCard : public QStyledItemDelegate {
    Q_OBJECT
public:
    explicit GameCard(QObject* parent = nullptr);

    static QPixmap PlatformBorderPixmap(bool is_switch2, int size, qreal dpr);

    static constexpr qreal CartridgeAspect = 232.0 / 324.0;
    static constexpr QSizeF CartridgeBase{232.0, 324.0};
    static constexpr QRectF CartridgeLabel{32.6, 39.5, 166.0, 234.0};
    static constexpr QRectF CartridgeBody{13.0, 8.0, 205.0, 297.0};
    static constexpr qreal CartridgeBodyRadius = 18.0;

    static QPixmap CartridgePixmap(int height_px, qreal dpr);
    static QRectF CartridgeLabelRect(const QRectF& cartridge_rect);
    static QRectF CartridgeBodyRect(const QRectF& cartridge_rect);
    static void DrawCoverCropped(QPainter& painter, const QPixmap& pixmap, const QRectF& target);

    void paint(QPainter* painter, const QStyleOptionViewItem& option,
               const QModelIndex& index) const override;

    bool suppress_paint = false;
    std::function<qreal(const QModelIndex&)> appearance_opacity;

    QRect getCardRect(const QStyleOptionViewItem &option, const QModelIndex &index) const;

    bool hitTest(const QPoint& point, const QModelIndex& index,
                 const QWidget* widget, const QRect& cellRect) const;

    QSize sizeHint(const QStyleOptionViewItem& option, const QModelIndex& index) const override;
    void setSize(const QSize& newSize, const QSize& contentSize, const int padding, const int columns);

    static constexpr int cardMargin = 8;

private:

    QSize m_size;
    QSize m_contentSize;
    int m_padding;
    int m_columns;
};
