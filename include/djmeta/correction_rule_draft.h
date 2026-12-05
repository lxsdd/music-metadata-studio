#pragma once

// An explicit, detached draft. Never installs a rule or changes a revision.
#include "djmeta/track_review.h"
#include "djmeta/rule_loader.h"
#include <limits>
#include <algorithm>

namespace djmeta {
inline std::string correction_rule_draft_id(std::string_view field,
    std::string_view original,std::string_view replacement) {
    // Own the complete vector through fingerprinting, including in optimized
    // GCC builds; no nested initializer-list temporary crosses this boundary.
    MetadataField identity_field;
    identity_field.name=field;
    identity_field.values.emplace_back(original);
    identity_field.values.emplace_back(replacement);
    MetadataDocument identity;
    identity.fields.push_back(std::move(identity_field));
    return "user.correction."+fingerprint(identity);
}

inline Rule draft_rule_from_correction(const MetadataDocument& original,
    const AnalysisResult& analysis,const std::vector<ReviewDecision>& decisions,
    std::size_t proposal_index,const std::vector<Rule>& active_rules) {
    if(original.fields.size()>128 || analysis.proposals.size()>128 ||
       proposal_index>=analysis.proposals.size() || decisions.size()!=analysis.proposals.size() ||
       decisions[proposal_index].action!=ReviewAction::ManualValue || active_rules.size()>512)
        throw std::invalid_argument("Select one manually corrected scalar proposal first.");
    (void)project_explicit_review_decisions(original,analysis,decisions);
    const auto& proposal=analysis.proposals[proposal_index];
    const auto& value=decisions[proposal_index].manual_value;
    if(!scalar_manual_review_target(original,analysis,proposal_index,proposal.field) ||
       proposal.field.size()>128 || proposal.field=="*" ||
       !valid_manual_review_value(proposal.field) || proposal.original_value.size()>512 || value.size()>512 ||
       !valid_manual_review_value(value) || value==proposal.original_value)
        throw std::invalid_argument("A rule draft needs one changed scalar value; duplicate, multivalue and protected fields are excluded.");
    Rule rule;
    // Length-prefixed fingerprinting distinguishes field/value boundaries.
    rule.id=correction_rule_draft_id(proposal.field,proposal.original_value,value);
    rule.enabled=false;
    for(const auto& active:active_rules) {
        if(active.id==rule.id) throw std::invalid_argument("This correction rule ID already exists; edit the existing rule instead.");
        if(active.priority==(std::numeric_limits<int>::max)())
            throw std::invalid_argument("No later rule priority is available.");
        rule.priority=(std::max)(rule.priority,active.priority+1);
    }
    rule.fields={proposal.field}; rule.match=MatchKind::Exact;
    rule.match_value=proposal.original_value; rule.case_sensitive=true;
    rule.transform=TransformKind::ReplaceWith; rule.replacement=value;
    rule.safety=SafetyClass::Review;
    rule.rationale="Explicit manual correction; exact scalar alias requires human review.";
    rule.source_kind="user_correction"; rule.source_reference="Studio explicit correction draft";
    return rule;
}

inline void require_detached_correction_rule(const Rule& draft) {
    if(draft.enabled || draft.fields.size()!=1 || draft.fields[0].empty() ||
       draft.fields[0].size()>128 || draft.fields[0]=="*" ||
       !valid_manual_review_value(draft.fields[0]) || is_protected_cue_metadata(draft.fields[0]) ||
       draft.match!=MatchKind::Exact || !draft.case_sensitive ||
       draft.transform!=TransformKind::ReplaceWith || draft.safety!=SafetyClass::Review ||
       draft.match_value.size()>512 || draft.replacement.size()>512 ||
       !valid_manual_review_value(draft.match_value) || !valid_manual_review_value(draft.replacement) ||
       draft.match_value==draft.replacement)
        throw std::invalid_argument("Invalid detached correction rule draft.");
    const auto expected_id=correction_rule_draft_id(draft.fields[0],draft.match_value,draft.replacement);
    if(draft.priority<0 || draft.source_kind!="user_correction" ||
       draft.rationale.size()>512 || !valid_manual_review_value(draft.rationale) ||
       draft.source_reference.size()>512 || !valid_manual_review_value(draft.source_reference) ||
       draft.id!=expected_id)
        throw std::invalid_argument("Correction draft identity or provenance is invalid.");
}

// Standard schema-v1 envelope for review/transfer only. Its one rule remains
// disabled, and this detached revision never replaces an active revision.
inline std::string serialize_correction_rule_draft(const Rule& draft) {
    require_detached_correction_rule(draft);
    const auto quote=[](std::string_view value) {
        std::string out="\"";
        constexpr char hex[]="0123456789abcdef";
        for(const unsigned char c:value) {
            if(c=='"' || c=='\\') { out+='\\'; out+=static_cast<char>(c); }
            else if(c<0x20) { out+="\\u00"; out+=hex[c>>4]; out+=hex[c&15]; }
            else out+=static_cast<char>(c);
        }
        out+='"'; return out;
    };
    std::string json="{\n  \"schema_version\": 1,\n  \"ruleset_id\": \"studio.detached-correction-draft\",\n"
        "  \"revision\": \"draft-only-v1\",\n  \"rules\": [{\n    \"id\": "+quote(draft.id)+
        ",\n    \"enabled\": false,\n    \"priority\": "+std::to_string(draft.priority)+
        ",\n    \"fields\": ["+quote(draft.fields[0])+"],\n    \"match\": {\"kind\": \"exact\", \"value\": "+
        quote(draft.match_value)+", \"case_sensitive\": true},\n"
        "    \"transform\": {\"kind\": \"replace_with\", \"replacement\": "+quote(draft.replacement)+"},\n"
        "    \"safety\": \"REVIEW\",\n    \"source\": {\"kind\": \"user_correction\", \"rationale\": "+
        quote(draft.rationale)+", \"reference\": "+quote(draft.source_reference)+"}\n  }]\n}\n";
    // Use the canonical strict parser, never a parallel rules import format.
    const auto parsed=parse_ruleset_json(json);
    if(parsed.schema_version!=1 || parsed.rules.size()!=1 || parsed.rules[0].enabled)
        throw std::invalid_argument("Detached rule transfer did not round-trip safely.");
    return json;
}

struct CorrectionRuleSample { MetadataDocument original; bool physical=false; };
struct CorrectionRuleImpact {
    std::size_t examined=0,excluded=0,exact_matches=0,effective_changes=0,shadowed=0,indirect_matches=0;
    std::vector<std::size_t> matching_sources,affected_sources;
};

// Run the SAME engine and active ordering, restricted to this scalar field.
// Ineligible originals are counted, never flattened or silently rewritten.
inline CorrectionRuleImpact preview_correction_rule_impact(const Rule& draft,
    const std::vector<Rule>& active_rules,const std::vector<CorrectionRuleSample>& samples) {
    require_detached_correction_rule(draft);
    if(samples.empty() || samples.size()>128 || active_rules.size()>512)
        throw std::invalid_argument("Oversized detached correction draft preview.");
    for(const auto& active:active_rules)
        if(active.id==draft.id || active.priority>=draft.priority)
            throw std::invalid_argument("Correction draft ID or priority conflicts with active rules.");
    auto simulated=active_rules;
    auto enabled=draft; enabled.enabled=true; simulated.push_back(std::move(enabled));
    CorrectionRuleImpact result;
    for(std::size_t source=0;source<samples.size();++source) {
        const auto& sample=samples[source];
        const MetadataField* scalar=nullptr;
        bool eligible=sample.physical && sample.original.fields.size()<=128;
        if(!eligible) { ++result.excluded; continue; }
        for(const auto& field:sample.original.fields) {
            if(!same_review_field_name(field.name,draft.fields[0])) continue;
            if(scalar) { eligible=false; break; }
            scalar=&field;
        }
        if(!eligible || !scalar || scalar->values.size()!=1 || scalar->values[0].size()>512 ||
           !valid_manual_review_value(scalar->values[0])) { ++result.excluded; continue; }
        ++result.examined;
        const bool original_match=scalar->values[0]==draft.match_value;
        if(original_match) { ++result.exact_matches; result.matching_sources.push_back(source); }
        const MetadataDocument input{{*scalar}};
        const auto before=Engine{}.analyze(input,active_rules,"detached-impact");
        const auto after=Engine{}.analyze(input,simulated,"detached-impact");
        if(after.canonical_preview!=before.canonical_preview) {
            ++result.effective_changes; result.affected_sources.push_back(source);
            if(!original_match) ++result.indirect_matches;
        }
        if(original_match && after.canonical_preview.fields[0].values[0]!=draft.replacement) ++result.shadowed;
    }
    return result;
}
} // namespace djmeta
