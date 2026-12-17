// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: 2023 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

package org.yuzu.yuzu_emu.utils

import org.yuzu.yuzu_emu.model.GameDir
import org.yuzu.yuzu_emu.overlay.model.OverlayControlData

import org.yuzu.yuzu_emu.features.input.model.PlayerInput

object NativeConfig {
    @Synchronized
    external fun initializeGlobalConfig()

    @Synchronized
    external fun unloadGlobalConfig()

    @Synchronized
    external fun reloadGlobalConfig()

    @Synchronized
    external fun saveGlobalConfig()

    @Synchronized
    external fun initializePerGameConfig(programId: String, fileName: String)

    @Synchronized
    external fun isPerGameConfigLoaded(): Boolean

    @Synchronized
    external fun savePerGameConfig()

    @Synchronized
    external fun unloadPerGameConfig()

    @Synchronized
    external fun getBoolean(key: String, needsGlobal: Boolean): Boolean

    @Synchronized
    external fun setBoolean(key: String, value: Boolean)

    @Synchronized
    external fun getByte(key: String, needsGlobal: Boolean): Byte

    @Synchronized
    external fun setByte(key: String, value: Byte)

    @Synchronized
    external fun getShort(key: String, needsGlobal: Boolean): Short

    @Synchronized
    external fun setShort(key: String, value: Short)

    @Synchronized
    external fun getUnsignedShort(key: String, needsGlobal: Boolean): Int

    @Synchronized
    external fun setUnsignedShort(key: String, value: Int)

    @Synchronized
    external fun getInt(key: String, needsGlobal: Boolean): Int

    @Synchronized
    external fun setInt(key: String, value: Int)

    @Synchronized
    external fun getFloat(key: String, needsGlobal: Boolean): Float

    @Synchronized
    external fun setFloat(key: String, value: Float)

    @Synchronized
    external fun getLong(key: String, needsGlobal: Boolean): Long

    @Synchronized
    external fun setLong(key: String, value: Long)

    @Synchronized
    external fun getString(key: String, needsGlobal: Boolean): String

    @Synchronized
    external fun setString(key: String, value: String)

    external fun getIsRuntimeModifiable(key: String): Boolean

    external fun getPairedSettingKey(key: String): String

    external fun getIsSwitchable(key: String): Boolean

    @Synchronized
    external fun usingGlobal(key: String): Boolean

    @Synchronized
    external fun setGlobal(key: String, global: Boolean)

    external fun getIsSaveable(key: String): Boolean

    external fun getDefaultToString(key: String): String

    @Synchronized
    external fun getGameDirs(): Array<GameDir>

    @Synchronized
    external fun setGameDirs(dirs: Array<GameDir>)

    @Synchronized
    external fun addGameDir(dir: GameDir)

    @Synchronized
    external fun getDisabledAddons(programId: String): Array<String>

    @Synchronized
    external fun setDisabledAddons(programId: String, disabledAddons: Array<String>)

    @Synchronized
    external fun getOverlayControlData(): Array<OverlayControlData>

    @Synchronized
    external fun setOverlayControlData(overlayControlData: Array<OverlayControlData>)

    @Synchronized
    external fun getInputSettings(global: Boolean): Array<PlayerInput>

    @Synchronized
    external fun setInputSettings(value: Array<PlayerInput>, global: Boolean)

    @Synchronized
    external fun saveControlPlayerValues()

    @Synchronized
    external fun getSaveDir(): String
    @Synchronized
    external fun getDefaultSaveDir(): String
    @Synchronized
    external fun setSaveDir(path: String)
    @Synchronized
    external fun getNandDir(): String
    @Synchronized
    external fun setNandDir(path: String)
    @Synchronized
    external fun getSdmcDir(): String
    @Synchronized
    external fun setSdmcDir(path: String)

    @Synchronized
    external fun getExternalContentDirs(): Array<String>
    @Synchronized
    external fun setExternalContentDirs(dirs: Array<String>)
}
