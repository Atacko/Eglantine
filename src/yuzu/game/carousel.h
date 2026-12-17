// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <QElapsedTimer>
#include <QListView>
#include <QPersistentModelIndex>
#include <QPixmap>
#include <QString>

#include <array>
#include <vector>

#include "common/common_types.h"

class GameListModel;
class FlatGameList;
class QLabel;
class QPushButton;
class QTimer;
class QToolButton;
class QVariantAnimation;

class GameCarousel : public QListView {
    Q_OBJECT

public:
    explicit GameCarousel(QWidget* parent = nullptr);

    void SetModel(GameListModel* source, FlatGameList* model);
    void ApplyFilter(const QString& edit_filter_text, QAbstractItemModel* model);
    void UpdateIconSize();

    u64 CenteredProgramId() const;

    QModelIndex indexAt(const QPoint& point) const override;
    QRect visualRect(const QModelIndex& index) const override;
    bool isIndexHidden(const QModelIndex& index) const override;

protected:
    void paintEvent(QPaintEvent* event) override;
    void scrollTo(const QModelIndex& index, ScrollHint hint) override;
    QModelIndex moveCursor(CursorAction cursorAction, Qt::KeyboardModifiers modifiers) override;
    void setSelection(const QRect& rect, QItemSelectionModel::SelectionFlags command) override;
    QRegion visualRegionForSelection(const QItemSelection& selection) const override;
    void wheelEvent(QWheelEvent* event) override;
    void currentChanged(const QModelIndex& current, const QModelIndex& previous) override;
    void updateGeometries() override;
    void scrollContentsBy(int dx, int dy) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;
    bool viewportEvent(QEvent* event) override;
    void changeEvent(QEvent* event) override;

private:
    int PositionOf(int row) const;
    int CurrentPosition() const;
    void MoveTo(int position, int duration_ms = -1);
    void Bounce(int direction);
    void UpdateHover(const QPoint& pos);
    void SyncPager();
    void Step(int direction);
    void RetranslatePager();
    void RefreshPagerPalette();
    void Announce();
    void ScheduleRelayout();

    QString m_filter_text;
    std::vector<int> m_visible;
    qreal m_position = 0.0;
    QVariantAnimation* m_position_anim = nullptr;
    int m_pending_center = -1;
    bool m_relayout_queued = false;
    QString m_restore_path;
    bool m_populating = false;
    QTimer* m_loading_timer = nullptr;
    QElapsedTimer m_loading_clock;
    QVariantAnimation* m_reveal_anim = nullptr;
    qreal m_reveal_opacity = 1.0;
    int m_wheel_accum = 0;

    bool m_pressed = false;
    bool m_dragging = false;
    bool m_caught = false;
    QPoint m_press_pos;
    int m_grab_position = 0;
    qreal m_grab_x = 0.0;
    QPersistentModelIndex m_press_index;
    QPersistentModelIndex m_last_click_index;
    bool m_last_click_center = false;
    QTimer* m_settle_timer = nullptr;
    QElapsedTimer m_drag_clock;
    struct DragSample {
        qint64 ms;
        qreal position;
    };
    std::vector<DragSample> m_drag_samples;
    int m_hover_position = -1;

    QWidget* m_pager = nullptr;
    QWidget* m_pager_left = nullptr;
    QWidget* m_pager_right = nullptr;
    QLabel* m_play_time = nullptr;
    QToolButton* m_prev = nullptr;
    QLabel* m_count = nullptr;
    QToolButton* m_next = nullptr;
    QPushButton* m_play = nullptr;

signals:
    void CenteredGameChanged(u64 program_id);
    void FilterResultReady(int visible, int total);
    void LaunchRequested(const QModelIndex& index);
    void BackgroundClicked();
};
