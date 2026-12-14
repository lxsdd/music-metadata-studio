#include "external_cue_transaction_win.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include "djmeta/cue_value_batch_adapter.h"
#include <cstdint>
#include <random>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

namespace djmeta::online {
namespace {
constexpr std::size_t max_cue_bytes = 8u * 1024u * 1024u;

struct NativeHandle {
    HANDLE value = INVALID_HANDLE_VALUE;
    explicit NativeHandle(HANDLE v = INVALID_HANDLE_VALUE) noexcept : value(v) {}
    NativeHandle(const NativeHandle&) = delete;
    NativeHandle& operator=(const NativeHandle&) = delete;
    ~NativeHandle() { if (value != INVALID_HANDLE_VALUE) CloseHandle(value); }
    bool valid() const noexcept { return value != INVALID_HANDLE_VALUE; }
    void close() noexcept {
        if (valid()) CloseHandle(value);
        value = INVALID_HANDLE_VALUE;
    }
};
bool delete_owned_file(HANDLE file) noexcept {
    FILE_DISPOSITION_INFO disposition{};
    disposition.DeleteFile=TRUE;
    return SetFileInformationByHandle(file,FileDispositionInfo,
        &disposition,static_cast<DWORD>(sizeof(disposition)))!=FALSE;
}
struct StageCleanup {
    std::wstring path;
    NativeHandle handle;
    // Only the handle returned by CREATE_NEW authorizes pre-replacement cleanup.
    // Once closed for ReplaceFileW, preserve any remaining stage as evidence.
    ~StageCleanup() {
        if (handle.valid()) (void)delete_owned_file(handle.value);
    }
};
std::uint64_t joined(DWORD hi, DWORD lo) noexcept {
    return (static_cast<std::uint64_t>(hi) << 32) |
        static_cast<std::uint64_t>(lo);
}
bool regular_native_file(const BY_HANDLE_FILE_INFORMATION& info) noexcept {
    return info.dwFileAttributes != INVALID_FILE_ATTRIBUTES &&
        (info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY |
                                 FILE_ATTRIBUTE_REPARSE_POINT |
                                 FILE_ATTRIBUTE_READONLY)) == 0 &&
        info.dwVolumeSerialNumber != 0 &&
        joined(info.nFileIndexHigh, info.nFileIndexLow) != 0 &&
        joined(info.nFileIndexHigh, info.nFileIndexLow) != UINT64_MAX &&
        info.nNumberOfLinks == 1;
}
std::string physical_key(const BY_HANDLE_FILE_INFORMATION& info) {
    return "win-file-v1:" + std::to_string(info.dwVolumeSerialNumber) +
        ":" + std::to_string(joined(info.nFileIndexHigh, info.nFileIndexLow));
}
bool same_source(const BY_HANDLE_FILE_INFORMATION& a,
                 const BY_HANDLE_FILE_INFORMATION& b) noexcept {
    return a.dwVolumeSerialNumber == b.dwVolumeSerialNumber &&
        a.nFileIndexHigh == b.nFileIndexHigh &&
        a.nFileIndexLow == b.nFileIndexLow &&
        a.nFileSizeHigh == b.nFileSizeHigh &&
        a.nFileSizeLow == b.nFileSizeLow &&
        a.ftCreationTime.dwHighDateTime == b.ftCreationTime.dwHighDateTime &&
        a.ftCreationTime.dwLowDateTime == b.ftCreationTime.dwLowDateTime &&
        a.ftLastWriteTime.dwHighDateTime == b.ftLastWriteTime.dwHighDateTime &&
        a.ftLastWriteTime.dwLowDateTime == b.ftLastWriteTime.dwLowDateTime &&
        a.dwFileAttributes == b.dwFileAttributes;
}
bool native_cue_path(const std::wstring& path) noexcept {
    // Only a normal local drive path is qualified at this stage. UNC,
    // device namespaces, ADS and remote filesystem semantics are excluded.
    if (path.size() < 7 || path.size() >= MAX_PATH ||
        !((path[0] >= L'A' && path[0] <= L'Z') ||
          (path[0] >= L'a' && path[0] <= L'z')) ||
        path[1] != L':' || path[2] != L'\\' ||
        path.find(L'\0') != std::wstring::npos ||
        path.find(L':', 2) != std::wstring::npos)
        return false;
    const auto lower=[](wchar_t c) noexcept {
        return c >= L'A' && c <= L'Z' ? static_cast<wchar_t>(c + 32) : c;
    };
    const std::size_t n=path.size();
    return lower(path[n-4]) == L'.' &&
        lower(path[n-3]) == L'c' &&
        lower(path[n-2]) == L'u' &&
        lower(path[n-1]) == L'e';
}
std::wstring containing_directory(const std::wstring& path) {
    const auto pos=path.find_last_of(L'\\');
    if (pos == std::wstring::npos || pos < 2)
        throw std::runtime_error("CUE_NATIVE_DIRECTORY_UNQUALIFIED");
    return path.substr(0,pos+1);
}
BY_HANDLE_FILE_INFORMATION get_info(HANDLE file) {
    BY_HANDLE_FILE_INFORMATION result{};
    if (!GetFileInformationByHandle(file,&result))
        throw std::runtime_error("CUE_NATIVE_IDENTITY_UNAVAILABLE");
    return result;
}
void rewind_file(HANDLE file) {
    LARGE_INTEGER zero{};
    if (!SetFilePointerEx(file,zero,nullptr,FILE_BEGIN))
        throw std::runtime_error("CUE_NATIVE_SEEK_FAILED");
}
std::string read_exact(HANDLE file) {
    LARGE_INTEGER length{};
    if (!GetFileSizeEx(file,&length) || length.QuadPart <= 0 ||
        static_cast<std::uint64_t>(length.QuadPart) > max_cue_bytes)
        throw std::runtime_error("CUE_NATIVE_SOURCE_SIZE_REFUSED");
    rewind_file(file);
    std::string bytes(static_cast<std::size_t>(length.QuadPart),'\0');
    std::size_t cursor=0;
    while (cursor < bytes.size()) {
        DWORD got=0;
        const DWORD want=static_cast<DWORD>(
            (bytes.size()-cursor)>65536u ? 65536u : bytes.size()-cursor);
        if (!ReadFile(file,bytes.data()+cursor,want,&got,nullptr) || got==0)
            throw std::runtime_error("CUE_NATIVE_READ_FAILED");
        cursor+=got;
    }
    return bytes;
}
void write_exact(HANDLE file,std::string_view bytes) {
    std::size_t cursor=0;
    while (cursor<bytes.size()) {
        const DWORD want=static_cast<DWORD>(
            (bytes.size()-cursor)>65536u ? 65536u : bytes.size()-cursor);
        DWORD wrote=0;
        if (!WriteFile(file,bytes.data()+cursor,want,&wrote,nullptr) ||
            wrote!=want)
            throw std::runtime_error("CUE_NATIVE_STAGE_WRITE_FAILED");
        cursor+=wrote;
    }
    if (!FlushFileBuffers(file))
        throw std::runtime_error("CUE_NATIVE_STAGE_FLUSH_FAILED");
}
ExternalCueCommitResult reject(const char* reason) {
    return {ExternalCueCommitStatus::Refused,reason,{}};
}
bool matches_owned_file(HANDLE file,std::string_view key,
                        std::string_view expected) {
    const auto before=get_info(file);
    if (!regular_native_file(before) || physical_key(before)!=key ||
        read_exact(file)!=expected)
        return false;
    const auto after=get_info(file);
    return regular_native_file(after) && same_source(before,after);
}
bool verified_backup(const std::wstring& path,std::string_view key,
                     std::string_view expected) noexcept {
    if (path.empty()) return false;
    try {
        NativeHandle file(CreateFileW(path.c_str(),GENERIC_READ,FILE_SHARE_READ,
            nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
        return file.valid() && matches_owned_file(file.value,key,expected);
    } catch (...) { return false; }
}
bool backup_absent(const std::wstring& path) noexcept {
    return GetFileAttributesW(path.c_str())==INVALID_FILE_ATTRIBUTES &&
        GetLastError()==ERROR_FILE_NOT_FOUND;
}
void require_backup_absent(const std::wstring& path) {
    if (!backup_absent(path))
        throw std::runtime_error("CUE_NATIVE_BACKUP_COLLISION_OR_UNAVAILABLE");
}
void create_owned_stage(StageCleanup& stage,const std::wstring& dir) {
    std::random_device random;
    constexpr wchar_t hex[]=L"0123456789abcdef";
    for (unsigned attempt=0;attempt<32;++attempt) {
        auto path=dir+L"mms-";
        for (unsigned i=0;i<4;++i) {
            const auto word=static_cast<std::uint32_t>(random());
            for (int shift=28;shift>=0;shift-=4)
                path+=hex[(word>>shift)&0xfu];
        }
        path+=L".tmp";
        if (path.size()+4u>=MAX_PATH)
            throw std::runtime_error("CUE_NATIVE_STAGE_PATH_TOO_LONG");
        stage.path=std::move(path);
        stage.handle.value=CreateFileW(stage.path.c_str(),
            GENERIC_READ | GENERIC_WRITE | DELETE,0,nullptr,CREATE_NEW,
            FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT,nullptr);
        if (stage.handle.valid()) return;
        const auto error=GetLastError();
        if (error!=ERROR_FILE_EXISTS && error!=ERROR_ALREADY_EXISTS)
            throw std::runtime_error("CUE_NATIVE_STAGE_CREATE_FAILED");
    }
    throw std::runtime_error("CUE_NATIVE_STAGE_COLLISION_LIMIT");
}
#ifdef MMS_CUE_TRANSACTION_TEST
CueTransactionTestHook transaction_test_hook=nullptr;
#endif
} // namespace
#ifdef MMS_CUE_TRANSACTION_TEST
void set_cue_transaction_test_hook(CueTransactionTestHook hook) noexcept {
    transaction_test_hook=hook;
}
#endif

ExternalCueCommitResult commit_preflighted_external_cue_windows(
    const std::wstring& native_path,
    std::string_view expected_physical_key,
    std::string_view reviewed_source_bytes,
    const CueApplyPreflight& preflight) {
    if (!native_cue_path(native_path) || expected_physical_key.empty() ||
        reviewed_source_bytes.empty() ||
        reviewed_source_bytes.size()>max_cue_bytes ||
        preflight.readiness==CueApplyReadiness::Blocked ||
        !preflight.postimage.eligible ||
        preflight.postimage.bytes.empty() ||
        preflight.postimage.bytes.size()>max_cue_bytes)
        return reject("CUE_NATIVE_PREFLIGHT_OR_PATH_REFUSED");
    const bool changed=preflight.readiness==CueApplyReadiness::DetachedCandidate;
    if (preflight.postimage.changed!=changed ||
        (preflight.postimage.bytes!=reviewed_source_bytes)!=changed ||
        cue_carrier_content_fingerprint(reviewed_source_bytes)==
            cue_carrier_content_fingerprint(preflight.postimage.bytes) &&
            changed)
        return reject("CUE_NATIVE_POSTIMAGE_CONTRADICTION");
    // Native source is held without FILE_SHARE_WRITE. Existing/new writers
    // cannot update the original bytes during staging and replacement.
    NativeHandle source(CreateFileW(native_path.c_str(),GENERIC_READ,
        FILE_SHARE_READ | FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
    if (!source.valid()) return reject("CUE_NATIVE_SOURCE_LOCK_FAILED");

    bool replacement_attempted=false;
    std::wstring backup;
    StageCleanup stage;
    try {
        const auto original_info=get_info(source.value);
        if (!regular_native_file(original_info) ||
            physical_key(original_info)!=expected_physical_key ||
            (GetFileAttributesW(native_path.c_str()) &
                (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT |
                 FILE_ATTRIBUTE_READONLY)) != 0)
            return reject("CUE_NATIVE_SOURCE_IDENTITY_CHANGED");
        const auto original=read_exact(source.value);
        if (original!=reviewed_source_bytes)
            return reject("CUE_NATIVE_SOURCE_BYTES_CHANGED");
        if (!changed)
            return {ExternalCueCommitStatus::ExactNoop,
                    "CUE_NATIVE_EXACT_NOOP_NO_WRITE",{}};

        // CREATE_NEW gives us an exclusively held same-directory stage
        // without reopening a name created by another API.
        create_owned_stage(stage,containing_directory(native_path));
        backup=stage.path+L".bak";
        require_backup_absent(backup);
        write_exact(stage.handle.value,preflight.postimage.bytes);
        if (read_exact(stage.handle.value)!=preflight.postimage.bytes)
            throw std::runtime_error("CUE_NATIVE_STAGE_READBACK_MISMATCH");
        const auto staged_info=get_info(stage.handle.value);
        if (!regular_native_file(staged_info))
            throw std::runtime_error("CUE_NATIVE_STAGE_IDENTITY_UNQUALIFIED");
        const auto staged_key=physical_key(staged_info);

        // Recheck both the held inode and current pathname before the one
        // filesystem replacement. Failed checks retain the original file.
        if (read_exact(source.value)!=reviewed_source_bytes ||
            !same_source(original_info,get_info(source.value)))
            throw std::runtime_error("CUE_NATIVE_SOURCE_CHANGED_WHILE_STAGING");
        NativeHandle current(CreateFileW(native_path.c_str(),GENERIC_READ,
            FILE_SHARE_READ | FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,
            FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
        if (!current.valid() ||
            !same_source(original_info,get_info(current.value)) ||
            read_exact(current.value)!=reviewed_source_bytes)
            throw std::runtime_error("CUE_NATIVE_PATH_CHANGED_WHILE_STAGING");
        current.close();

        // ReplaceFileW can report failure after moving a file. Never infer
        // the end state from its boolean result alone.
#ifdef MMS_CUE_TRANSACTION_TEST
        if (transaction_test_hook) transaction_test_hook(false,native_path,backup);
#endif
        require_backup_absent(backup);
        // ReplaceFileW opens the replacement itself. The name-based OS
        // transition cannot be held by the exclusive stage handle.
        stage.handle.close();
        replacement_attempted=true;
        if (!ReplaceFileW(native_path.c_str(),stage.path.c_str(),
                          backup.c_str(),0,nullptr,nullptr)) {
            const auto error=GetLastError();
            throw std::runtime_error("CUE_NATIVE_ATOMIC_REPLACE_FAILED_"+
                                     std::to_string(error));
        }
        source.close();
#ifdef MMS_CUE_TRANSACTION_TEST
        if (transaction_test_hook) transaction_test_hook(true,native_path,backup);
#endif
        // Keep both checked handles against writes and renames while deciding
        // the result. The new target must have the replacement's physical ID.
        NativeHandle final_file(CreateFileW(native_path.c_str(),GENERIC_READ,
            FILE_SHARE_READ,nullptr,OPEN_EXISTING,
            FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
        if (!final_file.valid() ||
            !matches_owned_file(final_file.value,staged_key,preflight.postimage.bytes))
            throw std::runtime_error("CUE_NATIVE_FINAL_READBACK_MISMATCH");
        NativeHandle recovery(CreateFileW(backup.c_str(),GENERIC_READ | DELETE,
            FILE_SHARE_READ,nullptr,OPEN_EXISTING,
            FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
        if (!recovery.valid()) {
            if (verified_backup(backup,expected_physical_key,reviewed_source_bytes))
                return {ExternalCueCommitStatus::BackupRetained,
                        "CUE_NATIVE_SAVED_BUT_VERIFIED_BACKUP_NOT_DELETABLE",backup};
            throw std::runtime_error("CUE_NATIVE_BACKUP_UNREADABLE");
        }
        if (!matches_owned_file(recovery.value,expected_physical_key,
                                reviewed_source_bytes))
            throw std::runtime_error("CUE_NATIVE_BACKUP_IDENTITY_OR_BYTES_UNVERIFIED");
        if (!delete_owned_file(recovery.value))
            return {ExternalCueCommitStatus::BackupRetained,
                    "CUE_NATIVE_SAVED_BUT_VERIFIED_BACKUP_CLEANUP_FAILED",backup};
        recovery.close();
        if (!backup_absent(backup))
            throw std::runtime_error("CUE_NATIVE_BACKUP_CLEANUP_UNVERIFIED");
        return {ExternalCueCommitStatus::Committed,
                "CUE_NATIVE_REPLACED_AND_READBACK_VERIFIED",{}};
    } catch (const std::exception& error) {
        // Never automatically restore or delete by name after the attempt.
        // Report a backup only if its ID and original bytes were observed.
        if (replacement_attempted) {
            source.close();
            const auto verified=verified_backup(backup,expected_physical_key,
                                                reviewed_source_bytes);
            return {ExternalCueCommitStatus::OutcomeUncertain,error.what(),
                    verified ? backup : std::wstring{}};
        }
        return reject(error.what());
    }
}
} // namespace djmeta::online
