// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later


#include <array>
#include <atomic>
#include <filesystem>
#include <functional>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>

#include <jni.h>

#include "common/android/android_common.h"
#include "common/fs/fs_util.h"
#include "core/file_sys/nup_container.h"
#include "core/file_sys/nup_writer.h"
#include "core/file_sys/vfs/vfs_real.h"

namespace {

namespace fs = std::filesystem;
namespace Nup = FileSys::Nup;

enum JobState : int {
    JobIdle = 0,
    JobRunning = 1,
    JobSucceeded = 2,
    JobFailed = 3,
    JobCancelled = 4,
};

struct Job {
    std::mutex mutex;
    std::thread worker;
    std::atomic<int> state{JobIdle};
    std::atomic<u64> bytes_done{0};
    std::atomic<u64> bytes_total{0};
    std::atomic<u64> files_done{0};
    std::atomic<u64> files_total{0};
    std::atomic_bool cancel{false};
    std::string error;
};

struct Cancelled {};

Job g_job;

fs::path ToPath(const std::string& path) {
    return fs::path{path};
}

std::string GetString(JNIEnv* env, jstring value) {
    return value == nullptr ? std::string{} : Common::Android::GetJString(env, value);
}

void OnProgress(const Nup::PackProgress& progress) {
    g_job.bytes_done = progress.bytes_done;
    g_job.bytes_total = progress.bytes_total;
    g_job.files_done = progress.files_done;
    g_job.files_total = progress.files_total;
}

void SetError(const std::string& error) {
    std::scoped_lock lock{g_job.mutex};
    g_job.error = error;
}

std::string GetError() {
    std::scoped_lock lock{g_job.mutex};
    return g_job.error;
}

bool StartJob(std::function<void()> run) {
    if (g_job.state.load() == JobRunning) {
        return false;
    }
    if (g_job.worker.joinable()) {
        g_job.worker.join();
    }
    SetError({});
    g_job.bytes_done = 0;
    g_job.bytes_total = 0;
    g_job.files_done = 0;
    g_job.files_total = 0;
    g_job.cancel = false;
    g_job.state = JobRunning;
    g_job.worker = std::thread{[run = std::move(run)] {
        int state = JobSucceeded;
        try {
            run();
        } catch (const Cancelled&) {
            state = JobCancelled;
        } catch (const std::exception& exception) {
            SetError(exception.what());
            state = JobFailed;
        } catch (...) {
            SetError("Unknown error");
            state = JobFailed;
        }
        g_job.state = state;
    }};
    return true;
}

jobjectArray MetadataToArray(JNIEnv* env, const Nup::Metadata& metadata) {
    const auto array = env->NewObjectArray(4, env->FindClass("java/lang/String"), nullptr);
    if (array == nullptr) {
        return nullptr;
    }
    env->SetObjectArrayElement(array, 0, Common::Android::ToJString(env, metadata.title_name));
    env->SetObjectArrayElement(array, 1, Common::Android::ToJString(env, metadata.publisher));
    env->SetObjectArrayElement(array, 2, Common::Android::ToJString(env, metadata.display_version));
    env->SetObjectArrayElement(array, 3, Common::Android::ToJString(env, metadata.version_source));
    return array;
}

}

extern "C" {

jboolean Java_org_yuzu_yuzu_1emu_utils_NupTools_isLooseDump(JNIEnv* env, jobject, jstring jpath) {
    return Nup::IsLooseDump(ToPath(GetString(env, jpath)));
}

jboolean Java_org_yuzu_yuzu_1emu_utils_NupTools_isNupFile(JNIEnv* env, jobject, jstring jpath) {
    const auto path = GetString(env, jpath);
    if (path.empty()) {
        return JNI_FALSE;
    }
    FileSys::RealVfsFilesystem vfs;
    const auto file = vfs.OpenFile(path, FileSys::OpenMode::Read);
    return file != nullptr && FileSys::NupContainer::IsNupFile(file) ? JNI_TRUE : JNI_FALSE;
}

jstring Java_org_yuzu_yuzu_1emu_utils_NupTools_defaultArchivePath(JNIEnv* env, jobject,
                                                                  jstring jpath) {
    const auto path = Nup::DefaultArchivePath(ToPath(GetString(env, jpath)));
    return Common::Android::ToJString(env, Common::FS::PathToUTF8String(path));
}

jstring Java_org_yuzu_yuzu_1emu_utils_NupTools_defaultExtractPath(JNIEnv* env, jobject,
                                                                  jstring jpath) {
    const auto path = Nup::DefaultExtractPath(ToPath(GetString(env, jpath)));
    return Common::Android::ToJString(env, Common::FS::PathToUTF8String(path));
}

jobjectArray Java_org_yuzu_yuzu_1emu_utils_NupTools_probeArchiveMetadata(JNIEnv* env, jobject,
                                                                         jstring jpath) {
    const auto metadata = Nup::ProbeNupMetadata(ToPath(GetString(env, jpath)));
    return MetadataToArray(env, metadata);
}

jboolean Java_org_yuzu_yuzu_1emu_utils_NupTools_startPack(JNIEnv* env, jobject, jstring jdump_root,
                                                          jstring jarchive) {
    const auto dump_root = ToPath(GetString(env, jdump_root));
    const auto archive = ToPath(GetString(env, jarchive));
    return StartJob([dump_root, archive] {
        Nup::PackOptions options{};
        std::string error;
        const auto result =
            Nup::PackDump(dump_root, archive, options, OnProgress, &g_job.cancel, &error);
        switch (result) {
        case Nup::PackResult::Success:
            return;
        case Nup::PackResult::Cancelled:
            throw Cancelled{};
        case Nup::PackResult::InvalidSource:
            throw std::runtime_error(error.empty() ? "Not a dump this build can pack" : error);
        case Nup::PackResult::IoError:
            throw std::runtime_error(error.empty() ? "Could not write the archive" : error);
        }
    }) ? JNI_TRUE : JNI_FALSE;
}

jboolean Java_org_yuzu_yuzu_1emu_utils_NupTools_startExtract(JNIEnv* env, jobject,
                                                            jstring jarchive, jstring jout_dir) {
    const auto archive = ToPath(GetString(env, jarchive));
    const auto out_dir = ToPath(GetString(env, jout_dir));
    return StartJob([archive, out_dir] {
        std::string error;
        const auto result =
            Nup::ExtractNup(archive, out_dir, OnProgress, &g_job.cancel, &error);
        switch (result) {
        case Nup::ExtractResult::Success:
            return;
        case Nup::ExtractResult::Cancelled:
            throw Cancelled{};
        case Nup::ExtractResult::InvalidSource:
            throw std::runtime_error(error.empty() ? "Not a .nup archive" : error);
        case Nup::ExtractResult::IoError:
            throw std::runtime_error(error.empty() ? "Could not write the dump" : error);
        }
    }) ? JNI_TRUE : JNI_FALSE;
}

jboolean Java_org_yuzu_yuzu_1emu_utils_NupTools_startEditMetadata(JNIEnv* env, jobject,
                                                                 jstring jarchive, jstring jtitle,
                                                                 jstring jpublisher, jstring jversion) {
    const auto archive = ToPath(GetString(env, jarchive));
    Nup::MetadataEdit edit{};
    edit.title_name = GetString(env, jtitle);
    edit.publisher = GetString(env, jpublisher);
    edit.display_version = GetString(env, jversion);
    return StartJob([archive, edit] {
        std::string error;
        const auto result = Nup::EditNupMetadata(archive, edit, &error, &g_job.cancel, OnProgress);
        switch (result) {
        case Nup::EditResult::Success:
        case Nup::EditResult::NoChange:
            return;
        case Nup::EditResult::Cancelled:
            throw Cancelled{};
        case Nup::EditResult::InvalidSource:
            throw std::runtime_error(error.empty() ? "Not a .nup archive" : error);
        case Nup::EditResult::IoError:
            throw std::runtime_error(error.empty() ? "Could not write the archive" : error);
        }
    }) ? JNI_TRUE : JNI_FALSE;
}

jdoubleArray Java_org_yuzu_yuzu_1emu_utils_NupTools_jobPoll(JNIEnv* env, jobject) {
    const std::array<double, 5> values{
        static_cast<double>(g_job.state.load()),
        static_cast<double>(g_job.bytes_done.load()),
        static_cast<double>(g_job.bytes_total.load()),
        static_cast<double>(g_job.files_done.load()),
        static_cast<double>(g_job.files_total.load()),
    };
    auto array = env->NewDoubleArray(values.size());
    env->SetDoubleArrayRegion(array, 0, values.size(), values.data());
    return array;
}

jboolean Java_org_yuzu_yuzu_1emu_utils_NupTools_jobIsRunning(JNIEnv*, jobject) {
    return g_job.state.load() == JobRunning ? JNI_TRUE : JNI_FALSE;
}

void Java_org_yuzu_yuzu_1emu_utils_NupTools_jobCancel(JNIEnv*, jobject) {
    if (g_job.state.load() == JobRunning) {
        g_job.cancel = true;
    }
}

jstring Java_org_yuzu_yuzu_1emu_utils_NupTools_jobError(JNIEnv* env, jobject) {
    const auto error = GetError();
    if (error.empty()) {
        return nullptr;
    }
    return Common::Android::ToJString(env, error);
}

}
