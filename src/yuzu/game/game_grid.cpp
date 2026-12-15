// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#include <cmath>

#include <QFontMetrics>
#include <QScroller>
#include <QScrollerProperties>
#include <QPainter>
#include <QPaintEvent>
#include <QScrollBar>
#include <QResizeEvent>
#include <QHash>
#include <QSet>

#include "qt_common/config/uisettings.h"
#include "qt_common/game_list/model.h"
#include "yuzu/game/common.h"
#include "yuzu/game/game_card.h"
#include "yuzu/game/game_grid.h"
#include "yuzu/game/flat_game_list.h"

namespace {
constexpr int AppearanceDurationMs = 220;

int MinimumCellWidth() {
    const u32 icon_size = UISettings::GameIconSize(Settings::GameListMode::GridView);
    const bool cartridge = UISettings::values.game_icon_borders.GetValue() &&
                           UISettings::values.game_cartridge_kind.GetValue() == 1;
    const int item_width = cartridge ? qRound(icon_size * GameCard::CartridgeAspect) : icon_size;
    const int width_margin = UISettings::values.show_game_name.GetValue() ? 100 : 40;
    const int margin = cartridge ? std::max(40, width_margin - (int(icon_size) - item_width))
                                 : width_margin;
    return item_width + margin;
}
} // namespace

GameGrid::GameGrid(QWidget* parent) : QListView{parent} {
    m_gameCard = new GameCard(this);
    setItemDelegate(m_gameCard);
    m_gameCard->appearance_opacity = [this](const QModelIndex& index) -> qreal {
        const auto it = appearance_times.constFind(index);
        if (it == appearance_times.cend()) {
            return 1.0;
        }
        const qreal progress = std::clamp(
            qreal(appearance_clock.elapsed() - *it) / AppearanceDurationMs, 0.0, 1.0);
        return 1.0 - (1.0 - progress) * (1.0 - progress);
    };
    appearance_timer.setInterval(16);
    connect(&appearance_timer, &QTimer::timeout, this, [this] {
        const qint64 now = appearance_clock.elapsed();
        for (auto it = appearance_times.begin(); it != appearance_times.end();) {
            if (!it.key().isValid() || now - it.value() >= AppearanceDurationMs) {
                it = appearance_times.erase(it);
            } else {
                ++it;
            }
        }
        viewport()->update();
        if (appearance_times.isEmpty()) {
            appearance_timer.stop();
        }
    });

    setViewMode(QListView::ListMode);
    setResizeMode(QListView::Fixed);
    setUniformItemSizes(true);
    setSelectionMode(QAbstractItemView::SingleSelection);
    setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    setHorizontalScrollMode(QAbstractItemView::ScrollPerPixel);

    setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);

    setEditTriggers(QAbstractItemView::NoEditTriggers);
    setContextMenuPolicy(Qt::CustomContextMenu);

    setSpacing(10);
    setWordWrap(true);
    setTextElideMode(Qt::ElideRight);
    setFlow(QListView::LeftToRight);
    setWrapping(true);
    motion.setDuration(180);
    motion.setStartValue(0.0);
    motion.setEndValue(1.0);
    motion.setEasingCurve(QEasingCurve::OutCubic);
    connect(&motion, &QVariantAnimation::valueChanged, viewport(), qOverload<>(&QWidget::update));
    connect(&motion, &QVariantAnimation::finished, viewport(), qOverload<>(&QWidget::update));
    connect(verticalScrollBar(), &QScrollBar::valueChanged, this, [this] { motion.stop(); });
}

QVector<QPersistentModelIndex> GameGrid::VisibleCards() const {
    QVector<QPersistentModelIndex> result;
    QSet<QPersistentModelIndex> seen;
    const QSize cell = gridSize();
    if (!model() || cell.width() <= 0 || cell.height() <= 0) {
        return result;
    }
    const int step_x = std::max(1, cell.width() / 2);
    const int step_y = std::max(1, cell.height() / 2);
    QVector<int> xs{0};
    QVector<int> ys{0};
    for (int x = step_x; x < viewport()->width(); x += step_x) {
        xs.push_back(x);
    }
    for (int y = step_y; y < viewport()->height(); y += step_y) {
        ys.push_back(y);
    }
    xs.push_back(std::max(0, viewport()->width() - 1));
    ys.push_back(std::max(0, viewport()->height() - 1));
    for (const int y : ys) {
        for (const int x : xs) {
            const QPersistentModelIndex index = QListView::indexAt(QPoint(x, y));
            if (index.isValid() && !seen.contains(index)) {
                seen.insert(index);
                result.push_back(index);
            }
        }
    }
    return result;
}

void GameGrid::CaptureCardPositions() {
    QHash<QPersistentModelIndex, QRect> current;
    if (motion.state() == QAbstractAnimation::Running) {
        const qreal progress = motion.currentValue().toReal();
        for (const auto& item : motions) {
            current.insert(item.index, QRect(
                qRound(item.from.x() + (item.to.x() - item.from.x()) * progress),
                qRound(item.from.y() + (item.to.y() - item.from.y()) * progress),
                qRound(item.from.width() + (item.to.width() - item.from.width()) * progress),
                qRound(item.from.height() + (item.to.height() - item.from.height()) * progress)));
        }
    }
    motion.stop();
    motions.clear();
    if (!isVisible() || !model()) {
        return;
    }
    for (const auto& index : VisibleCards()) {
        motions.push_back({index, current.value(index, visualRect(index)), {}});
    }
}

void GameGrid::resizeEvent(QResizeEvent* event) {
    const int available_width = event->size().width() - 2 * frameWidth();
    const int columns = std::max(1, (available_width - 16) / MinimumCellWidth());
    const bool reflow = grid_columns != 0 && columns != grid_columns;
    if (reflow) {
        CaptureCardPositions();
    }
    QListView::resizeEvent(event);
    UpdateIconSize();
    if (reflow) {
        AnimateCardPositions();
    } else if (motion.state() == QAbstractAnimation::Running) {
        QSet<QPersistentModelIndex> captured;
        for (auto& item : motions) {
            if (!item.index.isValid()) {
                continue;
            }
            const QRect target = visualRect(item.index);
            item.from.translate(target.x() - item.to.x(), 0);
            item.from.setWidth(target.width());
            item.to = target;
            captured.insert(item.index);
        }
        for (const auto& index : VisibleCards()) {
            if (!captured.contains(index)) {
                const QRect rect = visualRect(index);
                motions.push_back({index, rect, rect});
            }
        }
        viewport()->update();
    }
}

void GameGrid::AnimateCardPositions() {
    if (motions.isEmpty()) {
        return;
    }
    doItemsLayout();
    motions.removeIf([this](const CardMotion& item) {
        return !item.index.isValid() || isRowHidden(item.index.row());
    });
    bool changed = false;
    QSet<QPersistentModelIndex> captured;
    for (auto& item : motions) {
        if (item.index.isValid()) {
            item.to = visualRect(item.index);
            captured.insert(item.index);
            changed |= item.from != item.to;
        }
    }
    for (const auto& index : VisibleCards()) {
        if (!captured.contains(index)) {
            const QRect rect = visualRect(index);
            motions.push_back({index, rect, rect});
        }
    }
    motions.removeIf([this](const CardMotion& item) {
        return !item.index.isValid() ||
               !item.from.united(item.to).intersects(viewport()->rect());
    });
    if (changed) {
        motion.start();
    } else {
        motions.clear();
    }
}

void GameGrid::paintEvent(QPaintEvent* event) {
    if (motion.state() != QAbstractAnimation::Running) {
        QListView::paintEvent(event);
        return;
    }
    m_gameCard->suppress_paint = true;
    QListView::paintEvent(event);
    m_gameCard->suppress_paint = false;
    QPainter painter(viewport());
    painter.setClipRegion(event->region());
    const qreal progress = motion.currentValue().toReal();
    for (const auto& item : motions) {
        if (!item.index.isValid()) {
            continue;
        }
        const QRect rect(qRound(item.from.x() + (item.to.x() - item.from.x()) * progress),
                         qRound(item.from.y() + (item.to.y() - item.from.y()) * progress),
                         qRound(item.from.width() + (item.to.width() - item.from.width()) * progress),
                         qRound(item.from.height() + (item.to.height() - item.from.height()) * progress));
        if (!rect.intersects(viewport()->rect())) {
            continue;
        }
        QStyleOptionViewItem option;
        initViewItemOption(&option);
        option.rect = rect;
        if (selectionModel()->isSelected(item.index)) {
            option.state |= QStyle::State_Selected;
        }
        m_gameCard->paint(&painter, option, item.index);
    }
}

void GameGrid::mousePressEvent(QMouseEvent* event) {
    motion.stop();
    viewport()->update();
    QListView::mousePressEvent(event);
}

void GameGrid::SetModel(GameListModel* source, FlatGameList* model) {
    QListView::setModel(model);
    const auto clear_appearances = [this] {
        appearance_timer.stop();
        appearance_times.clear();
    };
    connect(model, &QAbstractItemModel::rowsAboutToBeRemoved, this, clear_appearances);
    connect(model, &QAbstractItemModel::modelAboutToBeReset, this, clear_appearances);
    connect(model, &QAbstractItemModel::layoutAboutToBeChanged, this, [this, clear_appearances] {
        clear_appearances();
        CaptureCardPositions();
    });
    connect(model, &QAbstractItemModel::layoutChanged, this, [this, model] {
        ApplyFilter(filter_text, model);
        AnimateCardPositions();
    });
    connect(source, &GameListModel::PopulatingStarted, this, [this] {
        populating = true;
        appearance_timer.stop();
        appearance_times.clear();
        appearance_clock.start();
    });
    connect(source, &GameListModel::PopulatingCompleted, this, [this] { populating = false; });
    connect(model, &QAbstractItemModel::rowsInserted, this,
            [this, model](const QModelIndex& parent, int first, int last) {
                if (!parent.isValid() && !filter_text.isEmpty()) {
                    for (int row = first; row <= last; ++row) {
                        setRowHidden(row, !Yuzu::FilterMatches(filter_text, model->index(row, 0)));
                    }
                }
                if (!populating || !isVisible() || parent != rootIndex()) {
                    return;
                }
                const qint64 now = appearance_clock.elapsed();
                for (int row = first; row <= last; ++row) {
                    appearance_times.insert(model->index(row, 0, parent), now);
                }
                if (!appearance_timer.isActive()) {
                    appearance_timer.start();
                }
                viewport()->update();
            });
    connect(model, &QAbstractItemModel::modelReset, this,
            [this, model] { ApplyFilter(filter_text, model); });
    UpdateIconSize();
}

void GameGrid::ApplyFilter(const QString& edit_filter_text, QAbstractItemModel* model,
                           bool animate) {
    filter_text = edit_filter_text;
    const int row_count = model->rowCount();
    QVector<bool> hidden;
    hidden.reserve(row_count);
    bool changed = false;
    for (int i = 0; i < row_count; ++i) {
        const QModelIndex item = model->index(i, 0);
        const bool hide = item.isValid() && !Yuzu::FilterMatches(edit_filter_text, item);
        hidden.push_back(hide);
        changed |= isRowHidden(i) != hide;
    }
    if (animate && changed) {
        CaptureCardPositions();
    }
    for (int i = 0; i < row_count; ++i) {
        if (isRowHidden(i) != hidden[i]) {
            setRowHidden(i, hidden[i]);
        }
    }
    if (animate && changed) {
        AnimateCardPositions();
    }
}

void GameGrid::UpdateIconSize() {
    const u32 icon_size = UISettings::GameIconSize(Settings::GameListMode::GridView);

    int heightMargin = 0;

    if (UISettings::values.show_game_name) {
        // Room for the card's margins and two title lines, in the font GameCard draws them in.
        QFont title_font = font();
        title_font.setBold(true);
        title_font.setPixelSize(
            static_cast<int>(std::max(11.0, std::sqrt(static_cast<double>(icon_size)))));
        const QFontMetrics title_metrics(title_font);
        heightMargin = 4 * GameCard::cardMargin + title_metrics.lineSpacing() +
                       title_metrics.height() + 4;
    } else {
        heightMargin = 24;
    }

    const int view_width = viewport()->width();

    const int min_item_width = MinimumCellWidth();

    const int columns = std::max(1, (view_width - 16) / min_item_width);
    grid_columns = columns;
    const int stretched_width = std::max(1, (view_width - 16) / columns);

    QSize grid_size(stretched_width, icon_size + heightMargin);
    if (gridSize() != grid_size) {
        m_gameCard->setSize(grid_size, grid_size, stretched_width - min_item_width, columns);
        setGridSize(grid_size);
    }
}

QModelIndex GameGrid::indexAt(const QPoint& point) const {
    QModelIndex index = QListView::indexAt(point);
    if (!index.isValid())
        return {};
    if (m_gameCard && !m_gameCard->hitTest(point, index, this, visualRect(index)))
        return {};
    return index;
}
