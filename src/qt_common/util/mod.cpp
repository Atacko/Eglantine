// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#include <filesystem>
#include <system_error>
#include <JlCompress.h>
#include "common/fs/fs_util.h"
#include "frontend_common/mod_manager.h"
#include "mod.h"
#include "qt_common/abstract/frontend.h"

namespace QtCommon::Mod {
QStringList GetModFolders(const QString& root, const QString& fallbackName) {
    namespace fs = std::filesystem;

    const auto std_root = root.toStdString();

    auto paths = FrontendCommon::GetModFolder(std_root);

    if (paths.size() > 1) {
        QStringList qpaths;
        for (const fs::path& path : paths) {
            qpaths << QString::fromStdU16String(path.u16string());
        }

        return qpaths;
    }
    else {
        fs::path std_path;
        if (!paths.empty())
            std_path = paths[0];

        QString default_name;

        if (!paths.empty() && std_path.u16string().find(u"atmosphere") == std::u16string::npos)
            default_name = QString::fromStdU16String(std_path.filename().u16string());
        else if (!fallbackName.isEmpty())
            default_name = fallbackName;
        else
            default_name = root.split(QLatin1Char('/')).last();

        QString name = QtCommon::Frontend::GetTextInput(
            tr("Mod Name"), tr("What should this mod be called?"), default_name);

        if (name.isEmpty())
            return {};

        if (paths.empty()) {
            const QStringList choices = {
                tr("RomFS"),
                tr("ExeFS/Patch"),
                tr("Cheat"),
            };

            int choice = QtCommon::Frontend::Choice(
                tr("Mod Type"),
                tr("Could not detect mod type automatically. Please manually "
                   "specify the type of mod you downloaded.\n\nMost mods are RomFS mods, but "
                   "patches "
                   "(.pchtxt) are typically ExeFS mods."),
                choices);

            std::string to_make;

            switch (choice) {
            case 0:
                to_make = "romfs";
                break;
            case 1:
                to_make = "exefs";
                break;
            case 2:
                to_make = "cheats";
                break;
            default:
                return {};
            }

            const auto mod_dir = fs::temp_directory_path() / "eden" / "mod" / name.toStdU16String();
            const auto tmp = mod_dir / to_make;
            std::error_code ec;
            fs::remove_all(mod_dir, ec);
            if (!fs::create_directories(tmp, ec)) {
                LOG_ERROR(Frontend, "Failed to create temporary directory {}",
                          Common::FS::PathToUTF8String(tmp));
                return {};
            }

            std_path = mod_dir;

            for (const auto& entry : fs::directory_iterator(fs::path{root.toStdU16String()})) {
                const auto target = tmp / entry.path().filename();

                fs::copy(entry.path(), target,
                         fs::copy_options::recursive | fs::copy_options::overwrite_existing);
            }
        } else {
            const auto new_path = std_path.parent_path() / name.toStdU16String();
            if (new_path != std_path) {
                fs::remove_all(new_path);
                fs::rename(std_path, new_path);
            }
            std_path = new_path;
        }

        return {QString::fromStdU16String(std_path.u16string())};
    }
}

const QString ExtractMod(const QString& path) {
    namespace fs = std::filesystem;
    fs::path tmp{fs::temp_directory_path() / "eden" / "unzip_mod"};
    std::error_code ec;
    fs::remove_all(tmp, ec);
    if (!fs::create_directories(tmp, ec)) {
        QtCommon::Frontend::Critical(tr("Mod Extract Failed"),
                                    tr("Failed to create temporary directory %1")
                                        .arg(QString::fromStdU16String(tmp.u16string())));
        return QString();
    }

    QString qCacheDir = QString::fromStdU16String(tmp.u16string());

    QFile zip{path};

    QStringList result = JlCompress::extractDir(&zip, qCacheDir);
    if (result.isEmpty()) {
        QtCommon::Frontend::Critical(tr("Mod Extract Failed"),
                                     tr("Zip file %1 is empty").arg(path));
        return QString();
    }

    return qCacheDir;
}

}
