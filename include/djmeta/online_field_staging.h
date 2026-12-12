#pragma once
// Explicit online-field selection produces a detached preview, NOT a write.
// No foobar handles, network calls or filesystem I/O are available here.
#include "djmeta/online_fields.h"
#include <algorithm>
#include <cstddef>
#include <map>
#include <string_view>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

namespace djmeta::online {

// A tagged original DATE may represent original release, a later edition,
// digital publication or user-defined chronology. An online search/edition
// must never silently choose among these meanings. A dedicated target-field
// mapping decision is required before any changed physical DATE/DATE_RAW
// value can be staged; exactly matching values remain harmless no-ops.
inline bool online_date_requires_explicit_target(const FieldEvidence& field) {
    return field.date_meaning!=DateMeaning::NotDate;
}

    
// DATE is deliberately a four-digit year in the owner's DJ library.
// Keep a provider's complete ISO release/publication date available in its
// original FieldEvidence and in an independently selected DATE_RAW,
// RELEASEDATE or PUBLISHDATE target. Mapping a verified date to DATE
// deliberately drops precision ONLY in the detached, visible postimage.
// Reject malformed or ambiguous calendar values rather than guessing a year.
inline std::string online_year_only_date(std::string_view date) {
    const auto numeric=[](std::string_view v) {
        int value=0;
        if(v.empty()) return -1;
        for(const unsigned char c:v) {
            if(c<'0' || c>'9') return -1;
            value=value*10+(c-'0');
        }
        return value;
    };
    if(date.size()!=4 && date.size()!=7 && date.size()!=10)
        throw std::invalid_argument("DATE target requires ISO year or date");
    const int year=numeric(date.substr(0,4));
    if(year<1)
        throw std::invalid_argument("DATE target has an invalid year");
    if(date.size()>4) {
        if(date[4]!='-')
            throw std::invalid_argument("DATE target requires ISO separators");
        const int month=numeric(date.substr(5,2));
        if(month<1 || month>12)
            throw std::invalid_argument("DATE target has an invalid month");
        if(date.size()==10) {
            if(date[7]!='-')
                throw std::invalid_argument("DATE target requires ISO separators");
            const int day=numeric(date.substr(8,2));
            constexpr int lengths[]={31,28,31,30,31,30,31,31,30,31,30,31};
            const bool leap=(year%4==0 && (year%100!=0 || year%400==0));
            const int max_day=lengths[month-1]+(month==2 && leap?1:0);
            if(day<1 || day>max_day)
                throw std::invalid_argument("DATE target has an invalid day");
        }
    }
    return std::string(date.substr(0,4));
}

struct OnlineFieldReviewSnapshot {
    MetadataDocument physical_before;
    std::vector<FieldEvidence> evidence;
    std::vector<FieldReviewRow> comparisons;
};

struct OnlineFieldStagedPreview {
    MetadataDocument planned;
    std::size_t explicitly_changed=0;
    std::size_t exact_noops=0;
};

// Both flags are independent, host/provider-supplied qualifications. In
// particular, a virtual CUE subsong and a mere search snippet may not stage
// physical tags. Actual writers would still require their own stale guards.
inline OnlineFieldReviewSnapshot capture_online_field_review(
    const MetadataDocument& originals,
    const std::vector<FieldEvidence>& evidence,
    bool physical_source_qualified, bool source_evidence_verified) {
    if (!physical_source_qualified || !source_evidence_verified)
        throw std::invalid_argument("Physical and provider qualifications required");
    if (originals.fields.size()>10000 || evidence.size()>1024)
        throw std::invalid_argument("Online field snapshot exceeds bounds");
    return {originals,evidence,review_online_fields(originals,evidence)};
}

inline bool same_online_field_review_row(const FieldReviewRow& a,
                                         const FieldReviewRow& b) {
    return a.evidence_index==b.evidence_index &&
           a.local_field_index==b.local_field_index &&
           a.field==b.field &&
           a.original_values==b.original_values &&
           a.candidate==b.candidate &&
           a.state==b.state && a.reason==b.reason;
}

// Exact evidence/provenance and comparison identity for a previously captured
// read-only review. Equality alone is not source qualification or consent.
inline bool same_online_field_review_snapshot(const OnlineFieldReviewSnapshot& a,
                                              const OnlineFieldReviewSnapshot& b) {
    return a.physical_before==b.physical_before && a.evidence==b.evidence &&
        a.comparisons.size()==b.comparisons.size() &&
        std::equal(a.comparisons.begin(),a.comparisons.end(),b.comparisons.begin(),
                   same_online_field_review_row);
}

// A profile policy can only REMOVE eligibility from explicitly selected
// physical evidence. Check both raw field and mapped date destination so
// mapping cannot circumvent an exclusion. The evidence inventory stays
// unchanged. Reset (empty selection) always remains available.
inline void require_online_field_policy(
    const OnlineFieldReviewSnapshot& capture,
    const std::vector<std::size_t>& selected_indices,
    const std::map<std::size_t,std::string>& date_targets,
    const ProviderPreferences& policy) {
    if(selected_indices.empty()) return;
    if(!valid_provider_preferences(policy) || selected_indices.size()>1024)
        throw std::invalid_argument("Invalid online field source policy.");
    for(const auto index:selected_indices) {
        if(index>=capture.evidence.size())
            throw std::invalid_argument("Unknown online field source policy index.");
        const auto& evidence=capture.evidence[index];
        if(!field_provider_allowed(ascii_upper_field(evidence.field),evidence.provider,policy))
            throw std::invalid_argument("Online field excluded by configured source policy.");
        if(const auto target=date_targets.find(index);target!=date_targets.end() &&
           !field_provider_allowed(ascii_upper_field(target->second),evidence.provider,policy))
            throw std::invalid_argument("Mapped date target excluded by configured source policy.");
    }
}

// Explicit indices only: no accept-all default. Recompute the review from
// immutable evidence and the exact current physical document before staging.
// Conflicting providers targeting one tag, ambiguous local names, protected
// fields, duplicates and stale snapshots fail closed as a single operation.
// These values are not permission to invoke any physical tag/CUE/file writer.
inline OnlineFieldStagedPreview stage_selected_online_fields(
    const OnlineFieldReviewSnapshot& capture,
    const MetadataDocument& current_physical,
    const std::vector<std::size_t>& selected_indices,
    const std::map<std::size_t,std::string>& explicit_date_targets={}) {
    if (current_physical!=capture.physical_before)
        throw std::invalid_argument("Stale physical original metadata");
    if (capture.evidence.size()>1024 ||
        capture.comparisons.size()!=capture.evidence.size() ||
        selected_indices.size()>capture.evidence.size())
        throw std::invalid_argument("Invalid online field review shape");
    const auto verified=review_online_fields(current_physical,capture.evidence);
    for(std::size_t i=0;i<verified.size();++i)
        if (!same_online_field_review_row(verified[i],capture.comparisons[i]))
            throw std::invalid_argument("Mutated online review snapshot");
    OnlineFieldStagedPreview result{current_physical};
    // Every date mapping is a deliberate choice for an actually selected
    // evidence row. Extra or forged mappings are rejected, not ignored.
    for(const auto& [index,target]:explicit_date_targets) {
        if(index>=verified.size() ||
           std::find(selected_indices.begin(),selected_indices.end(),index)==
               selected_indices.end() ||
           !online_date_requires_explicit_target(verified[index].candidate))
            throw std::invalid_argument("Unselected or nondate target mapping");
        const auto name=ascii_upper_field(target);
        if(name!="DATE" && name!="ORIGINALDATE" &&
           name!="RELEASEDATE" && name!="DATE_RAW" &&
           name!="PUBLISHDATE" && name!="PUBLISH_DATE")
            throw std::invalid_argument("Unqualified explicit date target");
    }
    std::set<std::size_t> chosen_rows;
    std::set<std::string> chosen_tags;
    for(const auto index:selected_indices) {
        if (index>=verified.size() || !chosen_rows.insert(index).second)
            throw std::invalid_argument("Unknown or duplicate online field index");
        const auto& verified_row=verified[index];
        // Destination mapping must not erase the full-inventory evidence
        // admission (e.g. duplicate provider fields or protected metadata).
        if(verified_row.state==FieldReviewState::Blocked)
            throw std::invalid_argument("Unqualified original online field");
        auto row=verified_row;
        // Re-review exact provider evidence against the selected TARGET
        // field. The original DATE is not automatically an edition date.
        if(const auto it=explicit_date_targets.find(index);
           it!=explicit_date_targets.end()) {
            auto mapped=verified_row.candidate;
            mapped.field=ascii_upper_field(it->second);
            // A manually mapped date remains a calendar date even when
            // the target preserves its full precision (DATE_RAW, RELEASEDATE,
            // ORIGINALDATE, PUBLISHDATE). Never stage an impossible day,
            // ambiguous free text, timestamp or multiple conflicting dates.
            if(mapped.values.size()!=1)
                throw std::invalid_argument(
                    "Explicit online date target needs exactly one qualified value");
            const auto verified_year=online_year_only_date(mapped.values.front());
            if(mapped.field=="DATE")
                mapped.values={verified_year};
            const auto remapped=review_online_fields(current_physical,{mapped});
            if(remapped.size()!=1 || remapped[0].state==FieldReviewState::Blocked)
                throw std::invalid_argument("Explicit date target cannot be reviewed");
            row=remapped[0];
        }
        if(row.state==FieldReviewState::Blocked)
            throw std::invalid_argument("Unqualified online field");
        const auto canonical=ascii_upper_field(row.candidate.field);
        if(canonical.empty() || !chosen_tags.insert(canonical).second)
            throw std::invalid_argument("Multiple providers target the same physical tag");
        if(row.state==FieldReviewState::Unchanged) {
            ++result.exact_noops;
            continue;
        }
        if(row.state!=FieldReviewState::NeedsReview)
            throw std::invalid_argument("Unknown online review status");
        if(online_date_requires_explicit_target(row.candidate) &&
           !explicit_date_targets.contains(index))
            throw std::invalid_argument(
                "Online edition/original date needs explicit target-field mapping");
        if(row.local_field_index!=no_local_field) {
            if(row.local_field_index>=result.planned.fields.size())
                throw std::invalid_argument("Missing physical field identity");
            result.planned.fields[row.local_field_index].values=row.candidate.values;
        } else {
            result.planned.fields.push_back({row.candidate.field,row.candidate.values});
        }
        ++result.explicitly_changed;
    }
    return result;
}

} // namespace djmeta::online
