// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <QObject>
#include <QString>

#include "common/common_types.h"

class IconSearch;
class QMenu;
class QWidget;

class GameArtwork : public QObject {
    Q_OBJECT

public:
    explicit GameArtwork(QWidget* dialog_parent);

    void FillMenu(QMenu* menu, bool hero, u64 program_id, const QString& title);
    bool IsBusy() const;

signals:
    void IconChanged(u64 program_id);
    void HeroChanged(u64 program_id);
    void BusyChanged(bool busy);

private:
    void Find(bool hero, u64 program_id, const QString& title);
    void ChooseFile(bool hero, u64 program_id);
    void Reset(bool hero, u64 program_id);
    void SaveHero(u64 program_id, const QByteArray& image);
    void SaveIcon(u64 program_id, const QByteArray& png);

    QWidget* dialog_parent;
    IconSearch* icon_search;
    u64 search_program_id = 0;
};
