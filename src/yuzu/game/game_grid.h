// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <QListView>
#include <QElapsedTimer>
#include <QHash>
#include <QPersistentModelIndex>
#include <QString>
#include <QTimer>
#include <QVariantAnimation>

class GameCard;
class GameListModel;
class FlatGameList;

class GameGrid : public QListView {
    Q_OBJECT

public:
    explicit GameGrid(QWidget* parent = nullptr);

    void SetModel(GameListModel* source, FlatGameList* model);
    void ApplyFilter(const QString& edit_filter_text, QAbstractItemModel* model,
                     bool animate = false);
    void UpdateIconSize();
    void CaptureCardPositions();
    void AnimateCardPositions();

    QModelIndex indexAt(const QPoint& point) const override;

private:
    QVector<QPersistentModelIndex> VisibleCards() const;
    void paintEvent(QPaintEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    struct CardMotion {
        QPersistentModelIndex index;
        QRect from;
        QRect to;
    };
    QVector<CardMotion> motions;
    QVariantAnimation motion;
    QElapsedTimer appearance_clock;
    QTimer appearance_timer;
    QHash<QPersistentModelIndex, qint64> appearance_times;
    bool populating = false;
    QString filter_text;
    int grid_columns = 0;
    GameCard* m_gameCard = nullptr;
};
