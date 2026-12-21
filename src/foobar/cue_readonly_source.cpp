#include "stdafx.h"
#include "cue_readonly_source.h"

#include "host_file_probe.h"
#include "metadata_adapter.h"

#include "djmeta/structural_guard.h"

#include <SDK/filesystem.h>
#include <SDK/input.h>

#include <climits>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

namespace djmeta_foobar {
namespace {

bool external_cue_path(std::string_view path) {
    if (path.size() < 4) return false;
    const char* expected = ".cue";
    const auto extension = path.substr(path.size() - 4);
    for (std::size_t i = 0; i < 4; ++i) {
        const char c = extension[i] >= 'A' && extension[i] <= 'Z'
            ? static_cast<char>(extension[i] - 'A' + 'a') : extension[i];
        if (c != expected[i]) return false;
    }
    return true;
}
std::wstring strict_native_path(std::string_view raw) {
    if (raw.empty() || raw.size() > static_cast<std::size_t>(INT_MAX) ||
        raw.find('\0') != std::string_view::npos)
        throw std::invalid_argument("Unqualified CUE native file path.");
    const int count = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS,
        raw.data(), static_cast<int>(raw.size()), nullptr, 0);
    if (count <= 0) throw std::invalid_argument("Invalid UTF-8 CUE native path.");
    std::wstring out(static_cast<std::size_t>(count), L'\0');
    if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS,
            raw.data(), static_cast<int>(raw.size()), out.data(), count) != count)
        throw std::runtime_error("Unable to convert native CUE path.");
    return out;
}

BY_HANDLE_FILE_INFORMATION inspect_cue_read_handle(
    HANDLE file, const HostFileObservation& expected) {
    BY_HANDLE_FILE_INFORMATION info{};
    if (!GetFileInformationByHandle(file,&info) ||
        !valid_native_regular_file_attributes(info.dwFileAttributes))
        throw std::runtime_error("External CUE read handle is not a regular file.");
    const auto index=(static_cast<std::uint64_t>(info.nFileIndexHigh)<<32)|info.nFileIndexLow;
    if (!valid_native_file_identity(info.dwVolumeSerialNumber,index) ||
        expected.state!=HostFileState::ExistingFile || expected.source_guard.empty() ||
        expected.host_physical_key!="win-file-v1:"+std::to_string(info.dwVolumeSerialNumber)+":"+std::to_string(index))
        throw std::runtime_error("External CUE read handle does not match the observed source.");
    return info;
}
bool same_cue_read_version(const BY_HANDLE_FILE_INFORMATION& a,
                          const BY_HANDLE_FILE_INFORMATION& b) {
    return a.dwVolumeSerialNumber==b.dwVolumeSerialNumber &&
        a.nFileIndexHigh==b.nFileIndexHigh && a.nFileIndexLow==b.nFileIndexLow &&
        a.nFileSizeHigh==b.nFileSizeHigh && a.nFileSizeLow==b.nFileSizeLow &&
        a.dwFileAttributes==b.dwFileAttributes &&
        CompareFileTime(&a.ftCreationTime,&b.ftCreationTime)==0 &&
        CompareFileTime(&a.ftLastWriteTime,&b.ftLastWriteTime)==0;
}

std::string exact_external_cue_bytes(const std::string& source_path) {
    constexpr std::uint64_t maximum = 8u * 1024u * 1024u;
    const auto before = probe_host_file_readonly(source_path);
    if (before.state != HostFileState::ExistingFile ||
        before.source_guard.empty() || before.host_physical_key.empty())
        throw std::invalid_argument("External CUE physical source is unqualified.");

    const auto wide = resolve_native_external_cue_path(source_path);
    const HANDLE file = CreateFileW(wide.c_str(), GENERIC_READ,
        // Hold a short read-only snapshot: concurrent writers/deleters must
        // finish first rather than changing the bytes during this read.
        FILE_SHARE_READ,
        nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        throw std::runtime_error("Cannot open the external CUE for reading.");
    struct CloseHandleOnExit {
        HANDLE file;
        ~CloseHandleOnExit() { if (file != INVALID_HANDLE_VALUE) CloseHandle(file); }
    } guard{file};

    const auto opened=inspect_cue_read_handle(file,before);
    LARGE_INTEGER size{};
    if (!GetFileSizeEx(file, &size) || size.QuadPart <= 0 ||
        static_cast<std::uint64_t>(size.QuadPart) > maximum)
        throw std::invalid_argument("External CUE exceeds read-only parser size limit.");
    std::string raw(static_cast<std::size_t>(size.QuadPart), '\0');
    std::size_t cursor = 0;
    while (cursor < raw.size()) {
        const auto remaining = raw.size() - cursor;
        const DWORD chunk = static_cast<DWORD>(remaining > 65536u ? 65536u : remaining);
        DWORD read = 0;
        if (!ReadFile(file, raw.data() + cursor, chunk, &read, nullptr) || read == 0)
            throw std::runtime_error("External CUE read incomplete.");
        cursor += read;
    }

    const auto finished=inspect_cue_read_handle(file,before);
    if(!same_cue_read_version(opened,finished))
        throw std::runtime_error("External CUE read handle changed during inspection.");
    const auto after = probe_host_file_readonly(source_path);
    if (after.state != HostFileState::ExistingFile ||
        after.host_physical_key != before.host_physical_key ||
        after.source_guard != before.source_guard)
        throw std::runtime_error("External CUE changed while being read.");
    return raw;
}

} // namespace

std::wstring resolve_native_external_cue_path(const std::string& source_path) {
    if (source_path.find('\0') != std::string::npos)
        throw std::invalid_argument("Invalid CUE path. Select the file again.");
    if (!external_cue_path(source_path))
        throw std::invalid_argument("Native CUE resolution requires a .cue source.");
    pfc::string8 canonical, native;
    filesystem::g_get_canonical_path(source_path.c_str(), canonical);
    if (!filesystem::g_get_native_path(canonical.get_ptr(), native, fb2k::noAbort))
        throw std::invalid_argument("External CUE has no native local file path.");
    return strict_native_path(native.get_ptr());
}

#ifdef MMS_DIALOG_DISPATCH_QA
void cue_read_handle_regression_qa(const std::string& path) {
    const auto expected=probe_host_file_readonly(path);
    const auto native=resolve_native_external_cue_path(path);
    const HANDLE file=CreateFileW(native.c_str(),GENERIC_READ,FILE_SHARE_READ,
        nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL|FILE_FLAG_OPEN_REPARSE_POINT,nullptr);
    if(file==INVALID_HANDLE_VALUE) throw std::runtime_error("CUE handle QA open failed.");
    struct Close { HANDLE h; ~Close(){CloseHandle(h);} } close{file};
    const auto original=inspect_cue_read_handle(file,expected);
    auto foreign=expected; foreign.host_physical_key+="-different";
    bool refused=false;
    try {(void)inspect_cue_read_handle(file,foreign);} catch(const std::runtime_error&) {refused=true;}
    if(!refused) throw std::runtime_error("CUE handle QA accepted wrong identity.");
    refused=false;
    try {(void)inspect_cue_read_handle(INVALID_HANDLE_VALUE,expected);}
    catch(const std::runtime_error&) {refused=true;}
    if(!refused) throw std::runtime_error("CUE handle QA accepted invalid handle.");
    if(!same_cue_read_version(original,inspect_cue_read_handle(file,expected)))
        throw std::runtime_error("CUE handle QA changed original.");
    auto changed=original; changed.nFileSizeLow^=1u;
    if(same_cue_read_version(original,changed)) throw std::runtime_error("CUE handle QA missed size change.");
    changed=original; changed.ftLastWriteTime.dwLowDateTime^=1u;
    if(same_cue_read_version(original,changed)) throw std::runtime_error("CUE handle QA missed version change.");
}
#endif

CueReadOnlySource read_cue_raw_on_demand(
    const metadb_handle_ptr& handle, const std::string& source_path) {
    if (!handle.is_valid())
        throw std::invalid_argument("No audio/CUE selection.");
    // PreviewEntry captures the exact SDK path. Check it before choosing
    // either carrier so a stale pair cannot read another entry's metadata.
    const char* selected_path = handle->get_path();
    if (!selected_path || source_path.empty() || source_path != selected_path)
        throw std::invalid_argument("CUE source no longer matches the selection. Select the file again.");
    CueReadOnlySource result;
    if (external_cue_path(source_path)) {
        result.raw_text = exact_external_cue_bytes(source_path);
        result.carrier = djmeta::CueCarrierKind::ExternalText;
        result.diagnostic = "External CUE source inspected read-only.";
        return result;
    }
    // A normal playlist entry for an embedded CUE may be a virtual
    // subsong. Such a handle exposes inherited/track-level file_info,
    // NOT the physical audio's complete embedded CUESHEET. Reopen the
    // native decoder for READ-ONLY physical-subsource metadata (index 0).
    // Never grant the virtual metadb handle physical write eligibility.
    djmeta::MetadataDocument metadata;
    if (handle->get_subsong_index() != 0) {
        const auto before = probe_host_file_readonly(source_path);
        if (before.state != HostFileState::ExistingFile ||
            before.source_guard.empty() || before.host_physical_key.empty())
            throw std::invalid_argument(
                "Virtual embedded CUE has no qualified physical read-only source.");
        input_info_reader::ptr reader;
        input_entry::g_open_for_info_read(
            reader, nullptr, source_path.c_str(), fb2k::noAbort);
        file_info_impl physical_info;
        reader->get_info(0, physical_info, fb2k::noAbort);
        metadata = metadata_from_file_info(physical_info);
        const auto after = probe_host_file_readonly(source_path);
        if (after.state != HostFileState::ExistingFile ||
            after.host_physical_key != before.host_physical_key ||
            after.source_guard != before.source_guard)
            throw std::runtime_error(
                "Embedded CUE physical source changed during read-only inspection.");
    } else {
        const auto snapshot = handle->get_info_ref();
        metadata = metadata_from_file_info(snapshot->info());
    }
    const djmeta::MetadataField* cue = nullptr;
    for (const auto& field : metadata.fields) {
        if (!djmeta::is_protected_cue_metadata(field.name)) continue;
        if (cue)
            throw std::invalid_argument("Multiple embedded CUE carriers are ambiguous.");
        cue = &field;
    }
    if (!cue || cue->values.size() != 1 || cue->values.front().empty() ||
        cue->values.front().size() > 8u * 1024u * 1024u)
        throw std::invalid_argument(
            "No unique embedded text CUESHEET is visible on this physical source.");

    result.carrier = djmeta::CueCarrierKind::EmbeddedText;
    result.raw_text = cue->values.front();
    result.diagnostic = "Embedded textual CUESHEET inspected from physical metadata (read-only).";
    return result;
}

} // namespace djmeta_foobar
