// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#include "yuzu/game/flat_game_list.h"

#include <algorithm>
#include <QStandardItemModel>

#include "qt_common/game_list/game_list_p.h"

FlatGameList::FlatGameList(QStandardItemModel* source, QObject* parent) : QAbstractProxyModel{parent} {
    setSourceModel(source);
    connect(source, &QAbstractItemModel::rowsInserted, this,
            [this, source](const QModelIndex& parent_index, int first, int last) {
                if (!parent_index.isValid()) {
                    for (int row = first; row <= last; ++row) {
                        const QModelIndex directory = source->index(row, 0);
                        if (IsGameDirectory(directory) && source->hasChildren(directory)) {
                            Rebuild();
                            return;
                        }
                    }
                    return;
                }
                if (!IsGameDirectory(parent_index)) {
                    return;
                }
                beginInsertRows({}, games.size(), games.size() + last - first);
                for (int row = first; row <= last; ++row) {
                    games.push_back(source->index(row, 0, parent_index));
                }
                endInsertRows();
            });
    connect(source, &QAbstractItemModel::rowsAboutToBeRemoved, this,
            [this](const QModelIndex& parent_index, int first, int last) {
                for (int row = games.size() - 1; row >= 0; --row) {
                    const QModelIndex game = games[row];
                    const QModelIndex directory = game.parent();
                    const bool removed = parent_index.isValid()
                                             ? directory == parent_index && game.row() >= first &&
                                                   game.row() <= last
                                             : directory.isValid() && directory.row() >= first &&
                                                   directory.row() <= last;
                    if (removed) {
                        beginRemoveRows({}, row, row);
                        games.removeAt(row);
                        endRemoveRows();
                    }
                }
            });
    connect(source, &QAbstractItemModel::modelReset, this, [this] { Rebuild(); });
    connect(source, &QAbstractItemModel::layoutChanged, this, [this] { Rebuild(true); });
    connect(source, &QAbstractItemModel::dataChanged, this,
            [this](const QModelIndex& first, const QModelIndex& last, const QList<int>& roles) {
                for (int row = first.row(); row <= last.row(); ++row) {
                    const QModelIndex source_index = first.sibling(row, 0);
                    const QModelIndex proxy_index = mapFromSource(source_index);
                    if (proxy_index.isValid()) {
                        emit dataChanged(index(proxy_index.row(), first.column()),
                                         index(proxy_index.row(), last.column()), roles);
                    }
                }
            });
    Rebuild();
}

bool FlatGameList::IsGameDirectory(const QModelIndex& index) const {
    if (!index.isValid() || index.parent().isValid()) {
        return false;
    }
    const auto type = index.data(GameListItem::TypeRole).value<GameListItemType>();
    return type == GameListItemType::CustomDir || type == GameListItemType::SdmcDir ||
           type == GameListItemType::UserNandDir || type == GameListItemType::SysNandDir;
}

void FlatGameList::Rebuild(bool preserve_indexes) {
    QModelIndexList old_indexes;
    QVector<QPersistentModelIndex> source_indexes;
    if (preserve_indexes) {
        emit layoutAboutToBeChanged();
        old_indexes = persistentIndexList();
        source_indexes.reserve(old_indexes.size());
        for (const QModelIndex& index : old_indexes) {
            source_indexes.push_back(mapToSource(index));
        }
    } else {
        beginResetModel();
    }
    games.clear();
    auto* source = sourceModel();
    for (int row = 0; row < source->rowCount(); ++row) {
        const QModelIndex directory = source->index(row, 0);
        if (!IsGameDirectory(directory)) {
            continue;
        }
        for (int child = 0; child < source->rowCount(directory); ++child) {
            games.push_back(source->index(child, 0, directory));
        }
    }
    auto* items = static_cast<QStandardItemModel*>(source);
    std::stable_sort(games.begin(), games.end(), [this, items](const auto& a, const auto& b) {
        const auto* left = items->itemFromIndex(QModelIndex(a).siblingAtColumn(sort_column));
        const auto* right = items->itemFromIndex(QModelIndex(b).siblingAtColumn(sort_column));
        if (!left || !right) {
            return left && !right;
        }
        return sort_order == Qt::AscendingOrder ? *left < *right : *right < *left;
    });
    if (preserve_indexes) {
        QModelIndexList new_indexes;
        new_indexes.reserve(source_indexes.size());
        for (const QPersistentModelIndex& source_index : source_indexes) {
            new_indexes.push_back(mapFromSource(source_index));
        }
        changePersistentIndexList(old_indexes, new_indexes);
        emit layoutChanged();
    } else {
        endResetModel();
    }
}

void FlatGameList::sort(int column, Qt::SortOrder order) {
    if (column < 0 || column >= columnCount()) {
        return;
    }
    sort_column = column;
    sort_order = order;
    Rebuild(true);
}

QModelIndex FlatGameList::mapToSource(const QModelIndex& proxy) const {
    if (!proxy.isValid() || proxy.model() != this || proxy.row() < 0 ||
        proxy.row() >= games.size()) {
        return {};
    }
    return QModelIndex(games[proxy.row()]).siblingAtColumn(proxy.column());
}

QModelIndex FlatGameList::mapFromSource(const QModelIndex& source) const {
    if (!source.isValid() || source.model() != sourceModel()) {
        return {};
    }
    const int row = games.indexOf(source.siblingAtColumn(0));
    return row < 0 ? QModelIndex{} : index(row, source.column());
}

QModelIndex FlatGameList::index(int row, int column, const QModelIndex& parent) const {
    if (parent.isValid() || row < 0 || row >= games.size() || column < 0 ||
        column >= columnCount()) {
        return {};
    }
    return createIndex(row, column);
}

QModelIndex FlatGameList::parent(const QModelIndex&) const {
    return {};
}

int FlatGameList::rowCount(const QModelIndex& parent) const {
    return parent.isValid() ? 0 : games.size();
}

int FlatGameList::columnCount(const QModelIndex& parent) const {
    return parent.isValid() ? 0 : sourceModel()->columnCount();
}
