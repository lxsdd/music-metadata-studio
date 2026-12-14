#pragma once
// Read-only original textual tags. Coordinates refer to the SDK metadata
// vector, never a sorted row number or a delimiter-flattened display value.
#include "field_evidence_receipt.h"
#include <set>
#include <utility>

namespace djmeta_foobar {
inline constexpr unsigned kNativeOriginalTagCopyCommand=41545u;
inline constexpr unsigned kNativeOriginalTagSelectCommand=41546u;
struct NativeOriginalTagReceiptRow {
    std::size_t field_index=0;
    std::wstring field;
    std::vector<std::wstring> values;
};
inline std::optional<std::wstring> native_render_original_tag_receipt(
    std::size_t source,const std::vector<NativeOriginalTagReceiptRow>& rows) {
    if(source>=1000000 || rows.empty() || rows.size()>128) return std::nullopt;
    std::wstring out=L"Music Metadata Studio - original physical textual tags (read-only)\r\n"
        L"Physical source #: "+std::to_wstring(source+1)+L"\r\n";
    std::set<std::size_t> seen;
    const auto line=[&](std::wstring_view label,std::wstring_view value) {
        out+=label; out+=native_evidence_receipt_escape(value); out+=L"\r\n";
        if(out.size()>1024u*1024u) throw std::length_error("Original tag receipt too large");
    };
    try {
        for(const auto& row:rows) {
            if(row.field_index>=10000 || row.field.empty() || row.values.size()>128 ||
               !seen.insert(row.field_index).second) return std::nullopt;
            out+=L"\r\nOriginal field #"+std::to_wstring(row.field_index+1)+L"\r\n";
            line(L"Field: ",row.field);
            out+=L"Original value count: "+std::to_wstring(row.values.size())+L"\r\n";
            for(std::size_t value=0;value<row.values.size();++value)
                line(L"Original["+std::to_wstring(value+1)+L"]: ",row.values[value]);
        }
        out+=L"\r\nOnly selected original fields are listed, in display order. "
            L"Other fields are omitted, not deleted. Repeated names and ordered values remain separate.\r\n"
            L"This receipt covers textual metadata, not artwork, ReplayGain or audio. "
            L"No tag, CUE or file change was authorized or performed.\r\n";
        return out.size()<=1024u*1024u?std::optional<std::wstring>(std::move(out)):std::nullopt;
    } catch(const std::length_error&) { return std::nullopt; }
}
} // namespace djmeta_foobar
