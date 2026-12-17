// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

package org.yuzu.yuzu_emu.network

object DefaultDisplayNames {
    private val defaultNames = listOf(
        "Eglantine",
        "Eden",
        "Lichii",
        "Suyu",
        "Citron",
        "Yuzu",
        "Torzu",
        "Sudachii"
    )

    fun canonical(name: String?): String? {
        val trimmed = name?.trim().orEmpty()
        if (trimmed.isEmpty()) {
            return null
        }
        return defaultNames.firstOrNull { it.equals(trimmed, ignoreCase = true) }
    }

    fun isDefault(name: String?): Boolean = canonical(name) != null
}
