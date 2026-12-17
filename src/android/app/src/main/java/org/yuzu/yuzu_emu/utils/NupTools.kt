// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

package org.yuzu.yuzu_emu.utils

import kotlinx.coroutines.delay

object NupTools {
    const val STATE_IDLE = 0.0
    const val STATE_RUNNING = 1.0
    const val STATE_SUCCEEDED = 2.0
    const val STATE_FAILED = 3.0
    const val STATE_CANCELLED = 4.0

    const val METADATA_TITLE = 0
    const val METADATA_PUBLISHER = 1
    const val METADATA_VERSION = 2
    const val METADATA_VERSION_SOURCE = 3

    external fun isLooseDump(path: String): Boolean

    external fun isNupFile(path: String): Boolean

    external fun defaultArchivePath(dumpRoot: String): String

    external fun defaultExtractPath(archive: String): String

    external fun probeArchiveMetadata(archive: String): Array<String>?

    external fun startPack(dumpRoot: String, archive: String): Boolean

    external fun startExtract(archive: String, outputDir: String): Boolean

    external fun startEditMetadata(
        archive: String,
        title: String,
        publisher: String,
        version: String
    ): Boolean

    external fun jobPoll(): DoubleArray

    external fun jobIsRunning(): Boolean

    external fun jobCancel()

    external fun jobError(): String?

    suspend fun runJob(
        successMessage: String,
        busyMessage: String,
        cancelledMessage: String,
        failedMessage: String,
        start: () -> Boolean,
        progress: (max: Long, progress: Long) -> Boolean,
        message: (String) -> Unit,
        onSuccess: () -> Unit = {}
    ): String {
        if (!start()) {
            return busyMessage
        }

        while (true) {
            val poll = jobPoll()
            val state = poll[0]
            val bytesDone = poll[1].toLong()
            val bytesTotal = poll[2].toLong()
            val filesDone = poll[3].toLong()
            val filesTotal = poll[4].toLong()

            if (state != STATE_RUNNING) {
                return when (state) {
                    STATE_SUCCEEDED -> {
                        onSuccess()
                        successMessage
                    }
                    STATE_CANCELLED -> cancelledMessage
                    else -> jobError() ?: failedMessage
                }
            }

            message(if (filesTotal > 0) "$filesDone / $filesTotal" else "")
            if (progress(bytesTotal, bytesDone)) {
                jobCancel()
            }
            delay(150)
        }
    }
}
