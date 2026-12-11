#pragma once
// Read-only rendering of selected normalizer proposals, not a tag postimage
// or an execution receipt. Reuse the existing exact-character escaping.
#include "field_evidence_receipt.h"
#include "djmeta/review_decisions.h"
#include "djmeta/rule_loader.h"
#include <algorithm>

namespace djmeta_foobar {
inline constexpr unsigned kNativeReviewReceiptCommand=41542u;
inline constexpr unsigned kNativeReviewSelectVisibleCommand=41543u;
inline constexpr unsigned kNativeReviewPendingFilterCommand=41544u;
inline constexpr unsigned kNativeCorrectionRuleDraftCommand=41547u;
inline constexpr unsigned kNativeCorrectionRuleJsonCommand=41548u;
inline constexpr unsigned kNativeClipboardRuleImpactCommand=41549u;
inline constexpr unsigned kNativeRuleInventoryCommand=41550u;
inline constexpr unsigned kNativeRuleInventoryViewCommand=41551u;
inline constexpr unsigned kNativeCorrectionRuleViewCommand=41552u;
inline constexpr unsigned kNativeClipboardRuleViewCommand=41553u;
inline constexpr unsigned kNativeRuleEnabledViewCommand=41554u;
inline constexpr unsigned kNativeRuleDisabledViewCommand=41555u;
inline constexpr unsigned kNativeRuleSafeViewCommand=41556u;
inline constexpr unsigned kNativeRuleConfidentViewCommand=41557u;
inline constexpr unsigned kNativeRuleReviewViewCommand=41558u;
inline constexpr unsigned kNativeCorrectionRuleEditCommand=41559u;
inline constexpr unsigned kNativeClipboardRuleEditCommand=41560u;
inline constexpr unsigned kNativeRuleBrowserCommand=41561u;

enum class NativeRuleInventoryFilter { All, Enabled, Disabled, Safe, Confident, Review };
inline std::optional<NativeRuleInventoryFilter> native_rule_inventory_view_filter(unsigned command) {
    switch(command) {
    case kNativeRuleInventoryViewCommand:return NativeRuleInventoryFilter::All;
    case kNativeRuleEnabledViewCommand:return NativeRuleInventoryFilter::Enabled;
    case kNativeRuleDisabledViewCommand:return NativeRuleInventoryFilter::Disabled;
    case kNativeRuleSafeViewCommand:return NativeRuleInventoryFilter::Safe;
    case kNativeRuleConfidentViewCommand:return NativeRuleInventoryFilter::Confident;
    case kNativeRuleReviewViewCommand:return NativeRuleInventoryFilter::Review;
    default:return std::nullopt;
    }
}
inline const wchar_t* native_rule_inventory_filter_label(NativeRuleInventoryFilter filter) {
    switch(filter) {
    case NativeRuleInventoryFilter::All:return L"All";
    case NativeRuleInventoryFilter::Enabled:return L"Enabled";
    case NativeRuleInventoryFilter::Disabled:return L"Disabled";
    case NativeRuleInventoryFilter::Safe:return L"SAFE";
    case NativeRuleInventoryFilter::Confident:return L"CONFIDENT";
    case NativeRuleInventoryFilter::Review:return L"REVIEW";
    default:return nullptr;
    }
}
inline bool native_rule_inventory_matches(const djmeta::Rule& rule,NativeRuleInventoryFilter filter) {
    switch(filter) {
    case NativeRuleInventoryFilter::All:return true;
    case NativeRuleInventoryFilter::Enabled:return rule.enabled;
    case NativeRuleInventoryFilter::Disabled:return !rule.enabled;
    case NativeRuleInventoryFilter::Safe:return rule.safety==djmeta::SafetyClass::Safe;
    case NativeRuleInventoryFilter::Confident:return rule.safety==djmeta::SafetyClass::Confident;
    case NativeRuleInventoryFilter::Review:return rule.safety==djmeta::SafetyClass::Review;
    default:return false;
    }
}

inline std::vector<const djmeta::Rule*> native_rule_inventory_order(const djmeta::Ruleset& rules) {
    std::vector<const djmeta::Rule*> ordered;
    ordered.reserve(rules.rules.size());
    for(const auto& rule:rules.rules) ordered.push_back(&rule);
    std::stable_sort(ordered.begin(),ordered.end(),[](const auto* lhs,const auto* rhs) {
        if(lhs->priority!=rhs->priority) return lhs->priority<rhs->priority;
        return lhs->id<rhs->id;
    });
    return ordered;
}

inline bool native_rule_browser_query_valid(std::wstring_view query) {
    return query.size()<=128 && std::none_of(query.begin(),query.end(),
        [](wchar_t ch) { return ch<32 || ch==127; });
}
inline bool native_rule_browser_contains(std::wstring_view value,std::wstring_view query) {
    const auto fold=[](wchar_t ch) {
        return ch>=L'A' && ch<=L'Z' ? static_cast<wchar_t>(ch-L'A'+L'a') : ch;
    };
    return query.empty() || std::search(value.begin(),value.end(),query.begin(),query.end(),
        [&](wchar_t lhs,wchar_t rhs) { return fold(lhs)==fold(rhs); })!=value.end();
}
template<typename ToWide>
bool native_rule_browser_matches(const djmeta::Rule& rule,NativeRuleInventoryFilter filter,
    std::wstring_view query,ToWide&& wide) {
    if(!native_rule_inventory_matches(rule,filter)) return false;
    if(query.empty()) return true;
    const auto matches=[&](const std::string& value) {
        return native_rule_browser_contains(wide(value),query);
    };
    return matches(rule.id) || matches(rule.rationale) || matches(rule.source_kind) ||
        matches(rule.source_reference) || matches(rule.match_value) || matches(rule.replacement) ||
        std::any_of(rule.fields.begin(),rule.fields.end(),matches);
}

// Present the captured canonical ruleset, including disabled rules, in the
// engine's priority/ID order. No source track, rules file path or decision
// is part of this receipt. Convert text through the caller's UTF-8 adapter.
template <typename ToWide>
std::optional<std::wstring> native_render_rule_inventory(
    const djmeta::Ruleset& rules,ToWide&& wide,
    NativeRuleInventoryFilter filter=NativeRuleInventoryFilter::All,
    std::wstring_view query={},std::string_view selected_id={}) {
    const auto* filter_label=native_rule_inventory_filter_label(filter);
    if(!filter_label || !native_rule_browser_query_valid(query)) return std::nullopt;
    if(rules.id.empty() || rules.revision.empty() || rules.rules.size()>512 ||
       (rules.schema_version!=1 && rules.schema_version!=2)) return std::nullopt;
    const auto ordered=native_rule_inventory_order(rules);
    const auto enabled=std::count_if(ordered.begin(),ordered.end(),
        [](const auto* r) { return r->enabled; });
    std::wstring out=L"Music Metadata Studio - captured normalization rule inventory\r\n";
    const auto line=[&](std::wstring_view label,std::wstring_view value) {
        out.append(label); out+=native_evidence_receipt_escape(value); out+=L"\r\n";
        if(out.size()>256u*1024u) throw std::length_error("Rule inventory too large.");
    };
    try {
        line(L"Ruleset ID: ",wide(rules.id));
        line(L"Revision: ",wide(rules.revision));
        line(L"Schema: ",std::to_wstring(rules.schema_version));
        line(L"Configured rules: ",std::to_wstring(ordered.size()));
        line(L"Enabled: ",std::to_wstring(enabled));
        line(L"Disabled: ",std::to_wstring(ordered.size()-static_cast<std::size_t>(enabled)));
        const auto matches=[&](const auto* rule) {
            return native_rule_browser_matches(*rule,filter,query,wide);
        };
        const auto shown=std::count_if(ordered.begin(),ordered.end(),matches);
        if(!selected_id.empty() && std::count_if(ordered.begin(),ordered.end(),
            [&](const auto* rule) { return matches(rule) && rule->id==selected_id; })!=1)
            return std::nullopt;
        if(filter!=NativeRuleInventoryFilter::All || !query.empty() || !selected_id.empty()) {
            line(L"Display filter: ",filter_label);
            if(!query.empty()) line(L"Search (ASCII case-insensitive): ",query);
            if(!selected_id.empty()) {
                line(L"Selected rule: ",wide(std::string(selected_id)));
                line(L"Matching rules: ",std::to_wstring(shown));
                line(L"Shown rules: ",L"1");
            } else line(L"Shown rules: ",std::to_wstring(shown));
            if(!shown) out+=L"\r\nNo configured rules match this display filter.\r\n";
        }
        std::size_t ordinal=0,execution=0;
        for(const auto* rule:ordered) {
            if(rule->id.empty() || rule->fields.empty() || rule->fields.size()>128)
                return std::nullopt;
            const wchar_t* safety=nullptr;
            switch(rule->safety) {
            case djmeta::SafetyClass::Safe:safety=L"SAFE";break;
            case djmeta::SafetyClass::Confident:safety=L"CONFIDENT";break;
            case djmeta::SafetyClass::Review:safety=L"REVIEW";break;
            default:return std::nullopt;
            }
            const wchar_t* match=nullptr;
            switch(rule->match) {
            case djmeta::MatchKind::Always:match=L"Always";break;
            case djmeta::MatchKind::Exact:match=L"Exact";break;
            default:return std::nullopt;
            }
            const wchar_t* transform=nullptr;
            switch(rule->transform) {
            case djmeta::TransformKind::NormalizeUnicodeWhitespace:transform=L"Normalize Unicode whitespace";break;
            case djmeta::TransformKind::TrimWhitespace:transform=L"Trim whitespace";break;
            case djmeta::TransformKind::CollapseWhitespace:transform=L"Collapse whitespace";break;
            case djmeta::TransformKind::ReplaceWith:transform=L"Replace with";break;
            default:return std::nullopt;
            }
            ++ordinal;
            if(rule->enabled) ++execution;
            // Keep canonical positions, including rules hidden by the view.
            if(!matches(rule) || (!selected_id.empty() && rule->id!=selected_id)) continue;
            out+=L"\r\nRule #"+std::to_wstring(ordinal)+L"\r\n";
            line(L"ID: ",wide(rule->id));
            line(L"Priority: ",std::to_wstring(rule->priority));
            line(L"State: ",rule->enabled ? L"Enabled" : L"Disabled");
            if(rule->enabled) line(L"Execution order: ",std::to_wstring(execution));
            line(L"Safety: ",safety);
            for(const auto& field:rule->fields) line(L"Field: ",wide(field));
            line(L"Match: ",match);
            if(rule->match==djmeta::MatchKind::Exact) {
                line(L"Case sensitive: ",rule->case_sensitive?L"Yes":L"No (ASCII)");
                line(L"Match value: ",wide(rule->match_value));
            }
            line(L"Transform: ",transform);
            if(rule->transform==djmeta::TransformKind::ReplaceWith)
                line(L"Replacement: ",wide(rule->replacement));
            line(L"Reason: ",wide(rule->rationale));
            line(L"Source kind: ",wide(rule->source_kind));
        }
        if(filter!=NativeRuleInventoryFilter::All || !query.empty() || !selected_id.empty())
            out+=L"\r\nFiltered rules are omitted from this display only. Counts and rule numbers refer to the full captured ruleset.\r\n";
        out+=L"\r\nConfigured scope is not a guarantee of application: structural and no-op guards still apply. "
             L"Disabled rules do not execute. This is a read-only inventory, not an importable ruleset or approval.\r\n";
        return out.size()<=256u*1024u ? std::optional<std::wstring>(std::move(out)) : std::nullopt;
    } catch(const std::length_error&) { return std::nullopt; }
}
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
