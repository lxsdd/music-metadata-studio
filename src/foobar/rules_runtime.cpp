#include "stdafx.h"
#include "resource.h"
#include "rules_runtime.h"

#include <limits>
#include <new>

namespace djmeta_foobar {
namespace {

std::wstring roaming_rules_path() {
    PWSTR raw = nullptr;
    const HRESULT hr = SHGetKnownFolderPath(FOLDERID_RoamingAppData, KF_FLAG_DEFAULT, nullptr, &raw);
    struct ReleaseFolderString {
        PWSTR value;
        ~ReleaseFolderString() { if(value) CoTaskMemFree(value); }
    } folder{raw};
    if (FAILED(hr) || raw == nullptr) {
        throw std::runtime_error("Could not resolve the shared ruleset location; defaults were not substituted.");
    }

    std::wstring path(raw);
    path += L"\\DJMetadataNormalizer\\ruleset.json";
    return path;
}

} // namespace

#ifdef MMS_DIALOG_DISPATCH_QA
namespace {
bool qa_fail_rules_read_allocation=false;
bool qa_rules_expect_extra_byte=false;
HANDLE qa_rules_read_handle=INVALID_HANDLE_VALUE;
}
#endif

bool read_shared_rules_file(const std::wstring& path, std::string& out) {
    HANDLE handle = CreateFileW(
        path.c_str(),
        GENERIC_READ,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr,
        OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL,
        nullptr);
    if (handle == INVALID_HANDLE_VALUE) {
        const auto error=GetLastError();
        if(error==ERROR_FILE_NOT_FOUND || error==ERROR_PATH_NOT_FOUND) return false;
        throw std::runtime_error("Could not open the shared ruleset (Windows error "+
            std::to_string(error)+"); defaults were not substituted.");
    }

    struct CloseRulesFile {
        HANDLE value;
        ~CloseRulesFile() { CloseHandle(value); }
    } close_file{handle};
#ifdef MMS_DIALOG_DISPATCH_QA
    qa_rules_read_handle=handle;
#endif
    LARGE_INTEGER size{};
    if (!GetFileSizeEx(handle, &size) || size.QuadPart < 0 || size.QuadPart > 16 * 1024 * 1024) {
        throw std::runtime_error("Shared ruleset exceeds the 16 MiB safety limit.");
    }

#ifdef MMS_DIALOG_DISPATCH_QA
    if(qa_rules_expect_extra_byte) ++size.QuadPart;
    if(qa_fail_rules_read_allocation) throw std::bad_alloc{};
#endif
    std::string pending;
    pending.resize(static_cast<std::size_t>(size.QuadPart));
    std::size_t total = 0;
    while (total < pending.size()) {
        const std::size_t chunk = (std::min)(pending.size() - total, static_cast<std::size_t>((std::numeric_limits<DWORD>::max)()));
        const DWORD remaining = static_cast<DWORD>(chunk);
        DWORD read = 0;
        if (!ReadFile(handle, pending.data() + total, remaining, &read, nullptr)) {
            throw std::runtime_error("Could not read the shared ruleset.");
        }
        if (read == 0) throw std::runtime_error("Incomplete shared ruleset. Reload the file.");
        total += static_cast<std::size_t>(read);
    }
    out.swap(pending);
    return true;
}

#ifdef MMS_DIALOG_DISPATCH_QA
#include "../../tests/rules_runtime_original_qa.inl"
#endif

namespace {

std::string load_embedded_rules() {
    HMODULE module = nullptr;
    if (!GetModuleHandleExW(
            GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            reinterpret_cast<LPCWSTR>(&load_embedded_rules),
            &module)) {
        throw std::runtime_error("Could not resolve the component module for embedded rules.");
    }

    HRSRC resource = FindResourceW(module, MAKEINTRESOURCEW(IDR_DEFAULT_RULESET), RT_RCDATA);
    if (!resource) throw std::runtime_error("Embedded default ruleset resource is missing.");

    HGLOBAL loaded = LoadResource(module, resource);
    if (!loaded) throw std::runtime_error("Embedded default ruleset resource could not be loaded.");

    const DWORD size = SizeofResource(module, resource);
    const void* data = LockResource(loaded);
    if (!data && size != 0) throw std::runtime_error("Embedded default ruleset resource could not be read.");

    return std::string(static_cast<const char*>(data), static_cast<std::size_t>(size));
}

std::string narrow_path_for_display(const std::wstring& path) {
    if (path.empty()) return {};
    const int count = WideCharToMultiByte(
        CP_UTF8, WC_ERR_INVALID_CHARS, path.data(), static_cast<int>(path.size()),
        nullptr, 0, nullptr, nullptr);
    if (count <= 0) return "<shared ruleset>";
    std::string out(static_cast<std::size_t>(count), '\0');
    WideCharToMultiByte(
        CP_UTF8, WC_ERR_INVALID_CHARS, path.data(), static_cast<int>(path.size()),
        out.data(), count, nullptr, nullptr);
    return out;
}

} // namespace

loaded_rules_text load_rules_text() {
    const std::wstring shared_path = roaming_rules_path();
    std::string shared;
    if (read_shared_rules_file(shared_path, shared)) {
        return {std::move(shared), narrow_path_for_display(shared_path)};
    }
    return {load_embedded_rules(), "embedded default ruleset"};
}

} // namespace djmeta_foobar
