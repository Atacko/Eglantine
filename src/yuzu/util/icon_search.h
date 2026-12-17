// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <atomic>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <QFutureWatcher>
#include <QObject>
#include <QString>

#include "common/common_types.h"

class QWidget;

enum class IconSearchStatus {
    Found,
    Choices,
    NotFound,
    Timeout,
    NetworkError,
    Cancelled,
    NeedsApiKey,
    BadApiKey,
    InternalError,
};

enum class SgdbArtKind {
    Icon,
    Hero,
};

struct IconSearchResult {
    IconSearchStatus status{IconSearchStatus::NotFound};
    std::vector<u8> icon_bytes;
    std::vector<std::vector<u8>> choices;
    std::string resolved_title;
    std::string error;
};

class IconSearch : public QObject {
    Q_OBJECT
public:
    explicit IconSearch(QWidget* parent);
    ~IconSearch() override;

    void Start(const QString& name, u64 title_id = 0);
    void StartSteamGridDb(const QString& name, u64 title_id, SgdbArtKind kind);
    bool IsRunning() const;

signals:
    void RunningChanged(bool running);
    void IconSelected(const QByteArray& png, const QString& resolved_title);
    void HeroSelected(const QByteArray& image);

private:
    void Run(const QString& name, u64 title_id, std::optional<SgdbArtKind> kind);
    void OnFinished();
    int ChooseIcon(const std::vector<std::vector<u8>>& choices);
    bool AskForApiKey(bool missing);

    QWidget* parent_widget;
    QFutureWatcher<IconSearchResult> watcher;
    std::shared_ptr<std::atomic_bool> cancel_flag{std::make_shared<std::atomic_bool>(false)};
    QString last_name;
    u64 last_title_id{};
    std::optional<SgdbArtKind> sgdb_kind;
};
