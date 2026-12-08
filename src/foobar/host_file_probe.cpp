#include "stdafx.h"
#include "host_file_probe.h"

#include <SDK/filesystem.h>

#include <algorithm>
#include <climits>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>

namespace djmeta_foobar {
namespace {

std::wstring utf8_to_native(std::string_view input) {
    if (input.empty() || input.size() > static_cast<std::size_t>(INT_MAX) ||
        input.find('\0') != std::string_view::npos)
        throw std::invalid_argument("Malformed native file path.");
    const int length = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS,
        input.data(), static_cast<int>(input.size()), nullptr, 0);
    if (length <= 0) throw std::invalid_argument("Native file path is not UTF-8.");
    std::wstring out(static_cast<std::size_t>(length), L'\0');
    if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS,
            input.data(), static_cast<int>(input.size()),
            out.data(), length) != length)
        throw std::invalid_argument("Native file path conversion failed.");
    return out;
}

std::uint64_t time_number(const FILETIME& t) {
    return (static_cast<std::uint64_t>(t.dwHighDateTime) << 32) |
        static_cast<std::uint64_t>(t.dwLowDateTime);
}
std::uint64_t file_number(DWORD high, DWORD low) {
    return (static_cast<std::uint64_t>(high) << 32) |
        static_cast<std::uint64_t>(low);
}

} // namespace

HostFileObservation probe_host_file_readonly(const std::string& path,
    abort_callback* cancel) {
    abort_callback& aborter=cancel?*cancel:fb2k::noAbort;
    aborter.check();
    HostFileObservation out;
    try {
        if (path.empty() || path.find('\0') != std::string::npos) {
            out.detail = "Empty path or embedded NUL.";
            return out;
        }

        // Canonicalize with foobar's own filesystem handler first. URI
        // stripping, ASCII-only case folding and path heuristics are unsafe.
        pfc::string8 canonical, native;
        filesystem::g_get_canonical_path(path.c_str(), canonical);
        aborter.check();
        out.canonical_path = canonical.get_ptr();
        const bool mapped=!out.canonical_path.empty() &&
            filesystem::g_get_native_path(canonical.get_ptr(),native,aborter);
        // The SDK native-path helper may catch an exception and fall back.
        // Never translate cancellation into an unsupported path result.
        aborter.check();
        if (!mapped) {
            out.detail = "foobar cannot resolve a native physical file path.";
            return out;
        }
        const std::wstring native_path = utf8_to_native(native.get_ptr());
        aborter.check();
        const DWORD attrs = GetFileAttributesW(native_path.c_str());
        const DWORD attr_error=attrs==INVALID_FILE_ATTRIBUTES?GetLastError():ERROR_SUCCESS;
        aborter.check();
        if (attrs == INVALID_FILE_ATTRIBUTES) {
            const DWORD error = attr_error;
            if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND) {
                out.state = HostFileState::Missing;
                out.detail = "Physical destination/source is absent.";
            } else {
                out.detail = "Cannot inspect native file attributes.";
            }
            return out;
        }
        if (!valid_native_regular_file_attributes(attrs)) {
            out.detail = "Directory or reparse-point file is not qualified.";
            return out;
        }

        // Minimal read-attributes-only access; no write access or content
        // streaming, no Create/Move/Replace/Delete. FILE_SHARE_DELETE avoids
        // blocking normal foobar operations while the brief probe executes.
        aborter.check();
        const HANDLE file_handle = CreateFileW(native_path.c_str(),
            FILE_READ_ATTRIBUTES,
            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
            nullptr, OPEN_EXISTING,
            FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
        if (file_handle == INVALID_HANDLE_VALUE) {
            aborter.check();
            out.detail = "Cannot open physical file for read-only attributes.";
            return out;
        }
        BY_HANDLE_FILE_INFORMATION native_info{};
        const BOOL have_native_info =
            GetFileInformationByHandle(file_handle, &native_info);
        CloseHandle(file_handle);
        aborter.check();
        if (!have_native_info) {
            out.detail = "Host cannot provide a physical file ID.";
            return out;
        }
        // A last-component symlink/reparse substitute must never inherit
        // the originally inspected physical file's eligibility. The handle
        // was opened without following that reparse point.
        if (!valid_native_regular_file_attributes(native_info.dwFileAttributes)) {
            out.detail = "Physical file became a reparse point or directory.";
            return out;
        }
        const auto index = file_number(native_info.nFileIndexHigh,
                                       native_info.nFileIndexLow);
        // Unsupported virtual/network filesystems can return an absent
        // index with a nonzero volume serial or the reverse. BOTH parts
        // must be usable; a shared zero index is never a source identity.
        if (!valid_native_file_identity(native_info.dwVolumeSerialNumber, index)) {
            out.detail = "Physical file identity is unavailable.";
            return out;
        }

        // Cross-check the OS handle observation with the foobar SDK's own
        // physical filesystem stats. A disagreement may indicate a racing
        // mutation, alias change or unsupported host filesystem.
        constexpr std::uint32_t requested = stats2_size |
            stats2_timestamp | stats2_fileOrFolder | stats2_readOnly;
        const t_filestats2 stats =
            filesystem::g_get_stats2(canonical.get_ptr(),requested,aborter);
        aborter.check();
        if (!stats.haveSize() || !stats.haveTimestamp() ||
            !stats.attrib_valid(t_filestats2::attr_folder) ||
            stats.is_folder() ||
            stats.m_size != file_number(native_info.nFileSizeHigh,
                                        native_info.nFileSizeLow)) {
            out.detail = "foobar and native physical file stats are incomplete or disagree.";
            return out;
        }

        out.host_physical_key = "win-file-v1:" +
            std::to_string(native_info.dwVolumeSerialNumber) + ":" +
            std::to_string(index);
        out.source_guard = out.host_physical_key + ":" +
            std::to_string(stats.m_size) + ":" +
            std::to_string(stats.m_timestamp) + ":" +
            std::to_string(time_number(native_info.ftCreationTime)) + ":" +
            std::to_string(time_number(native_info.ftLastWriteTime)) + ":" +
            std::to_string(native_info.dwFileAttributes);
        out.state = HostFileState::ExistingFile;
        out.detail = "Physical identity and source attributes inspected (read-only).";
    } catch (const foobar2000_io::exception_aborted&) {
        throw;
    } catch (const std::exception&) {
        aborter.check();
        out.detail = "foobar filesystem identity/statistics probe failed.";
    } catch (...) {
        aborter.check();
        out.detail = "Unsupported foobar filesystem probe failure.";
    }
    aborter.check();
    return out;
}

// Observe ALL native parent components, not merely the last file entry:
// a missing target below a junction or a parent replaced between source and
// destination probes must never appear to be a stable raw destination.
// Explicitly no SDK File Operations sanitization, path creation or writes.
HostDestinationParentChain probe_raw_destination_parent_chain_readonly(
    const std::string& literal_candidate,
    const std::string& selected_destination_root,abort_callback* cancel) {
    abort_callback& aborter=cancel?*cancel:fb2k::noAbort;
    aborter.check();
    HostDestinationParentChain out;
    try {
        if(literal_candidate.empty() ||
           literal_candidate.find('\0')!=std::string::npos ||
           selected_destination_root.empty() ||
           selected_destination_root.find('\0')!=std::string::npos)
            throw std::invalid_argument("Empty or NUL raw target/root");
        pfc::string8 canonical,native;
        filesystem::g_get_canonical_path(literal_candidate.c_str(),canonical);
        aborter.check();
        const bool mapped=!canonical.is_empty() &&
            filesystem::g_get_native_path(canonical.get_ptr(),native,aborter);
        aborter.check();
        if(!mapped)
            throw std::invalid_argument("Unsupported native destination");
        out.native_target=utf8_to_native(native.get_ptr());
        pfc::string8 root_canonical,root_native;
        filesystem::g_get_canonical_path(
            selected_destination_root.c_str(),root_canonical);
        aborter.check();
        const bool root_mapped=!root_canonical.is_empty() &&
            filesystem::g_get_native_path(root_canonical.get_ptr(),root_native,aborter);
        aborter.check();
        if(!root_mapped)
            throw std::invalid_argument("Host cannot resolve destination root");
        const std::filesystem::path target(
            std::filesystem::path(out.native_target).lexically_normal());
        std::filesystem::path root(
            std::filesystem::path(utf8_to_native(root_native.get_ptr()))
                .lexically_normal());
        // Windows treats C:\\Library and C:\\Library\\ as the same
        // selected directory. path::lexically_normal() may preserve the
        // latter's trailing separator, whereas target.parent_path() does
        // not. Normalize that harmless difference before comparing.
        if(root!=root.root_path() && !root.has_filename())
            root=root.parent_path();
        if(!target.is_absolute() || !target.has_parent_path() ||
           !root.is_absolute() || root.empty())
            throw std::invalid_argument("Nonabsolute native destination or root");
        out.native_destination_root=root.native();
        // Resolve containment and depth before any native attribute/handle
        // access. Never descend into an unrelated path or through a known
        // non-directory/reparse ancestor just to reject it afterwards.
        std::vector<std::filesystem::path> chain;
        std::filesystem::path parent=target.parent_path();
        bool reached_top=false;
        bool found_selected_root=false;
        for(std::size_t depth=0;depth<64;++depth) {
            aborter.check();
            if(parent.empty()) break;
            chain.push_back(parent);
            if(CompareStringOrdinal(parent.c_str(),-1,
                                    root.c_str(),-1,TRUE)==CSTR_EQUAL)
                found_selected_root=true;
            const auto next=parent.parent_path();
            if(next==parent) {
                reached_top=true;
                break;
            }
            parent=next;
        }
        if(!reached_top) {
            out.rejection="RAW_PARENT_DEPTH_OR_ROOT_UNQUALIFIED";
            return out;
        }
        if(!found_selected_root) {
            out.rejection="RAW_SELECTED_ROOT_NOT_ANCESTOR_OF_TARGET";
            return out;
        }
        found_selected_root=false;
        bool have_existing_ancestor=false;
        bool missing_ancestor=false;
        for(auto it=chain.rbegin();it!=chain.rend();++it) {
            aborter.check();
            HostDestinationAncestor part;
            part.native_path=it->native();
            // Use Windows native filename semantics for spelling/case of
            // the selected root, never a guessed UTF-8 path or raw TF text.
            const bool selected_root_here =
                CompareStringOrdinal(part.native_path.c_str(),-1,
                                     out.native_destination_root.c_str(),-1,
                                     TRUE)==CSTR_EQUAL;
            const DWORD attrs=GetFileAttributesW(part.native_path.c_str());
            const DWORD attr_error=attrs==INVALID_FILE_ATTRIBUTES?GetLastError():ERROR_SUCCESS;
            aborter.check();
            if(attrs==INVALID_FILE_ATTRIBUTES) {
                const DWORD error=attr_error;
                if(error!=ERROR_FILE_NOT_FOUND &&
                   error!=ERROR_PATH_NOT_FOUND) {
                    out.rejection="RAW_PARENT_ATTRIBUTES_UNAVAILABLE";
                    return out;
                }
                // Missing directory is not a permission to create it.
                // Its exact position/name is included in both observations.
                missing_ancestor=true;
            } else {
                if(missing_ancestor) {
                    out.rejection="RAW_PARENT_ANCESTOR_CHANGED_DURING_OBSERVATION";
                    return out;
                }
                if(!(attrs & FILE_ATTRIBUTE_DIRECTORY) ||
                   (attrs & FILE_ATTRIBUTE_REPARSE_POINT)) {
                    out.rejection="RAW_PARENT_NOT_DIRECTORY_OR_REPARSE";
                    return out;
                }
                aborter.check();
                const HANDLE handle=CreateFileW(part.native_path.c_str(),
                    FILE_READ_ATTRIBUTES,
                    FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                    nullptr,OPEN_EXISTING,
                    FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT,
                    nullptr);
                if(handle==INVALID_HANDLE_VALUE) {
                    aborter.check();
                    out.rejection="RAW_PARENT_DIRECTORY_HANDLE_UNAVAILABLE";
                    return out;
                }
                BY_HANDLE_FILE_INFORMATION info{};
                const BOOL valid=GetFileInformationByHandle(handle,&info);
                CloseHandle(handle);
                aborter.check();
                if(!valid ||
                   !(info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) ||
                   (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) {
                    out.rejection="RAW_PARENT_DIRECTORY_REPLACED";
                    return out;
                }
                const auto index=file_number(
                    info.nFileIndexHigh,info.nFileIndexLow);
                if(!valid_native_file_identity(
                    info.dwVolumeSerialNumber,index)) {
                    out.rejection="RAW_PARENT_IDENTITY_UNAVAILABLE";
                    return out;
                }
                part.existing=true;
                part.physical_key="win-dir-v1:"+
                    std::to_string(info.dwVolumeSerialNumber)+":"+
                    std::to_string(index);
                part.guard=part.physical_key+":"+
                    std::to_string(time_number(info.ftCreationTime))+":"+
                    std::to_string(time_number(info.ftLastWriteTime))+":"+
                    std::to_string(info.dwFileAttributes);
                have_existing_ancestor=true;
            }
            if(selected_root_here) {
                // File Operations requires the named root to EXIST; it can
                // create nested pattern folders only after separate consent.
                if(!part.existing) {
                    out.rejection="RAW_SELECTED_DESTINATION_ROOT_MISSING";
                    return out;
                }
                found_selected_root=true;
                // Keep the actually observed target-ancestor spelling,
                // which may differ in case from the separately canonicalized
                // requested root, but still points to the same native path.
                out.native_destination_root=part.native_path;
                out.destination_root_physical_key=part.physical_key;
                out.destination_root_guard=part.guard;
            }
            out.ancestors.push_back(std::move(part));
        }
        // Keep the existing successful witness order (leaf parent first).
        std::reverse(out.ancestors.begin(),out.ancestors.end());
        out.qualified=have_existing_ancestor && found_selected_root;
        if(!out.qualified)
            out.rejection=found_selected_root
                ? "RAW_PARENT_NO_OBSERVED_DIRECTORY"
                : "RAW_SELECTED_ROOT_NOT_ANCESTOR_OF_TARGET";
    } catch(const foobar2000_io::exception_aborted&) {
        throw;
    } catch(const std::exception&) {
        aborter.check();
        out.rejection="RAW_PARENT_NATIVE_RESOLUTION_UNQUALIFIED";
    } catch(...) {
        aborter.check();
        out.rejection="RAW_PARENT_UNSUPPORTED_HOST_FAILURE";
    }
    aborter.check();
    return out;
}

} // namespace djmeta_foobar
