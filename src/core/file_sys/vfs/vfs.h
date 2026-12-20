// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2018 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <type_traits>
#include <vector>

#include "common/common_funcs.h"
#include "common/common_types.h"
#include "core/file_sys/fs_filesystem.h"
#include "core/file_sys/vfs/vfs_types.h"

#undef CreateFile
#undef CopyFile
#undef MoveFile
#undef DeleteFile
#undef CreateDirectory

namespace FileSys {

enum class VfsEntryType {
    None,
    File,
    Directory,
};

class VfsFilesystem {
public:
    YUZU_NON_COPYABLE(VfsFilesystem);
    YUZU_NON_MOVEABLE(VfsFilesystem);

    explicit VfsFilesystem(VirtualDir root);
    virtual ~VfsFilesystem();

    virtual std::string GetName() const;

    virtual bool IsReadable() const;
    virtual bool IsWritable() const;

    virtual VfsEntryType GetEntryType(std::string_view path) const;

    virtual VirtualFile OpenFile(std::string_view path, OpenMode perms);
    virtual VirtualFile CreateFile(std::string_view path, OpenMode perms);
    virtual VirtualFile CopyFile(std::string_view old_path, std::string_view new_path);
    virtual VirtualFile MoveFile(std::string_view old_path, std::string_view new_path);
    virtual bool DeleteFile(std::string_view path);

    virtual VirtualDir OpenDirectory(std::string_view path, OpenMode perms);
    virtual VirtualDir CreateDirectory(std::string_view path, OpenMode perms);
    virtual VirtualDir CopyDirectory(std::string_view old_path, std::string_view new_path);
    virtual VirtualDir MoveDirectory(std::string_view old_path, std::string_view new_path);
    virtual bool DeleteDirectory(std::string_view path);

protected:
    VirtualDir root;
};

class VfsFile {
public:
    YUZU_NON_COPYABLE(VfsFile);
    YUZU_NON_MOVEABLE(VfsFile);

    VfsFile() = default;
    virtual ~VfsFile();

    virtual std::string GetName() const = 0;
    virtual std::string GetExtension() const;
    virtual std::size_t GetSize() const = 0;
    virtual bool Resize(std::size_t new_size) = 0;
    virtual VirtualDir GetContainingDirectory() const = 0;

    virtual bool IsWritable() const = 0;
    virtual bool IsReadable() const = 0;

    virtual std::size_t Read(u8* data, std::size_t length, std::size_t offset = 0) const = 0;
    virtual std::size_t Write(const u8* data, std::size_t length, std::size_t offset = 0) = 0;

    virtual std::optional<u8> ReadByte(std::size_t offset = 0) const;
    virtual std::vector<u8> ReadBytes(std::size_t size, std::size_t offset = 0) const;
    virtual std::vector<u8> ReadAllBytes() const;

    template <typename T>
    std::size_t ReadArray(T* data, std::size_t number_elements, std::size_t offset = 0) const {
        static_assert(std::is_trivially_copyable_v<T>, "Data type must be trivially copyable.");

        return Read(reinterpret_cast<u8*>(data), number_elements * sizeof(T), offset);
    }

    template <typename T>
    std::size_t ReadBytes(T* data, std::size_t size, std::size_t offset = 0) const {
        static_assert(std::is_trivially_copyable_v<T>, "Data type must be trivially copyable.");
        return Read(reinterpret_cast<u8*>(data), size, offset);
    }

    template <typename T>
    std::size_t ReadObject(T* data, std::size_t offset = 0) const {
        static_assert(std::is_trivially_copyable_v<T>, "Data type must be trivially copyable.");
        return Read(reinterpret_cast<u8*>(data), sizeof(T), offset);
    }

    virtual bool WriteByte(u8 data, std::size_t offset = 0);
    virtual std::size_t WriteBytes(const std::vector<u8>& data, std::size_t offset = 0);

    template <typename T>
    std::size_t WriteArray(const T* data, std::size_t number_elements, std::size_t offset = 0) {
        static_assert(std::is_trivially_copyable_v<T>, "Data type must be trivially copyable.");
        return Write(reinterpret_cast<const u8*>(data), number_elements * sizeof(T), offset);
    }

    template <typename T>
    std::size_t WriteBytes(const T* data, std::size_t size, std::size_t offset = 0) {
        static_assert(std::is_trivially_copyable_v<T>, "Data type must be trivially copyable.");
        return Write(reinterpret_cast<const u8*>(data), size, offset);
    }

    template <typename T>
    std::size_t WriteObject(const T& data, std::size_t offset = 0) {
        static_assert(std::is_trivially_copyable_v<T>, "Data type must be trivially copyable.");
        return Write(reinterpret_cast<const u8*>(&data), sizeof(T), offset);
    }

    virtual bool Rename(std::string_view name) = 0;

    virtual std::string GetFullPath() const;
};

class VfsDirectory {
public:
    YUZU_NON_COPYABLE(VfsDirectory);
    YUZU_NON_MOVEABLE(VfsDirectory);

    VfsDirectory() = default;
    virtual ~VfsDirectory();

    virtual VirtualFile GetFileRelative(std::string_view path) const;
    virtual VirtualFile GetFileAbsolute(std::string_view path) const;

    virtual VirtualDir GetDirectoryRelative(std::string_view path) const;
    virtual VirtualDir GetDirectoryAbsolute(std::string_view path) const;

    virtual std::vector<VirtualFile> GetFiles() const = 0;
    virtual VirtualFile GetFile(std::string_view name) const;

    virtual FileTimeStampRaw GetFileTimeStamp(std::string_view path) const;

    virtual std::vector<VirtualDir> GetSubdirectories() const = 0;
    virtual VirtualDir GetSubdirectory(std::string_view name) const;

    virtual bool IsWritable() const = 0;
    virtual bool IsReadable() const = 0;

    virtual bool IsRoot() const;

    virtual std::string GetName() const = 0;
    virtual std::size_t GetSize() const;
    virtual VirtualDir GetParentDirectory() const = 0;

    virtual VirtualDir CreateSubdirectory(std::string_view name) = 0;
    virtual VirtualFile CreateFile(std::string_view name) = 0;

    virtual VirtualFile CreateFileRelative(std::string_view path);

    virtual VirtualFile CreateFileAbsolute(std::string_view path);

    virtual VirtualDir CreateDirectoryRelative(std::string_view path);

    virtual VirtualDir CreateDirectoryAbsolute(std::string_view path);

    virtual bool DeleteSubdirectory(std::string_view name) = 0;

    virtual bool DeleteSubdirectoryRecursive(std::string_view name);

    virtual bool CleanSubdirectoryRecursive(std::string_view name);

    virtual bool DeleteFile(std::string_view name) = 0;

    virtual bool Rename(std::string_view name) = 0;

    virtual bool Copy(std::string_view src, std::string_view dest);

    virtual std::map<std::string, VfsEntryType, std::less<>> GetEntries() const;

    virtual std::string GetFullPath() const;
};

class ReadOnlyVfsDirectory : public VfsDirectory {
public:
    bool IsWritable() const override;
    bool IsReadable() const override;
    VirtualDir CreateSubdirectory(std::string_view name) override;
    VirtualFile CreateFile(std::string_view name) override;
    VirtualFile CreateFileAbsolute(std::string_view path) override;
    VirtualFile CreateFileRelative(std::string_view path) override;
    VirtualDir CreateDirectoryAbsolute(std::string_view path) override;
    VirtualDir CreateDirectoryRelative(std::string_view path) override;
    bool DeleteSubdirectory(std::string_view name) override;
    bool DeleteSubdirectoryRecursive(std::string_view name) override;
    bool CleanSubdirectoryRecursive(std::string_view name) override;
    bool DeleteFile(std::string_view name) override;
    bool Rename(std::string_view name) override;
};

bool DeepEquals(const VirtualFile& file1, const VirtualFile& file2,
                std::size_t block_size = 0x1000);

bool VfsRawCopy(const VirtualFile& src, const VirtualFile& dest, std::size_t block_size = 0x1000);

bool VfsRawCopyD(const VirtualDir& src, const VirtualDir& dest, std::size_t block_size = 0x1000);

VirtualDir GetOrCreateDirectoryRelative(const VirtualDir& rel, std::string_view path);

}
