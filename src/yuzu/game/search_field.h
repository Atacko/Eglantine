// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <QWidget>

#include "qt_common/config/uisettings.h"

class GameList;
class QButtonGroup;
class QCheckBox;
class QHBoxLayout;
class QTreeView;
class QLabel;
class QLineEdit;
class QMenu;
class QSlider;
class QToolButton;

class GameListSearchField : public QWidget {
    Q_OBJECT

public:
    explicit GameListSearchField(GameList* parent = nullptr);

    QString filterText() const;
    void setFilterResult(int visible_, int total_);

    void clear();
    void setFocus();
    void AddTrailingWidget(QWidget* widget);
    QToolButton* CustomizeButton() const {
        return customize_button;
    }

    void SyncState(Settings::GameListMode mode, int sort_column, Qt::SortOrder sort_order);

signals:
    void ModeRequested(Settings::GameListMode mode);
    void IconSizeRequested(u32 size);
    void ShowNamesToggled();
    void SortRequested(int column, Qt::SortOrder order);

private:
    void changeEvent(QEvent*) override;
    void RetranslateUI();
    void RefreshStyles();
    void RefreshResultPalette();
    void RebuildSortMenu();

    class KeyReleaseEater : public QObject {
    public:
        explicit KeyReleaseEater(GameList* gamelist_, QObject* parent = nullptr);

    private:
        GameList* gamelist = nullptr;
        QString edit_filter_text_old;

    protected:
        bool eventFilter(QObject* obj, QEvent* event) override;
    };
    int visible;
    int total;
    bool style_refresh_queued = false;

    QHBoxLayout* layout_filter = nullptr;
    QTreeView* tree_view = nullptr;
    QLineEdit* edit_filter = nullptr;
    QLabel* label_filter_result = nullptr;

    QButtonGroup* mode_group = nullptr;
    QToolButton* mode_buttons[3]{};
    QSlider* icon_size_slider = nullptr;
    QCheckBox* show_names = nullptr;
    QToolButton* sort_button = nullptr;
    QToolButton* customize_button = nullptr;
    QMenu* sort_menu = nullptr;
    int sort_column = 0;
    Qt::SortOrder sort_order = Qt::AscendingOrder;
};
