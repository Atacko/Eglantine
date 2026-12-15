// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <QAbstractProxyModel>
#include <QPersistentModelIndex>
#include <QVector>

class QStandardItemModel;

class FlatGameList : public QAbstractProxyModel {
public:
    explicit FlatGameList(QStandardItemModel* source, QObject* parent = nullptr);

    QModelIndex mapToSource(const QModelIndex& proxy) const override;
    QModelIndex mapFromSource(const QModelIndex& source) const override;
    QModelIndex index(int row, int column, const QModelIndex& parent = {}) const override;
    QModelIndex parent(const QModelIndex& child) const override;
    int rowCount(const QModelIndex& parent = {}) const override;
    int columnCount(const QModelIndex& parent = {}) const override;
    void sort(int column, Qt::SortOrder order = Qt::AscendingOrder) override;

private:
    bool IsGameDirectory(const QModelIndex& index) const;
    void Rebuild(bool preserve_indexes = false);
    QVector<QPersistentModelIndex> games;
    int sort_column = 0;
    Qt::SortOrder sort_order = Qt::AscendingOrder;
};
