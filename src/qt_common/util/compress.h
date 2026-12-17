// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <QDir>
#include <QString>
#include <quazip.h>
#include <zlib.h>
#include "qt_common/qt_common.h"

namespace QtCommon::Compress {

class Options {
public:
    enum CompressionStrategy {
        Storage = 0x00,
        Fastest = 0x81,
        Faster = 0x83,
        Standard = 0x86,
        Better = 0x87,
        Best = 0x89,
        Default = 0xff
    };

public:
    explicit Options(const CompressionStrategy& strategy) : m_compressionStrategy(strategy) {}

    explicit Options(const QDateTime& dateTime = QDateTime(),
                     const CompressionStrategy& strategy = Default)
        : m_dateTime(dateTime), m_compressionStrategy(strategy) {}

    QDateTime getDateTime() const {
        return m_dateTime;
    }

    void setDateTime(const QDateTime& dateTime) {
        m_dateTime = dateTime;
    }

    CompressionStrategy getCompressionStrategy() const {
        return m_compressionStrategy;
    }

    int getCompressionMethod() const {
        return m_compressionStrategy != Default ? m_compressionStrategy >> 4 : Z_DEFLATED;
    }

    int getCompressionLevel() const {
        return m_compressionStrategy != Default ? m_compressionStrategy & 0x0f
                                                : Z_DEFAULT_COMPRESSION;
    }

    void setCompressionStrategy(const CompressionStrategy& strategy) {
        m_compressionStrategy = strategy;
    }

private:
    QDateTime m_dateTime;
    CompressionStrategy m_compressionStrategy;
};

bool compressDir(QString fileCompressed, QString dir, const Options& options = Options(),
                 QtCommon::QtProgressCallback callback = {});

bool compressSubDir(QuaZip* zip, QString dir, QString origDir, const Options& options,
                    std::size_t total, std::size_t& progress,
                    QtCommon::QtProgressCallback callback);

bool compressFile(QuaZip* zip, QString fileName, QString fileDest, const Options& options,
                  std::size_t total, std::size_t& progress, QtCommon::QtProgressCallback callback);

bool copyData(QIODevice& inFile, QIODevice& outFile, std::size_t total, std::size_t& progress,
              QtCommon::QtProgressCallback callback);


QStringList extractDir(QString fileCompressed, QString dir,
                       QtCommon::QtProgressCallback callback = {});

QStringList extractDir(QuaZip& zip, const QString& dir, QtCommon::QtProgressCallback callback);

bool extractFile(QuaZip* zip, QString fileName, QString fileDest, std::size_t total,
                 std::size_t& progress, QtCommon::QtProgressCallback callback);

bool removeFile(QStringList listFile);

}
