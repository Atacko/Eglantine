// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <QColor>
#include <QIcon>
#include <QPixmap>
#include <QString>

namespace QtCommon::Icons {

QIcon Get(const QString& name);

QIcon Get(const QString& name, const QColor& color);

QPixmap Pixmap(const QString& name, int size, const QColor& color = {});

}
