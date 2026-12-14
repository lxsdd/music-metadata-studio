#pragma once

// Detached profile simulation. Same strict parser and engine as normal Review.
// Never returns a ruleset for installation, a tag-write plan or an approval.
#include "djmeta/correction_rule_draft.h"
#include <cstdint>
#include <unordered_set>

namespace djmeta {
struct RuleProfileOverride {
    std::string id;
    bool expected_enabled=false;
    int expected_priority=0;
    bool simulated_enabled=false;
    int simulated_priority=0;
};
enum class RuleProfileImpactStatus {
    UnqualifiedSource, OversizedSource, Unchanged, EvidenceOnly, ValuesChanged
};
struct RuleProfileImpactRow {
    std::size_t source_index=0;
    RuleProfileImpactStatus status=RuleProfileImpactStatus::UnqualifiedSource;
    std::size_t changed_values=0;
    bool changed_evidence=false;
    // Exclusions retain only their ordinal/reason. Qualified rows preserve
    // all original ordered metadata vectors, both previews and their ledgers.
    std::optional<MetadataDocument> original;
    std::optional<AnalysisResult> active,simulated;
};
struct RuleProfileImpact {
    std::string ruleset_id,revision;
    std::size_t configured_rules=0,changed_rules=0;
    std::size_t examined=0,excluded=0,changed_sources=0,evidence_only_sources=0;
    std::size_t changed_values=0;
    std::vector<RuleProfileImpactRow> rows;
};

inline RuleProfileImpact preview_rule_profile_impact(
    std::string_view captured_json,std::string_view expected_revision,
    const std::vector<RuleProfileOverride>& overrides,
    const std::vector<CorrectionRuleSample>& samples) {
    constexpr std::size_t max_text=4096, max_bytes=256u*1024u;
    if(captured_json.empty() || captured_json.size()>max_bytes ||
       expected_revision.empty() || overrides.size()>512 ||
       samples.empty() || samples.size()>128)
        throw std::invalid_argument("Rule profile preview exceeds its bounded scope.");
    const auto active=parse_ruleset_json(captured_json);
    if(active.revision!=expected_revision || active.rules.size()>512)
        throw std::invalid_argument("Captured rule revision changed or is too large.");
    std::size_t longest=1;
    const auto admit_text=[&](std::string_view value) {
        if(value.size()>max_text)
            throw std::invalid_argument("Rule text exceeds profile preview bound.");
        longest=(std::max)(longest,value.size());
    };
    for(const auto& rule:active.rules) {
        if(rule.fields.size()>128)
            throw std::invalid_argument("Rule field scope exceeds profile preview bound.");
        for(const auto& field:rule.fields) admit_text(field);
        for(const auto* value:{&rule.id,&rule.match_value,&rule.replacement,
                &rule.rationale,&rule.source_kind,&rule.source_reference})
            admit_text(*value);
    }
    auto simulated=active.rules;
    RuleProfileImpact result;
    result.ruleset_id=active.id;
    result.revision=active.revision;
    result.configured_rules=active.rules.size();
    std::unordered_set<std::string> seen;
    for(const auto& edit:overrides) {
        if(edit.id.empty() || edit.id.size()>max_text || !seen.insert(edit.id).second)
            throw std::invalid_argument("Duplicate or invalid rule override identity.");
        auto target=std::find_if(simulated.begin(),simulated.end(),
            [&](const Rule& rule) { return rule.id==edit.id; });
        if(target==simulated.end() || target->enabled!=edit.expected_enabled ||
           target->priority!=edit.expected_priority)
            throw std::invalid_argument("Rule override has an unknown or stale baseline.");
        if(target->enabled==edit.simulated_enabled && target->priority==edit.simulated_priority)
            continue;
        ++result.changed_rules;
        target->enabled=edit.simulated_enabled;
        target->priority=edit.simulated_priority;
    }

    // Admit the complete bounded sample before running either engine. Do not
    // silently truncate a large eligible batch and report misleading counts.
    // These are preview-resource limits, not limits on the normalizer itself.
    std::vector<bool> eligible(samples.size(),false);
    std::uint64_t total_bytes=0,work_budget=0;
    for(std::size_t index=0;index<samples.size();++index) {
        const auto& sample=samples[index];
        if(!sample.physical || sample.original.fields.size()>128) continue;
        std::size_t value_count=0,source_bytes=0,source_longest=longest;
        bool oversized=false;
        for(const auto& field:sample.original.fields) {
            if(field.name.size()>max_text || field.values.size()>256-value_count) {
                oversized=true; break;
            }
            source_bytes+=field.name.size();
            source_longest=(std::max)(source_longest,field.name.size());
            value_count+=field.values.size();
            for(const auto& value:field.values) {
                if(value.size()>max_text) { oversized=true; break; }
                source_bytes+=value.size();
                source_longest=(std::max)(source_longest,value.size());
            }
            if(oversized || source_bytes>max_bytes) { oversized=true; break; }
        }
        if(oversized) continue;
        total_bytes+=source_bytes;
        // Bound both traces even when every rule transforms every value.
        // The maximum string width also covers replacement output/provenance.
        work_budget+=2ull*static_cast<std::uint64_t>(value_count)*
            static_cast<std::uint64_t>((std::max)(std::size_t{1},active.rules.size()))*
            (static_cast<std::uint64_t>(source_longest)*10ull+1024ull);
        if(total_bytes>max_bytes || work_budget>32ull*1024ull*1024ull)
            throw std::invalid_argument("Complete rule profile impact exceeds the preview budget.");
        eligible[index]=true;
    }

    result.rows.reserve(samples.size());
    for(std::size_t index=0;index<samples.size();++index) {
        const auto& sample=samples[index];
        RuleProfileImpactRow row;
        row.source_index=index;
        if(!eligible[index]) {
            row.status=sample.physical?RuleProfileImpactStatus::OversizedSource:
                RuleProfileImpactStatus::UnqualifiedSource;
            ++result.excluded;
            result.rows.push_back(std::move(row));
            continue;
        }
        ++result.examined;
        row.original=sample.original;
        row.active=Engine{}.analyze(*row.original,active.rules,active.revision);
        // Keep the active revision distinct from the explicitly temporary
        // comparison. The simulated result is never a stageable analysis.
        row.simulated=Engine{}.analyze(*row.original,simulated,
            "detached-rule-profile-preview");
        const auto& before=row.active->canonical_preview;
        const auto& after=row.simulated->canonical_preview;
        const auto& original=*row.original;
        if(before.fields.size()!=original.fields.size() || after.fields.size()!=original.fields.size())
            throw std::logic_error("Rule profile preview changed field structure.");
        for(std::size_t f=0;f<original.fields.size();++f) {
            const auto& initial=original.fields[f];
            const auto& a=before.fields[f];
            const auto& b=after.fields[f];
            if(a.name!=initial.name || b.name!=initial.name ||
               a.values.size()!=initial.values.size() || b.values.size()!=initial.values.size() ||
               (is_protected_cue_metadata(initial.name) && (a!=initial || b!=initial)))
                throw std::logic_error("Rule profile preview changed protected metadata or value structure.");
            for(std::size_t v=0;v<initial.values.size();++v)
                if(a.values[v]!=b.values[v]) ++row.changed_values;
        }
        row.changed_evidence=row.active->changes!=row.simulated->changes ||
            row.active->proposals!=row.simulated->proposals;
        if(row.changed_values) {
            row.status=RuleProfileImpactStatus::ValuesChanged;
            ++result.changed_sources;
            result.changed_values+=row.changed_values;
        } else if(row.changed_evidence) {
            row.status=RuleProfileImpactStatus::EvidenceOnly;
            ++result.evidence_only_sources;
        } else row.status=RuleProfileImpactStatus::Unchanged;
        result.rows.push_back(std::move(row));
    }
    return result;
}
} // namespace djmeta
