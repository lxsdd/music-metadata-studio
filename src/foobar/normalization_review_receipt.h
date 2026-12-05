#pragma once
// Read-only rendering of selected normalizer proposals, not a tag postimage
// or an execution receipt. Reuse the existing exact-character escaping.
#include "field_evidence_receipt.h"
#include "djmeta/review_decisions.h"

namespace djmeta_foobar {
inline constexpr unsigned kNativeReviewReceiptCommand=41542u;
inline constexpr unsigned kNativeReviewSelectVisibleCommand=41543u;
inline constexpr unsigned kNativeReviewPendingFilterCommand=41544u;
inline constexpr unsigned kNativeCorrectionRuleDraftCommand=41547u;
inline constexpr unsigned kNativeCorrectionRuleJsonCommand=41548u;
inline constexpr unsigned kNativeClipboardRuleImpactCommand=41549u;
struct NativeReviewReceiptRow {
    std::size_t proposal=0,field_index=0,value_index=0;
    std::wstring field,original,proposed,effective;
    djmeta::SafetyClass safety=djmeta::SafetyClass::Review;
    djmeta::ReviewAction decision=djmeta::ReviewAction::Pending;
    std::vector<std::wstring> rules,reasons;
};
inline std::optional<std::wstring> native_render_normalization_receipt(
    std::size_t source,std::wstring_view revision,
    const std::vector<NativeReviewReceiptRow>& rows) {
    if(source>=1000000 || revision.empty() || rows.empty() || rows.size()>128) return std::nullopt;
    std::wstring out=L"Music Metadata Studio - read-only normalization review\r\n"
        L"Physical source #: "+std::to_wstring(source+1)+L"\r\n";
    const auto line=[&](std::wstring_view name,std::wstring_view value) {
        out.append(name); out+=native_evidence_receipt_escape(value); out+=L"\r\n";
        if(out.size()>1024u*1024u) throw std::length_error("Review receipt too large");
    };
    try {
        line(L"Ruleset revision: ",revision);
        for(const auto& row:rows) {
            if(row.field.empty() || row.proposal>=1000000 || row.field_index>=1000000 ||
               row.value_index>=1000000 || row.rules.empty() || row.rules.size()>128 ||
               row.reasons.size()>128) return std::nullopt;
            const wchar_t* safety=nullptr;
            switch(row.safety) {
            case djmeta::SafetyClass::Safe:safety=L"SAFE";break;
            case djmeta::SafetyClass::Confident:safety=L"CONFIDENT";break;
            case djmeta::SafetyClass::Review:safety=L"REVIEW";break;
            default:return std::nullopt;
            }
            const wchar_t* decision=nullptr;
            switch(row.decision) {
            case djmeta::ReviewAction::Pending:decision=L"Pending";break;
            case djmeta::ReviewAction::Accept:decision=L"Accept (preview only)";break;
            case djmeta::ReviewAction::Reject:decision=L"Reject / keep original";break;
            case djmeta::ReviewAction::ManualValue:decision=L"Manual replacement (preview only)";break;
            default:return std::nullopt;
            }
            out+=L"\r\nProposal #"+std::to_wstring(row.proposal+1)+
                L"; original field #"+std::to_wstring(row.field_index+1)+
                L"; ordered value #"+std::to_wstring(row.value_index+1)+L"\r\n";
            line(L"Field: ",row.field); line(L"Original: ",row.original);
            line(L"Rule proposal: ",row.proposed); line(L"Current preview value: ",row.effective);
            line(L"Safety: ",safety); line(L"Decision: ",decision);
            for(const auto& rule:row.rules) line(L"Rule ID: ",rule);
            for(const auto& reason:row.reasons) line(L"Reason: ",reason);
        }
        out+=L"\r\nOnly the selected proposal values are listed, in display order. "
            L"Field/value numbers preserve original occurrence identity; other values are omitted, not deleted.\r\n"
            L"Classification and review decisions are not write authorization. No tag, CUE or file operation was performed.\r\n";
        return out.size()<=1024u*1024u?std::optional<std::wstring>(std::move(out)):std::nullopt;
    } catch(const std::length_error&) { return std::nullopt; }
}
} // namespace djmeta_foobar
