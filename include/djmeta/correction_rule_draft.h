#pragma once

// An explicit, detached draft. Never installs a rule or changes a revision.
#include "djmeta/track_review.h"
#include "djmeta/rule_loader.h"
#include <limits>
#include <algorithm>
#include <optional>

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

// A detached transfer is untrusted input, never a request to activate rules.
// Keep the canonical parser and admit only the one-rule preview envelope.
inline Rule parse_correction_rule_draft_transfer(std::string_view json) {
    if(json.empty() || json.size()>16384)
        throw std::invalid_argument("Correction draft JSON must contain 1-16384 UTF-8 bytes.");
    const auto parsed=parse_ruleset_json(json);
    if(parsed.schema_version!=1 || parsed.id!="studio.detached-correction-draft" ||
       parsed.revision!="draft-only-v1" || parsed.rules.size()!=1)
        throw std::invalid_argument("Use one disabled Studio correction draft in the supported transfer version.");
    require_detached_correction_rule(parsed.rules[0]);
    return parsed.rules[0];
}

// Shared admission for detached editing and impact: never silently rebase
// a stale draft's priority or permit a colliding rule identity.
inline void require_detached_correction_rule_context(const Rule& draft,
    const std::vector<Rule>& active_rules) {
    require_detached_correction_rule(draft);
    if(active_rules.size()>512)
        throw std::invalid_argument("Oversized detached correction draft context.");
    for(const auto& active:active_rules)
        if(active.id==draft.id || active.priority>=draft.priority)
            throw std::invalid_argument("Correction draft ID or priority conflicts with active rules.");
}

// Detached editor contract: only the replacement may change. The exact
// original match, field, priority, provenance and disabled REVIEW status
// remain fixed. A changed value gets its canonical new content identity.
// Neither input nor active rules are mutable through this operation.
inline Rule revise_detached_correction_rule(const Rule& draft,
    std::string_view replacement,const std::vector<Rule>& active_rules) {
    require_detached_correction_rule_context(draft,active_rules);
    if(replacement.size()>512 || !valid_manual_review_value(replacement) ||
       replacement==draft.match_value)
        throw std::invalid_argument("A revised correction needs one changed scalar replacement.");
    // Validate the old envelope even on an exact no-op; an untrusted
    // detached value must not escape the same canonical transfer contract.
    (void)serialize_correction_rule_draft(draft);
    if(replacement==draft.replacement) return draft;
    auto revised=draft;
    revised.replacement=replacement;
    revised.id=correction_rule_draft_id(revised.fields[0],revised.match_value,revised.replacement);
    require_detached_correction_rule_context(revised,active_rules);
    (void)serialize_correction_rule_draft(revised);
    return revised;
}

struct CorrectionRuleSample { MetadataDocument original; bool physical=false; };
enum class CorrectionRuleImpactStatus {
    UnqualifiedSource, TooManyFields, MissingField, DuplicateField, NonScalarField,
    UnsafeValue, NoMatch, ExactChange, AlreadyDesired, Shadowed, IndirectChange
};
inline const char* correction_rule_impact_status_label(CorrectionRuleImpactStatus status) {
    switch(status) {
    case CorrectionRuleImpactStatus::UnqualifiedSource:return "Excluded: nonphysical or unqualified source";
    case CorrectionRuleImpactStatus::TooManyFields:return "Excluded: field count exceeds preview limit";
    case CorrectionRuleImpactStatus::MissingField:return "Excluded: field is absent";
    case CorrectionRuleImpactStatus::DuplicateField:return "Excluded: field name is duplicated";
    case CorrectionRuleImpactStatus::NonScalarField:return "Excluded: empty or multivalue field";
    case CorrectionRuleImpactStatus::UnsafeValue:return "Excluded: unsafe or overlong original value";
    case CorrectionRuleImpactStatus::NoMatch:return "No draft effect: no matching value";
    case CorrectionRuleImpactStatus::ExactChange:return "Exact original match: draft changes active preview";
    case CorrectionRuleImpactStatus::AlreadyDesired:return "No draft effect: active rules already yield replacement";
    case CorrectionRuleImpactStatus::Shadowed:return "Exact original match: blocked by earlier transformations";
    case CorrectionRuleImpactStatus::IndirectChange:return "Additional change: matches only after earlier transformations";
    }
    throw std::invalid_argument("Unknown correction-rule impact status.");
}
struct CorrectionRuleImpactRow {
    std::size_t source_index=0;
    CorrectionRuleImpactStatus status=CorrectionRuleImpactStatus::UnqualifiedSource;
    // Absent for excluded sources: never flatten unknown or multivalue originals.
    std::optional<std::string> original,active_preview,draft_preview;
    std::optional<std::string> active_second_pass,draft_second_pass;
    std::vector<std::string> active_first_rules,active_second_rules,draft_first_rules,draft_second_rules;
};
struct CorrectionRuleImpact {
    std::size_t examined=0,excluded=0,exact_matches=0,effective_changes=0,shadowed=0,indirect_matches=0;
    std::size_t active_non_idempotent=0,draft_non_idempotent=0;
    std::vector<std::size_t> matching_sources,affected_sources;
    std::vector<CorrectionRuleImpactRow> rows;
};

// Run the SAME engine and active ordering, restricted to this scalar field.
// Every captured source has one ordered explanation; no source is omitted.
inline CorrectionRuleImpact preview_correction_rule_impact(const Rule& draft,
    const std::vector<Rule>& active_rules,const std::vector<CorrectionRuleSample>& samples) {
    require_detached_correction_rule_context(draft,active_rules);
    if(samples.empty() || samples.size()>128)
        throw std::invalid_argument("Oversized detached correction draft preview.");
    auto simulated=active_rules;
    auto enabled=draft; enabled.enabled=true; simulated.push_back(std::move(enabled));
    CorrectionRuleImpact result;
    result.rows.reserve(samples.size());
    for(std::size_t source=0;source<samples.size();++source) {
        const auto& sample=samples[source];
        CorrectionRuleImpactRow row; row.source_index=source;
        const auto exclude=[&](CorrectionRuleImpactStatus status) {
            ++result.excluded; row.status=status; result.rows.push_back(std::move(row));
        };
        if(!sample.physical) { exclude(CorrectionRuleImpactStatus::UnqualifiedSource); continue; }
        if(sample.original.fields.size()>128) { exclude(CorrectionRuleImpactStatus::TooManyFields); continue; }
        const MetadataField* scalar=nullptr;
        bool duplicate=false;
        for(const auto& field:sample.original.fields) {
            if(!same_review_field_name(field.name,draft.fields[0])) continue;
            if(scalar) { duplicate=true; break; }
            scalar=&field;
        }
        if(duplicate) { exclude(CorrectionRuleImpactStatus::DuplicateField); continue; }
        if(!scalar) { exclude(CorrectionRuleImpactStatus::MissingField); continue; }
        if(scalar->values.size()!=1) { exclude(CorrectionRuleImpactStatus::NonScalarField); continue; }
        if(scalar->values[0].size()>512 || !valid_manual_review_value(scalar->values[0])) {
            exclude(CorrectionRuleImpactStatus::UnsafeValue); continue;
        }
        ++result.examined;
        const bool original_match=scalar->values[0]==draft.match_value;
        if(original_match) { ++result.exact_matches; result.matching_sources.push_back(source); }
        MetadataDocument input;
        input.fields.push_back(*scalar);
        const auto before=Engine{}.analyze(input,active_rules,"detached-impact");
        const auto after=Engine{}.analyze(input,simulated,"detached-impact");
        row.original=scalar->values[0];
        row.active_preview=before.canonical_preview.fields[0].values[0];
        row.draft_preview=after.canonical_preview.fields[0].values[0];
        if(row.active_preview->size()>512 || row.draft_preview->size()>512 ||
           !valid_manual_review_value(*row.active_preview) || !valid_manual_review_value(*row.draft_preview))
            throw std::invalid_argument("An existing rule produces an unsafe or oversized impact value; no partial report is available.");
        // Exactly one diagnostic re-analysis of each proposed postimage.
        // Never iterate to a fixed point or change the configured ordering.
        const auto active_repeat=Engine{}.analyze(before.canonical_preview,active_rules,"detached-impact");
        const auto draft_repeat=Engine{}.analyze(after.canonical_preview,simulated,"detached-impact");
        row.active_second_pass=active_repeat.canonical_preview.fields[0].values[0];
        row.draft_second_pass=draft_repeat.canonical_preview.fields[0].values[0];
        if(row.active_second_pass->size()>512 || row.draft_second_pass->size()>512 ||
           !valid_manual_review_value(*row.active_second_pass) ||
           !valid_manual_review_value(*row.draft_second_pass))
            throw std::invalid_argument("A second rule pass produces an unsafe or oversized impact value.");
        const auto ids=[](const AnalysisResult& pass) {
            std::vector<std::string> result;
            for(const auto& change:pass.changes) result.push_back(change.rule_id);
            return result;
        };
        row.active_first_rules=ids(before); row.active_second_rules=ids(active_repeat);
        row.draft_first_rules=ids(after); row.draft_second_rules=ids(draft_repeat);
        if(row.active_preview!=row.active_second_pass) ++result.active_non_idempotent;
        if(row.draft_preview!=row.draft_second_pass) ++result.draft_non_idempotent;
        const bool changed=row.active_preview!=row.draft_preview;
        if(changed) {
            ++result.effective_changes; result.affected_sources.push_back(source);
            if(!original_match) ++result.indirect_matches;
        }
        const bool shadowed=original_match && *row.draft_preview!=draft.replacement;
        if(shadowed) ++result.shadowed;
        row.status=shadowed?CorrectionRuleImpactStatus::Shadowed
            : original_match?(changed?CorrectionRuleImpactStatus::ExactChange:CorrectionRuleImpactStatus::AlreadyDesired)
            : changed?CorrectionRuleImpactStatus::IndirectChange:CorrectionRuleImpactStatus::NoMatch;
        result.rows.push_back(std::move(row));
    }
    return result;
}
} // namespace djmeta
