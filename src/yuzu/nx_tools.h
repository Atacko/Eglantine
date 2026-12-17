// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <functional>
#include <memory>
#include <string>

#include <QObject>
#include <QPointer>

#include "core/file_sys/vfs/vfs_types.h"

class NupProgressDialog;
class QWidget;

#ifdef EGLANTINE_NXFORMAT_DYNAMIC
namespace NxFormatDynamic {
bool Load(std::string& error);
}
#endif

class NxTools : public QObject {
    Q_OBJECT

public:
    NxTools(FileSys::VirtualFilesystem vfs, QWidget* parent, std::function<bool()> prepare_write);
    ~NxTools() override;

    static bool CanConvert(const std::string& game_path);
    static bool IsNxArchive(const std::string& game_path);

    void ConvertToNx(const std::string& game_path);
    void ExtractNx(const std::string& archive_path);
    void AddToNx(const std::string& archive_path);
    void RemoveFromNx(const std::string& archive_path);
    void EditNxMetadata(const std::string& archive_path);

signals:
    void RunningChanged(bool running);
    void ArchivesChanged();
    void ArchiveWriteFinished();

private:
    bool Loaded() const;
    struct Job;
    void Start(std::shared_ptr<Job> job);
    void Finished(std::shared_ptr<Job> job, int code, QString error);
    void ReplyOriginal(Job& job, const QString& text);
    static QString TimeLeft(double seconds);

    FileSys::VirtualFilesystem vfs;
    QWidget* parent_widget;
    std::function<bool()> prepare_write;
    std::shared_ptr<Job> running;
    QPointer<NupProgressDialog> progress;
};
