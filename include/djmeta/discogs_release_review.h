#pragma once
// Read-only Discogs -> physical metadata edition preview.
// Never maps individual edition tracks to a physical source implicitly.
#include "djmeta/discogs_provider.h"
#include "djmeta/online_fields.h"

#include <algorithm>
#include <cstddef>
#include <charconv>
#include <cstdint>
#include <optional>
#include <map>
#include <set>
#include <string_view>
#include <stdexcept>
#include <string>
#include <vector>

namespace djmeta::online {


/* A qualified physical file is one local recording, never a virtual CUE
   subsong. Duplicate identity tags are not arbitrarily flattened. */
inline std::optional<std::string> unique_discogs_physical_tag(
    const MetadataDocument& original, std::string_view wanted) {
    std::optional<std::string> result;
    for(const auto& tag:original.fields) {
        if(ascii_upper_field(tag.name)!=wanted) continue;
        if(result || tag.values.size()!=1) return std::nullopt;
        result=tag.values.front();
    }
    return result;
}
// Preserve the distinction between absent, valid and contradictory local
// position evidence. The positive decimal/optional-total contract follows
// the reviewed Discogger numbering semantics, with Studio's 1..256 bound.
struct DiscogsPhysicalPosition {
    enum class Status { Missing, Valid, Invalid };
    Status status=Status::Missing;
    int number=-1;
    int total=-1;
};
inline int physical_positive_position_number(std::string_view text) {
    constexpr std::string_view whitespace=" \t\r\n\f\v";
    const auto first=text.find_first_not_of(whitespace);
    if(first==std::string_view::npos || text.size()>64) return -1;
    text=text.substr(first,text.find_last_not_of(whitespace)-first+1);
    if(!std::all_of(text.begin(),text.end(),
            [](char c){return c>='0' && c<='9';})) return -1;
    int n=0;
    const auto [last,error]=std::from_chars(text.data(),text.data()+text.size(),n);
    return error==std::errc{} && last==text.data()+text.size() &&
        n>0 && n<=256 ? n : -1;
}
// The physical tag model may store the number and total separately
// (foobar TOTALTRACKS/TOTALDISCS or TRACKTOTAL/DISCTOTAL aliases).
// Reconcile only explicit positive counts; never infer a position from a total.
inline DiscogsPhysicalPosition discogs_physical_position(
    const MetadataDocument& original,std::string_view wanted) {
    using Status=DiscogsPhysicalPosition::Status;
    const auto invalid=DiscogsPhysicalPosition{Status::Invalid,-1,-1};
    const std::string_view total_name=wanted=="TRACKNUMBER"?"TOTALTRACKS":
        wanted=="DISCNUMBER"?"TOTALDISCS":"";
    const std::string_view total_alias=wanted=="TRACKNUMBER"?"TRACKTOTAL":
        wanted=="DISCNUMBER"?"DISCTOTAL":"";
    const std::string* value=nullptr;
    const std::string* separate_total=nullptr;
    const std::string* alias_total=nullptr;
    for(const auto& tag:original.fields) {
        const auto key=ascii_upper_field(tag.name);
        auto** slot=key==wanted?&value:
            !total_name.empty() && key==total_name?&separate_total:
            !total_alias.empty() && key==total_alias?&alias_total:nullptr;
        if(!slot) continue;
        if(*slot || tag.values.size()!=1) return invalid;
        *slot=&tag.values.front();
    }
    DiscogsPhysicalPosition result;
    if(value) {
        if(value->size()>64) return invalid;
        const std::string_view raw=*value;
        const auto slash=raw.find('/');
        result.number=physical_positive_position_number(raw.substr(0,slash));
        if(result.number<1) return invalid;
        if(slash!=std::string_view::npos) {
            result.total=physical_positive_position_number(raw.substr(slash+1));
            if(result.total<result.number) return invalid;
        }
        result.status=Status::Valid;
    }
    for(const auto* raw:{separate_total,alias_total}) {
        if(!raw) continue;
        const int total=physical_positive_position_number(*raw);
        if(total<1 || (result.total>0 && result.total!=total) ||
           (result.number>0 && total<result.number)) return invalid;
        result.total=total;
        result.status=Status::Valid;
    }
    return result;
}
inline bool discogs_physical_position_invalid(const MetadataDocument& original) {
    using Status=DiscogsPhysicalPosition::Status;
    return discogs_physical_position(original,"TRACKNUMBER").status==Status::Invalid ||
           discogs_physical_position(original,"DISCNUMBER").status==Status::Invalid;
}

// Only use counts actually supported by the exact playable edition. A
// qualified disc count requires explicit contiguous numeric disc evidence;
// a textual A1/1-01 provider ID never fabricates a disc/track position.
// Track totals may describe the release or the explicitly identified disc.
inline bool discogs_position_totals_conflict(const MetadataDocument& original,
    const ReleaseEdition& edition,std::size_t track_index) {
    const auto track=discogs_physical_position(original,"TRACKNUMBER");
    const auto disc=discogs_physical_position(original,"DISCNUMBER");
    if(track.status==DiscogsPhysicalPosition::Status::Invalid ||
       disc.status==DiscogsPhysicalPosition::Status::Invalid ||
       track_index>=edition.tracks.size()) return true;
    if(track.total<1 && disc.total<1) return false;
    const auto count=static_cast<int>(edition.tracks.size());
    if(track.total>count) return true;
    std::map<int,int> disc_counts;
    std::set<int> positions;
    bool complete_discs=true;
    bool sequential_tracks=true;
    for(const auto& remote:edition.tracks) {
        if(remote.disc_number<1 || remote.disc_number>256) complete_discs=false;
        else ++disc_counts[remote.disc_number];
        if(remote.track_number<1 || remote.track_number>count ||
           !positions.insert(remote.track_number).second) sequential_tracks=false;
    }
    complete_discs=complete_discs && !disc_counts.empty() &&
        disc_counts.rbegin()->first==static_cast<int>(disc_counts.size());
    if(complete_discs) {
        if(disc.total>0 && disc.total!=static_cast<int>(disc_counts.size())) return true;
        const int matched_disc=edition.tracks[track_index].disc_number;
        if(track.total>0 && track.total!=count &&
           track.total!=disc_counts.at(matched_disc)) return true;
    } else if(sequential_tracks && track.total>0 &&
              (disc.number<1 || disc.total==1)) {
        // With no explicit local multi-disc context and a complete
        // numerical release sequence, the declared total must match it.
        if(track.total!=count) return true;
    }
    return false;
}
inline std::optional<LocalReleaseTrack> discogs_physical_identity(
    const MetadataDocument& original, std::int64_t duration_ms) {
    const auto title=unique_discogs_physical_tag(original,"TITLE");
    const auto artist=unique_discogs_physical_tag(original,"ARTIST");
    if(!title || title->empty() || !artist || artist->empty() ||
       !valid_evidence_origin(*title,2048) ||
       !valid_evidence_origin(*artist,2048)) return std::nullopt;
    // A separate VERSION is recording identity. Conflicting/multivalue
    // versions cannot be ignored in favor of an apparently matching TITLE.
    const auto version=unique_discogs_physical_tag(original,"VERSION");
    const bool has_version=std::any_of(original.fields.begin(),original.fields.end(),
        [](const auto& tag){return ascii_upper_field(tag.name)=="VERSION";});
    if(has_version && (!version || version->empty() ||
                       !valid_evidence_origin(*version,512)))
        return std::nullopt;
    LocalReleaseTrack local;
    local.source_index=0;
    local.recording.title=*title;
    local.recording.primary_artist=*artist;
    if(version) {
        local.recording.mix_name=*version;
        local.recording.mix=classify_mix_annotation(*version);
    }
    // Discogs release tracklists do not expose independently verified ISRC
    // in this adapter. A one-sided local ISRC must not falsely veto a
    // duration-and-mix-qualified association; it stays in original tags.
    if(duration_ms>0 && duration_ms<=36000000)
        local.recording.duration_ms=duration_ms;
    const auto track=discogs_physical_position(original,"TRACKNUMBER");
    const auto disc=discogs_physical_position(original,"DISCNUMBER");
    if(track.status==DiscogsPhysicalPosition::Status::Invalid ||
       disc.status==DiscogsPhysicalPosition::Status::Invalid) return std::nullopt;
    local.track_number=track.number;
    local.disc_number=disc.number;
    return local;
}

// A matching recording is not a matching *edition* when the physical source
// explicitly identifies a different barcode or catalogue number. Compare
// textual values byte-for-byte (leading zeros and punctuation matter).
// Missing identifiers on either side remain unknown, not invented conflicts.
// This is only a negative identity gate: a matching identifier does not by
// itself establish a track association or grant write authority.
inline bool discogs_edition_identifier_conflict(
    const MetadataDocument& originals, const ReleaseEdition& edition) {
    for (const char* name : {"BARCODE", "CATALOGNUMBER"}) {
        std::vector<std::string> provider_values;
        for (const auto& evidence : edition.fields) {
            if (ascii_upper_field(evidence.field) != name) continue;
            if (evidence.provider != "discogs" ||
                evidence.source_id != edition.edition_id ||
                evidence.scope != EvidenceScope::Edition)
                return true;
            provider_values.insert(provider_values.end(),
                evidence.values.begin(), evidence.values.end());
        }
        if (provider_values.empty()) continue;
        bool seen_original = false;
        for (const auto& original : originals.fields) {
            if (ascii_upper_field(original.name) != name) continue;
            // Duplicate physical field names and empty values are not a
            // qualified unique source identity; preserve them, but abstain.
            if (seen_original || original.values.empty()) return true;
            seen_original = true;
            for (const auto& value : original.values) {
                if (!discogs::catalog_label(value,
                        std::string_view(name) == "BARCODE" ? 128 : 512) ||
                    std::find(provider_values.begin(), provider_values.end(),
                              value) == provider_values.end())
                    return true;
            }
        }
    }
    return false;
}

// Track-field provenance is part of release identity, not merely a detail
// rendering condition. An otherwise matching physical recording cannot
// promote edition-wide album/date/genre proposals through a tainted track.
inline bool discogs_edition_track_provenance_trusted(
    const ReleaseEdition& edition, std::size_t index) {
    if (index >= edition.tracks.size()) return false;
    const auto& track = edition.tracks[index];
    const auto expected = edition.edition_id + "/track/" +
        std::to_string(index + 1);
    return !track.fields.empty() && std::all_of(
        track.fields.begin(), track.fields.end(), [&](const auto& field) {
            return field.provider == "discogs" &&
                   field.scope == EvidenceScope::Edition &&
                   field.source_id == expected;
        });
}

inline std::vector<FieldReviewRow> review_discogs_physical_edition(
    const MetadataDocument& originals, const ReleaseEdition& edition,
    std::int64_t physical_duration_ms=-1) {
    if(edition.provider!="discogs" ||
       !valid_evidence_origin(edition.edition_id,512))
        throw std::invalid_argument("Not a qualified Discogs release edition");
    if(edition.fields.size()>256 || edition.tracks.size()>256 ||
       originals.fields.size()>10000)
        throw std::invalid_argument("Unbounded physical edition review");
    for(const auto& field:edition.fields)
        if(field.provider!="discogs" ||
           field.source_id!=edition.edition_id ||
           field.scope!=EvidenceScope::Edition)
            throw std::invalid_argument("Mixed-provider Discogs edition evidence");

    std::vector<FieldReviewRow> rows=review_online_fields(originals,edition.fields);
    for(auto& row:rows) {
        row.field="Album / "+row.field;
        row.reason="discogs_live_release_edition_"+row.reason;
    }
    // An absent provider field is never a tag deletion proposal. Include
    // original-only custom, ReplayGain, picture, unknown and multivalue tags.
    for(const auto& original:originals.fields) {
        const auto name=ascii_upper_field(original.name);
        const bool supplied=std::any_of(edition.fields.begin(),edition.fields.end(),
            [&](const auto& evidence) {
                return ascii_upper_field(evidence.field)==name;
            });
        if(supplied) continue;
        auto retained=make_local_physical_original(
            original,"discogs_local_only_no_provider_value");
        retained.field="Physical / "+original.name;
        rows.push_back(std::move(retained));
    }
    // Only a unique Suggested association with no conflicts may expose
    // track-specific fields for comparison. This is NEVER write approval.
    const bool identifier_conflict =
        discogs_edition_identifier_conflict(originals, edition);
    std::size_t verified_track=no_release_track;
    const auto local=discogs_physical_identity(
        originals,physical_duration_ms);
    std::optional<TrackAssociation> chosen_association;
    bool position_total_conflict=false;
    if(local) {
        const auto alignment=align_release({*local},edition);
        if(alignment.tracks.size()==1) {
            const auto& link=alignment.tracks.front();
            chosen_association=link;
            if(link.edition_track_index<edition.tracks.size())
                position_total_conflict=discogs_position_totals_conflict(
                    originals,edition,link.edition_track_index);
            if(!identifier_conflict && !position_total_conflict &&
               link.decision==MatchDecision::Suggested &&
               link.conflicts.empty() &&
               discogs_edition_track_provenance_trusted(
                   edition, link.edition_track_index))
                verified_track=link.edition_track_index;
        }
    }
    // An exact catalogue edition is only provider evidence until a unique
    // physical recording matches one specific edition track. Do not suggest
    // ALBUM/DATE/GENRE changes for unrelated files merely because an edition
    // was selected by search or pasted URL. Preserve the evidence and all
    // originals visibly, but block reviewable album proposals.
    if(verified_track==no_release_track) {
        for(auto& row:rows) {
            if(!row.field.starts_with("Album / ")) continue;
            row.state=FieldReviewState::Blocked;
            row.reason="discogs_live_release_edition_source_unverified_"+row.reason;
        }
    }
    for(std::size_t i=0;i<edition.tracks.size();++i) {
        const auto& track=edition.tracks[i];
        const auto expected=edition.edition_id+"/track/"+std::to_string(i+1);
        const bool trusted=discogs_edition_track_provenance_trusted(edition,i);
        // Display-only proof/uncertainty for each edition track. This row
        // is not a candidate metadata tag and cannot approve a write.
        FieldReviewRow diagnosis;
        diagnosis.field="Release Track "+std::to_string(i+1)+" / MATCH";
        diagnosis.candidate.field="MATCH_DIAGNOSTIC";
        diagnosis.candidate.provider="discogs";
        diagnosis.candidate.source_id=expected;
        diagnosis.candidate.scope=EvidenceScope::Edition;
        diagnosis.state=FieldReviewState::Blocked;
        if(!trusted) {
            diagnosis.reason="discogs_live_match_track_provenance_unqualified";
            diagnosis.candidate.values={"Incomplete or inconsistent track provenance"};
        } else if(identifier_conflict) {
            diagnosis.reason="discogs_live_match_edition_identifier_conflict";
            diagnosis.candidate.values={
                "Local barcode/catalog number contradicts this exact edition"};
        } else if(discogs_physical_position_invalid(originals)) {
            diagnosis.reason="discogs_live_match_local_position_invalid";
            diagnosis.candidate.values={"Local track/disc position or declared total is invalid or ambiguous"};
        } else if(position_total_conflict && chosen_association &&
                  chosen_association->edition_track_index==i) {
            diagnosis.reason="discogs_live_match_position_total_conflict";
            diagnosis.candidate.values={"Declared local position total contradicts the qualified edition"};
        } else if(!local) {
            diagnosis.reason="discogs_live_match_local_identity_ambiguous";
            diagnosis.candidate.values={"Unique physical TITLE and ARTIST are required"};
        } else if(physical_duration_ms<=0 || physical_duration_ms>36000000) {
            diagnosis.reason="discogs_live_match_duration_unavailable";
            diagnosis.candidate.values={"Physical audio duration unavailable"};
        } else if(i==verified_track) {
            diagnosis.state=FieldReviewState::Unchanged;
            diagnosis.reason="discogs_live_match_suggested_readonly";
            diagnosis.candidate.values=chosen_association
                ? chosen_association->evidence : std::vector<std::string>{};
            diagnosis.candidate.values.push_back("Suggested only; no write approval");
        } else if(chosen_association &&
                  chosen_association->edition_track_index==i) {
            diagnosis.reason="discogs_live_match_requires_review";
            diagnosis.candidate.values=chosen_association->conflicts;
            if(diagnosis.candidate.values.empty())
                diagnosis.candidate.values={"Insufficient independent evidence"};
        } else {
            const auto compared=compare(local->recording,
                Candidate{"discogs",track.source_track_id,track.recording});
            diagnosis.reason="discogs_live_match_other_or_conflicting_track";
            diagnosis.candidate.values=compared.conflicts;
            if(diagnosis.candidate.values.empty())
                diagnosis.candidate.values={"Not the uniquely qualified edition track"};
        }
        rows.push_back(std::move(diagnosis));
        if(i==verified_track && trusted) {
            auto compared=review_online_fields(originals,track.fields);
            for(auto& row:compared) {
                row.field="Release Track "+std::to_string(i+1)+" / "+row.field;
                row.reason="discogs_live_release_verified_track_"+row.reason;
                rows.push_back(std::move(row));
            }
            continue;
        }
        for(const auto& field:track.fields) {
            if(rows.size()>=12000)
                throw std::invalid_argument("Discogs detail display row limit");
            FieldReviewRow blocked;
            blocked.field="Release Track "+std::to_string(i+1)+" / "+field.field;
            blocked.state=FieldReviewState::Blocked;
            blocked.reason="discogs_live_release_track_unassigned";
            if(field.provider=="discogs" &&
               field.scope==EvidenceScope::Edition &&
               field.source_id==expected) {
                blocked.candidate=field; // evidence only, never approval
            } else {
                blocked.candidate.field=field.field;
                blocked.candidate.provider="discogs";
                blocked.candidate.source_id=edition.edition_id;
                blocked.reason="discogs_live_release_unverified_track_provenance";
            }
            rows.push_back(std::move(blocked));
        }
    }
    return rows;
}

} // namespace djmeta::online
