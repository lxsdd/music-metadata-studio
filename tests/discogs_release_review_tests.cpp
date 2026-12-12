#include "djmeta/discogs_release_review.h"
#include "djmeta/discogs_batch_review.h"
#include "djmeta/physical_album_batch_scope.h"
#include "djmeta/online_field_ui_selection.h"
#include "djmeta/online_field_staging.h"
#include "djmeta/native_candidate_labels.h"
#include "djmeta/discogs_search_hints.h"

#include <algorithm>
#include <cstdlib>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
void require(bool ok, const char* message) {
    if(!ok) {std::cerr<<"FAIL: "<<message<<"\n"; std::exit(1);}
}
const djmeta::online::FieldReviewRow* field(
    const std::vector<djmeta::online::FieldReviewRow>& rows,
    const std::string& name) {
    const auto it=std::find_if(rows.begin(),rows.end(),
        [&](const auto& row){return row.field==name;});
    return it==rows.end()?nullptr:&*it;
}
}

int main() {
    using namespace djmeta::online;
    using namespace djmeta::online::discogs;
    // Regression: even an unusable local inventory cannot prevent a
    // deliberately entered, canonical exact-edition URL. The comparison
    // still blocks accidental physical-track assignment and keeps originals.
    djmeta::MetadataDocument messy;
    messy.fields.push_back({"TITLE",{"A","B"}});
    messy.fields.push_back({"ARTIST",{"Somebody"}});
    messy.fields.push_back({"ARTIST",{"Another"}});
    messy.fields.push_back({"ALBUM",{"Version 1"}});
    messy.fields.push_back({"ALBUM",{"Version 2"}});
    messy.fields.push_back({"BARCODE",{"0001234567","0001234568"}});
    messy.fields.push_back({"CATALOGNUMBER",{"EX001"}});
    messy.fields.push_back({"MY CUSTOM",{"Keep","Both"}});
    messy.fields.push_back({"VERSION",{"Extended Mix","Radio Edit"}});
    auto hints=physical_search_hints(messy);
    require(hints.title.empty() && hints.artist.empty() &&
            hints.album.empty() && hints.barcode.empty() &&
            hints.catalog_number=="EX001" && hints.version.empty(),
            "ambiguous local optional hints abstain independently without throwing");
    const auto release_url=std::string(
        "https://www.discogs.com/release/38012673-Estiva-Via-Balearia");
    const auto expected_id=release_id_from_url(release_url);
    require(expected_id==38012673 &&
            allowed_readonly_path(release_path(expected_id)),
            "user-pasted problem release takes fixed official read-only API route");
    const auto example=parse_release(R"JSON({
        "id":38012673,"title":"Synthetic offline edition",
        "tracklist":[{"position":"1","title":"A","duration":"4:02"}]
    })JSON",expected_id);
    const auto read_only=review_discogs_physical_edition(messy,example,242000);
    require(field(read_only,"Physical / MY CUSTOM") &&
            field(read_only,"Physical / MY CUSTOM")->original_values==
                std::vector<std::string>({"Keep","Both"}) &&
            field(read_only,"Release Track 1 / MATCH") &&
            field(read_only,"Release Track 1 / MATCH")->state==FieldReviewState::Blocked &&
            !discogs_physical_identity(messy,242000),
            "offline exact-URL chain keeps local data but blocks ambiguous track match");
    djmeta::MetadataDocument separate_mix;
    separate_mix.fields={{"TITLE",{"1000 Years"}},
                         {"ARTIST",{"Kyau & Albert x Maywave"}},
                         {"VERSION",{"DJ Version"}}};
    hints=physical_search_hints(separate_mix);
    const auto stages=track_search_plan(
        hints.title,hints.artist,{}, {}, {},true,hints.version);
    require(hints.version=="DJ Version" && stages.size()==10 &&
            stages.front().path==track_search_path(
                "1000 Years (DJ Version)","Kyau & Albert x Maywave") &&
            stages[4].path==track_search_path("1000 Years","Maywave") &&
            stages[5].path==search_path("1000 Years","Maywave") &&
            allowed_readonly_path(stages.front().path) &&
            allowed_readonly_path(stages[4].path) &&
            allowed_readonly_path(stages[5].path),
            "qualified physical VERSION reaches fixed official mix-aware search");
    separate_mix.fields.push_back({"VERSION",{"Radio Edit"}});
    require(physical_search_hints(separate_mix).version.empty(),
            "conflicting VERSION fields cannot choose a remix arbitrarily");
    djmeta::MetadataDocument only_album;
    only_album.fields={{"TITLE",{"Bad\nTitle"}},{"ALBUM",{"Valid Album"}},
                       {"ARTIST",{"Artist"}}};
    hints=physical_search_hints(only_album);
    require(hints.title.empty() && hints.album=="Valid Album" &&
            hints.artist=="Artist" &&
            !track_search_plan(hints.title,hints.artist,{}, {},hints.album).empty(),
            "invalid track title cannot suppress qualified album fallback");
    djmeta::MetadataDocument originals;
    originals.fields.push_back({"GENRE",{"House","Deep House"}});
    originals.fields.push_back({"REPLAYGAIN_TRACK_GAIN",{"-4.50 dB"}});
    originals.fields.push_back({"MY CUSTOM TAG",{"Original","Other"}});
    originals.fields.push_back({"TITLE",{"My Physical Track"}});
    auto release=parse_release(R"JSON({
      "id":4242,"title":"Exact edition","year":2024,
      "genres":["House","Trance"],
      "labels":[{"name":"Label A","catno":"0012"}],
      "tracklist":[{"position":"1","title":"Track One (Extended Mix)",
                    "extraartists":[{"name":"Producer A","role":"Remix"}]},
                   {"position":"2","title":"Track Two"}]
    })JSON",4242);
    const auto rows=review_discogs_physical_edition(originals,release);
    const auto* genre=field(rows,"Album / GENRE");
    require(genre && genre->candidate.values==
        std::vector<std::string>({"House","Trance"}) &&
        genre->original_values==std::vector<std::string>({"House","Deep House"}) &&
        genre->state==FieldReviewState::Blocked &&
        genre->reason.starts_with(
            "discogs_live_release_edition_source_unverified_") &&
        genre->candidate.source_id=="4242",
        "edition GENRE preserves multivalues and exact provider identity");
    const auto* custom=field(rows,"Physical / MY CUSTOM TAG");
    const auto* gain=field(rows,"Physical / REPLAYGAIN_TRACK_GAIN");
    require(custom && gain &&
        custom->original_values==std::vector<std::string>({"Original","Other"}) &&
        gain->original_values==std::vector<std::string>({"-4.50 dB"}) &&
        custom->candidate.values.empty() && gain->candidate.values.empty() &&
        custom->state==FieldReviewState::Unchanged &&
        gain->state==FieldReviewState::Unchanged &&
        custom->reason=="discogs_local_only_no_provider_value" &&
        custom->candidate.provider=="local-physical" &&
        custom->candidate.source_id=="physical-original" &&
        online_evidence_origin_label(*custom)=="Local physical" &&
        gain->candidate.provider=="local-physical" &&
        !field(rows,"Album / MY CUSTOM TAG"),
        "original custom/multivalue and ReplayGain keep local provenance");
    const auto* remix=field(rows,"Release Track 1 / REMIXER");
    const auto* title=field(rows,"Release Track 2 / TITLE");
    require(remix && title && remix->state==FieldReviewState::Blocked &&
        title->state==FieldReviewState::Blocked &&
        remix->candidate.source_id=="4242/track/1" &&
        title->candidate.source_id=="4242/track/2",
        "physical file cannot inherit arbitrary Discogs track credits");
    auto spoofed=release;
    spoofed.fields.front().provider="musicbrainz";
    bool refused=false;
    try{(void)review_discogs_physical_edition(originals,spoofed);}
    catch(const std::invalid_argument&){refused=true;}
    require(refused,"cross-provider edition substitution refused");
    spoofed=release;
    spoofed.tracks[0].fields.front().source_id="another-release/track/1";
    const auto tainted=review_discogs_physical_edition(originals,spoofed);
    const auto* bad=field(tainted,"Release Track 1 / TITLE");
    require(bad && bad->state==FieldReviewState::Blocked &&
        bad->candidate.values.empty() &&
        bad->reason=="discogs_live_release_unverified_track_provenance",
        "tainted track provenance cannot expose falsely verified tag candidates");
    require(originals.fields[0].values==std::vector<std::string>({"House","Deep House"}) &&
        originals.fields[1].values==std::vector<std::string>({"-4.50 dB"}),
        "comparison is read-only and leaves originals unchanged");

    const auto exact=parse_release(R"JSON({
      "id":4243,"title":"Exact EP","artists":[{"name":"Primary Artist"}],
      "tracklist":[
        {"position":"1","title":"Track One (Extended Mix)","duration":"4:02",
         "extraartists":[{"name":"DJ One","role":"Remix"}]},
        {"position":"2","title":"Track Two (Extended Mix)","duration":"4:02",
         "extraartists":[{"name":"Other DJ","role":"Remix"}]}
      ]
    })JSON",4243);
    djmeta::MetadataDocument physical;
    physical.fields.push_back({"TITLE",{"Track One (Extended Mix)"}});
    physical.fields.push_back({"ARTIST",{"Primary Artist"}});
    physical.fields.push_back({"TRACKNUMBER",{"1"}});
    physical.fields.push_back({"REPLAYGAIN_TRACK_GAIN",{"-4.5 dB"}});
    physical.fields.push_back({"CUSTOM",{"First","Second"}});
    const auto verified=review_discogs_physical_edition(physical,exact,242000);
    const auto* matched_album=field(verified,"Album / ALBUM");
    require(matched_album && matched_album->state==FieldReviewState::NeedsReview &&
            matched_album->candidate.provider=="discogs" &&
            matched_album->candidate.source_id=="4243" &&
            !matched_album->reason.starts_with(
                "discogs_live_release_edition_source_unverified_"),
            "a uniquely aligned physical recording may review its exact edition album");
    const auto* matched_title=field(verified,"Release Track 1 / TITLE");
    const auto* matched_credit=field(verified,"Release Track 1 / REMIXER");
    const auto* other_title=field(verified,"Release Track 2 / TITLE");
    require(matched_title && matched_title->state==FieldReviewState::Unchanged &&
            matched_title->reason=="discogs_live_release_verified_track_exact_noop" &&
            matched_credit && matched_credit->state==FieldReviewState::NeedsReview &&
            matched_credit->candidate.values==std::vector<std::string>{"DJ One"} &&
            matched_credit->candidate.source_id=="4243/track/1" &&
            other_title && other_title->state==FieldReviewState::Blocked,
            "qualified physical track compares only its exact edition row");
    // End-to-end *detached* staging of unique verified track credits:
    // the other release track must NEVER be admitted by index or title.
    const auto permitted=physical_discogs_stageable_evidence(
        exact,physical,242000,verified);
    // Negative edition-identity gate: a strong title/artist/mix/duration
    // match cannot override a contradictory local barcode or catalogue.
    // Leading zeros, punctuation, multiple provider barcodes and original
    // custom values must survive comparison without mutation.
    auto identified=exact;
    identified.fields.push_back({"BARCODE",
        {"0000123456789","0000123456790"},"discogs",exact.edition_id,
        EvidenceScope::Edition,DateMeaning::NotDate});
    identified.fields.push_back({"CATALOGNUMBER",
        {"CAT-001"},"discogs",exact.edition_id,
        EvidenceScope::Edition,DateMeaning::NotDate});
    auto local_identified=physical;
    local_identified.fields.push_back({"BARCODE",{"0000123456790"}});
    local_identified.fields.push_back({"CATALOGNUMBER",{"CAT-001"}});
    require(!discogs_edition_identifier_conflict(local_identified,identified) &&
            independently_verified_discogs_track(
                local_identified,identified,242000).has_value(),
            "matching exact edition identifiers preserve unique recording association");
    const auto identifier_rows=review_discogs_physical_edition(
        local_identified,identified,242000);
    require(field(identifier_rows,"Album / ALBUM")->state==
                FieldReviewState::NeedsReview &&
            !physical_discogs_stageable_evidence(
                identified,local_identified,242000,identifier_rows).empty(),
            "verified edition identifiers retain explicit read-only review");
    auto wrong_barcode=local_identified;
    wrong_barcode.fields[5].values={"0000123456791"};
    const auto barcode_rows=review_discogs_physical_edition(
        wrong_barcode,identified,242000);
    require(discogs_edition_identifier_conflict(wrong_barcode,identified) &&
            field(barcode_rows,"Album / ALBUM")->state==
                FieldReviewState::Blocked &&
            field(barcode_rows,"Release Track 1 / MATCH")->reason==
                "discogs_live_match_edition_identifier_conflict" &&
            field(barcode_rows,"Album / BARCODE") &&
            field(barcode_rows,"Album / BARCODE")->original_values==
                std::vector<std::string>{"0000123456791"} &&
            physical_discogs_stageable_evidence(
                identified,wrong_barcode,242000,barcode_rows).empty(),
            "conflicting barcode blocks edition and track staging, keeps originals");
    auto wrong_catalog=local_identified;
    wrong_catalog.fields[6].values={"CAT-002"};
    const auto catalog_rows=review_discogs_physical_edition(
        wrong_catalog,identified,242000);
    require(discogs_edition_identifier_conflict(wrong_catalog,identified) &&
            field(catalog_rows,"Release Track 1 / REMIXER")->state==
                FieldReviewState::Blocked &&
            physical_discogs_stageable_evidence(
                identified,wrong_catalog,242000,identifier_rows).empty(),
            "conflicting catalog number blocks even previously rendered staging");
    auto duplicate_identifier=local_identified;
    duplicate_identifier.fields.push_back({"barcode",{"0000123456790"}});
    require(discogs_edition_identifier_conflict(
                duplicate_identifier,identified) &&
            !independently_verified_discogs_track(
                duplicate_identifier,identified,242000),
            "duplicate physical barcode fields cannot silently choose a source");
    auto unprovided_identifier=local_identified;
    require(!discogs_edition_identifier_conflict(
                unprovided_identifier,exact) &&
            independently_verified_discogs_track(
                unprovided_identifier,exact,242000).has_value(),
            "provider omission is unknown, not a fabricated barcode mismatch");
    require(local_identified.fields[3]==physical.fields[3] &&
            local_identified.fields[4]==physical.fields[4],
            "identifier comparison never modifies ReplayGain or custom multivalues");
    const auto no_duration=physical_discogs_stageable_evidence(
        exact,physical,-1,verified);
    require(no_duration.empty() &&
            !independently_verified_discogs_track(physical,exact,-1),
            "rendered verified-looking metadata is not stageable without live physical duration");
    auto changed_title=physical;
    changed_title.fields[0].values={"Completely Different Recording"};
    require(physical_discogs_stageable_evidence(
                exact,changed_title,242000,verified).empty(),
            "stale rendered verified rows cannot promote an unrelated physical recording");
    const auto forged_other=physical_discogs_stageable_evidence(
        exact,physical,242000,{
            *matched_credit,*other_title
        });
    require(forged_other.size()==1 &&
            forged_other.front().field=="REMIXER" &&
            forged_other.front().values==std::vector<std::string>({"DJ One"}),
            "only the independently identified release-track ordinal enters provider evidence");
    const auto verified_remixer=physical_discogs_stageable_field_index(
        exact,permitted,*matched_credit);
    const auto verified_title=physical_discogs_stageable_field_index(
        exact,permitted,*matched_title);
    require(verified_remixer.has_value() && verified_title.has_value() &&
            *verified_remixer>=exact.fields.size() &&
            !physical_discogs_stageable_field_index(exact,permitted,*other_title),
            "only uniquely verified edition-track credits appear in allowed staging");
    const auto snapshot=capture_online_field_review(physical,permitted,true,true);
    const auto staged_remixer=stage_selected_online_fields(
        snapshot,physical,{*verified_remixer});
    require(staged_remixer.explicitly_changed==1 &&
            staged_remixer.planned.fields.back()==
                djmeta::MetadataField{"REMIXER",{"DJ One"}} &&
            staged_remixer.planned.fields[3]==physical.fields[3] &&
            staged_remixer.planned.fields[4]==physical.fields[4] &&
            physical.fields.size()==5,
            "explicit verified REMIXER preview preserves ReplayGain and custom values");
    const auto one_noop=stage_selected_online_fields(
        snapshot,physical,{*verified_title});
    require(one_noop.exact_noops==1 && one_noop.explicitly_changed==0 &&
            one_noop.planned==physical,
            "identical verified TITLE cannot rewrite or stage a physical change");
    auto forged_track=*matched_credit;
    forged_track.candidate.source_id="4243/track/2";
    require(!physical_discogs_stageable_field_index(exact,permitted,forged_track),
            "cross-track recording credit cannot enter staging");
    forged_track=*matched_credit;
    forged_track.field="Release Track 2 / REMIXER";
    require(!physical_discogs_stageable_field_index(exact,permitted,forged_track),
            "visible track ordinal must match its provider field source");
    forged_track=*matched_credit;
    forged_track.reason="discogs_live_release_track_unassigned";
    require(!physical_discogs_stageable_field_index(exact,permitted,forged_track),
            "unassigned evidence cannot borrow a verified candidate value");

    require(field(verified,"Physical / CUSTOM") &&
            field(verified,"Physical / CUSTOM")->original_values==
                std::vector<std::string>({"First","Second"}) &&
            field(verified,"Physical / REPLAYGAIN_TRACK_GAIN") &&
            physical.fields[3].values==std::vector<std::string>{"-4.5 dB"},
            "matching preserves original custom multivalues and ReplayGain");
    const auto* diagnosis=field(verified,"Release Track 1 / MATCH");
    const auto* other_diagnosis=field(verified,"Release Track 2 / MATCH");
    require(diagnosis && diagnosis->candidate.field=="MATCH_DIAGNOSTIC" &&
            diagnosis->state==FieldReviewState::Unchanged &&
            diagnosis->reason=="discogs_live_match_suggested_readonly" &&
            !diagnosis->candidate.values.empty() &&
            other_diagnosis && other_diagnosis->state==FieldReviewState::Blocked &&
            other_diagnosis->candidate.source_id=="4243/track/2",
            "per-track native provenance and match evidence remain review-only");

    auto with_isrc=physical;
    with_isrc.fields.push_back({"ISRC",{"USABC2601234"}});
    const auto isrc_not_in_catalog=review_discogs_physical_edition(
        with_isrc,exact,242000);
    require(field(isrc_not_in_catalog,"Release Track 1 / REMIXER")->state==
                FieldReviewState::NeedsReview &&
            field(isrc_not_in_catalog,"Physical / ISRC")->original_values==
                std::vector<std::string>{"USABC2601234"},
            "one-sided local ISRC is retained but not treated as Discogs evidence");
    const auto no_duration_review=review_discogs_physical_edition(physical,exact);
    require(field(no_duration_review,"Release Track 1 / REMIXER")->state==
                FieldReviewState::Blocked &&
            field(no_duration_review,"Release Track 1 / MATCH")->reason==
                "discogs_live_match_duration_unavailable",
            "missing duration cannot verify a remix; rationale is visible");
    auto wrong_mix=physical;
    wrong_mix.fields[0].values={"Track One (Radio Edit)"};
    const auto wrong=review_discogs_physical_edition(wrong_mix,exact,242000);
    require(field(wrong,"Album / ALBUM") &&
            field(wrong,"Album / ALBUM")->state==FieldReviewState::Blocked,
            "wrong physical remix cannot propose even album-level edition tags");
    const auto* wrong_diagnosis=field(wrong,"Release Track 1 / MATCH");
    require(field(wrong,"Release Track 1 / REMIXER")->state==
                FieldReviewState::Blocked &&
            wrong_diagnosis && wrong_diagnosis->state==FieldReviewState::Blocked &&
            wrong_diagnosis->reason=="discogs_live_match_other_or_conflicting_track" &&
            !wrong_diagnosis->candidate.values.empty(),
            "wrong remix remains blocked with a concrete identity conflict");
    auto ambiguous=exact;
    ambiguous.tracks[1]=ambiguous.tracks[0];
    ambiguous.tracks[1].source_track_id="B1";
    ambiguous.tracks[1].track_number=-1;
    for(auto& item:ambiguous.tracks[1].fields)
        item.source_id="4243/track/2";
    ambiguous.tracks[0].source_track_id="A1";
    ambiguous.tracks[0].track_number=-1;
    auto no_position=physical;
    no_position.fields[2].values={"A1"};
    const auto tied=review_discogs_physical_edition(no_position,ambiguous,242000);
    require(field(tied,"Release Track 1 / REMIXER")->state==
                FieldReviewState::Blocked,
            "equal edition candidates cannot be arbitrarily assigned");
    auto duplicated=physical;
    duplicated.fields.push_back({"title",{"Track One (Extended Mix)"}});
    const auto duplicate=review_discogs_physical_edition(duplicated,exact,242000);
    require(field(duplicate,"Release Track 1 / REMIXER")->state==
                FieldReviewState::Blocked &&
            field(duplicate,"Release Track 1 / MATCH")->reason==
                "discogs_live_match_local_identity_ambiguous",
            "duplicate physical identity tags fail closed with rationale");
    auto tainted_edition=exact;
    tainted_edition.tracks[0].fields.front().source_id="4243/track/99";
    const auto unsafe=review_discogs_physical_edition(
        physical,tainted_edition,242000);
    require(field(unsafe,"Release Track 1 / MATCH")->reason==
                "discogs_live_match_track_provenance_unqualified" &&
            field(unsafe,"Release Track 1 / REMIXER")->state==
                FieldReviewState::Blocked,
            "tainted track field provenance blocks all track comparisons");
    const auto tainted_allowed=physical_discogs_stageable_evidence(
        tainted_edition,physical,242000,unsafe);
    require(tainted_allowed.empty() &&
            !physical_discogs_stageable_field_index(
                tainted_edition,tainted_allowed,
                *field(unsafe,"Release Track 1 / REMIXER")),
            "tainted source fields can never enter the physically stageable inventory");
    const auto* tainted_album=field(unsafe,"Album / ALBUM");
    require(tainted_album && tainted_album->state==FieldReviewState::Blocked &&
            tainted_album->reason.starts_with(
                "discogs_live_release_edition_source_unverified_"),
            "tainted matched track provenance also blocks edition-wide album changes");
    auto tainted_scope=exact;
    tainted_scope.tracks[0].fields.front().scope=EvidenceScope::Recording;
    const auto wrong_scope=review_discogs_physical_edition(
        physical,tainted_scope,242000);
    require(field(wrong_scope,"Album / ALBUM")->state==FieldReviewState::Blocked &&
            field(wrong_scope,"Release Track 1 / MATCH")->reason==
                "discogs_live_match_track_provenance_unqualified",
            "wrong matched track evidence scope cannot promote album fields");
    // Actual foobar owner-data display labels share these exact helpers
    // with portable release/track provenance and field comparison tests.
    auto discogs_group=*wrong_diagnosis;
    discogs_group.field="Release Track 1";
    discogs_group.reason="discogs_live_release_group";
    require(native_candidate_source_label(discogs_group)=="Discogs API" &&
            native_candidate_status_label(discogs_group)=="Unmatched",
            "unverified Discogs version is visibly unmatched with official API provenance");
    auto physical_group=*field(verified,"Physical / CUSTOM");
    physical_group.reason="local_physical_group";
    require(native_candidate_source_label(physical_group)=="Local physical" &&
            native_candidate_status_label(physical_group)=="Keep original",
            "custom multivalue physical source remains keep-original in native review");
    // Exact physical album comparison, including hidden-source conflicts.
    auto album_case_second=physical;
    album_case_second.fields[0].values={"Track Two (Extended Mix)"};
    album_case_second.fields[2].values={"2"};
    album_case_second.fields.push_back({"DJ_NOTES",{"Keep","Both"}});
    const auto album_case_original_second=album_case_second;
    const auto album_case_original_first=physical;
    const auto album_case_batch=review_discogs_physical_batch({
        {0,physical,242000,true},{1,album_case_second,242000,true}},exact);
    require(album_case_batch.complete && album_case_batch.matched==2 &&
            field(album_case_batch.rows,"Batch / MATCH")->state==FieldReviewState::Unchanged &&
            field(album_case_batch.rows,"Physical #1 / MATCH")->state==FieldReviewState::Unchanged &&
            field(album_case_batch.rows,"Physical #2 / MATCH")->state==FieldReviewState::Unchanged &&
            field(album_case_batch.rows,"Physical #2 / Original DJ_NOTES")->original_values==
                std::vector<std::string>({"Keep","Both"}) &&
            field(album_case_batch.rows,"Physical #1 / Original REPLAYGAIN_TRACK_GAIN") &&
            field(album_case_batch.rows,"Physical #2 / Provider TITLE") &&
            album_case_second==album_case_original_second && physical==album_case_original_first,
            "exact two-file Discogs album preserves original vectors");
    auto album_case_first_album=physical,album_case_second_album=album_case_second;
    album_case_first_album.fields.push_back({"ALBUM",{"Exact EP"}});
    album_case_second_album.fields.push_back({"ALBUM",{"Exact EP"}});
    const auto album_case_no_op=review_discogs_physical_batch({
        {0,album_case_first_album,242000,true},{1,album_case_second_album,242000,true}},exact);
    require(album_case_no_op.complete &&
            field(album_case_no_op.rows,"Batch / ALBUM")->state==FieldReviewState::Unchanged,
            "already tagged album is unchanged");
    album_case_second_album.fields.back().values={"Different Album"};
    const auto album_case_mixed=review_discogs_physical_batch({
        {0,album_case_first_album,242000,true},{1,album_case_second_album,242000,true}},exact);
    require(!album_case_mixed.complete && album_case_mixed.matched==0 &&
            field(album_case_mixed.rows,"Batch / ALBUM")->state==FieldReviewState::Blocked,
            "album_case_mixed local albums cannot certify edition");
    auto album_case_duplicate=album_case_first_album;
    album_case_duplicate.fields.push_back({"album",{"Exact EP"}});
    require(!review_discogs_physical_batch({
        {0,album_case_duplicate,242000,true},{1,album_case_second,242000,true}},exact).complete,
        "album_case_duplicate ALBUM must not be flattened");
    auto album_case_remix=album_case_second;
    album_case_remix.fields[0].values={"Track Two (Radio Edit)"};
    require(!review_discogs_physical_batch({
        {0,physical,242000,true},{1,album_case_remix,242000,true}},exact).complete,
        "different album_case_remix blocks full album");
    auto album_case_wrong_barcode=album_case_second;
    album_case_wrong_barcode.fields.push_back({"BARCODE",{"not-the-edition"}});
    const auto album_case_conflict=review_discogs_physical_batch({
        {0,physical,242000,true},{1,album_case_wrong_barcode,242000,true}},identified);
    require(!album_case_conflict.complete && album_case_conflict.matched==0 &&
            field(album_case_conflict.rows,"Physical #2 / Original BARCODE"),
            "hidden album_case_second-file identifier album_case_conflict blocks entire album_case_batch");
    auto album_case_forged=exact;
    album_case_forged.tracks[1].fields.front().source_id="foreign/track/2";
    require(!review_discogs_physical_batch({
        {0,physical,242000,true},{1,album_case_second,242000,true}},album_case_forged).complete,
        "album_case_forged track provenance never certifies album");
    // Retain both independently owned temporary results under GCC 16
    // -Wdangling-pointer= rather than chaining temporaries in a boolean.
    const auto unqualified_physical_review=review_discogs_physical_batch({
        {0,physical,242000,true},{1,album_case_second,242000,false}},exact);
    const auto missing_duration_review=review_discogs_physical_batch({
        {0,physical,242000,true},{1,album_case_second,-1,true}},exact);
    require(!unqualified_physical_review.complete && !missing_duration_review.complete,
        "unqualified physical or missing duration fails closed");
    bool album_case_rejected=false;
    try{(void)review_discogs_physical_batch({{0,physical,242000,true}},exact);}
    catch(const std::invalid_argument&){album_case_rejected=true;}
    require(album_case_rejected,"single source is not an album album_case_batch");
    album_case_rejected=false;
    try{(void)review_discogs_physical_batch({
        {0,physical,242000,true},{0,album_case_second,242000,true}},exact);}
    catch(const std::invalid_argument&){album_case_rejected=true;}
    require(album_case_rejected,"album_case_duplicate captured physical source identity album_case_rejected");
    album_case_rejected=false;
    try{(void)review_discogs_physical_batch(
        std::vector<PhysicalBatchTrack>(129,{0,physical,242000,true}),exact);}
    catch(const std::invalid_argument&){album_case_rejected=true;}
    require(album_case_rejected,"over-128 selection album_case_rejected before analysis");
    // Native grouped read-only diagnostics must identify the *captured*
    // physical source responsible for a blocked batch. No field may stage.
    const auto* album_conflict_row=field(
        album_case_mixed.rows,"Physical #2 / MATCH");
    require(album_conflict_row &&
            album_conflict_row->reason=="discogs_batch_CONFLICTING_ALBUM" &&
            album_conflict_row->candidate.values.front().find(
                "CONFLICTING_ALBUM")!=std::string::npos,
            "Discogs conflicting second album identifies exact physical source");
    const auto album_duplicate_review=review_discogs_physical_batch({
        {0,album_case_duplicate,242000,true},
        {1,album_case_second,242000,true}},exact);
    require(field(album_duplicate_review.rows,"Physical #1 / MATCH") &&
            field(album_duplicate_review.rows,"Physical #1 / MATCH")->reason==
                "discogs_batch_AMBIGUOUS_ALBUM",
            "duplicate case-insensitive ALBUM tags identify first physical source");
    require(field(album_case_conflict.rows,"Physical #2 / MATCH") &&
            field(album_case_conflict.rows,"Physical #2 / MATCH")->reason==
                "discogs_batch_EDITION_IDENTIFIER_CONFLICT",
            "wrong hidden BARCODE is source-specific, never approved");
    const auto unqualified_source=review_discogs_physical_batch({
        {0,physical,242000,true},{1,album_case_second,242000,false}},exact);
    const auto bad_duration=review_discogs_physical_batch({
        {0,physical,242000,true},{1,album_case_second,-1,true}},exact);
    require(field(unqualified_source.rows,"Physical #2 / MATCH") &&
            field(unqualified_source.rows,"Physical #2 / MATCH")->reason==
                "discogs_batch_NOT_PHYSICAL_SOURCE" &&
            field(bad_duration.rows,"Physical #2 / MATCH") &&
            field(bad_duration.rows,"Physical #2 / MATCH")->reason==
                "discogs_batch_DURATION_UNQUALIFIED",
            "virtual and invalid duration blockers cannot become release matches");
    auto album_artist_disagreement_first=physical;
    auto album_artist_disagreement_second=album_case_second;
    album_artist_disagreement_first.fields.push_back(
        {"ALBUM ARTIST",{"Artist One"}});
    album_artist_disagreement_second.fields.push_back(
        {"ALBUM ARTIST",{"Artist Two"}});
    const auto album_artist_disagreement=review_discogs_physical_batch({
        {0,album_artist_disagreement_first,242000,true},
        {1,album_artist_disagreement_second,242000,true}},exact);
    require(!album_artist_disagreement.complete &&
            field(album_artist_disagreement.rows,"Physical #2 / MATCH") &&
            field(album_artist_disagreement.rows,"Physical #2 / MATCH")->reason==
                "discogs_batch_CONFLICTING_ALBUM_ARTIST",
            "contradictory album artist is not flattened across tracks");
    auto album_invalid_title=album_case_second;
    album_invalid_title.fields[0].values.clear();
    const auto no_track_identity=review_discogs_physical_batch({
        {0,physical,242000,true},{1,album_invalid_title,242000,true}},exact);
    require(field(no_track_identity.rows,"Physical #2 / MATCH") &&
            field(no_track_identity.rows,"Physical #2 / MATCH")->reason==
                "discogs_batch_TRACK_IDENTITY_UNQUALIFIED",
            "missing local title blocks exact-edition comparison with reason");
    const auto wrong_mix_review=review_discogs_physical_batch({
        {0,physical,242000,true},{1,album_case_remix,242000,true}},exact);
    require(field(wrong_mix_review.rows,"Physical #2 / MATCH") &&
            field(wrong_mix_review.rows,"Physical #2 / MATCH")->reason==
                "discogs_batch_track_unverified" &&
            field(wrong_mix_review.rows,"Physical #2 / MATCH")
                ->candidate.values.front().find("title/mix/number/duration")!=
                    std::string::npos,
            "qualified physical source with wrong remix reports edition mismatch");
    const auto disc_scope_valid=review_physical_album_batch_scope(2,
        {{0,true,true,false},{1,true,true,false}},
        "discogs",exact.edition_id);
    require(disc_scope_valid.eligible && disc_scope_valid.rows.empty(),
            "Discogs scope preserves exact two-track physical album comparison");
    const auto disc_scope_mixed=review_physical_album_batch_scope(3,
        {{0,true,true,false},{1,false,true,false},{2,true,false,false}},
        "discogs",exact.edition_id);
    require(!disc_scope_mixed.eligible && disc_scope_mixed.rows.size()==3 &&
            native_candidate_source_label(disc_scope_mixed.rows[1])==
                "Local batch selection (read-only)" &&
            disc_scope_mixed.rows.front().state==FieldReviewState::Blocked &&
            disc_scope_mixed.rows[1].reason=="album_batch_scope_NOT_PHYSICAL" &&
            disc_scope_mixed.rows[2].reason=="album_batch_scope_VIRTUAL_SUBSONG" &&
            disc_scope_mixed.rows[1].candidate.source_id==exact.edition_id,
            "Discogs mixed batch reports physical source ordinal and provenance");
    const auto disc_scope_large=review_physical_album_batch_scope(
        129,{},"discogs",exact.edition_id);
    require(!disc_scope_large.eligible && disc_scope_large.rows.size()==1 &&
            disc_scope_large.rows.front().state==FieldReviewState::Blocked,
            "Discogs selection above 128 never silently attempts a whole-library scan");
    // FB-SHARED-06A: actual single, batch and independent staging consumers.
    const auto position_case=[&](std::vector<std::string> values,bool allowed) {
        auto doc=physical;
        doc.fields[2].values=std::move(values);
        const auto preserved=doc;
        const auto position_rows=review_discogs_physical_edition(doc,exact,242000);
        require((field(position_rows,"Album / ALBUM")->state!=FieldReviewState::Blocked)==allowed &&
            independently_verified_discogs_track(doc,exact,242000).has_value()==allowed &&
            (!physical_discogs_stageable_evidence(exact,doc,242000,verified).empty())==allowed &&
            doc==preserved,"position evidence gates fresh and old rendered staging");
        const auto batch=review_discogs_physical_batch({
            {0,doc,242000,true},{1,album_case_second,242000,true}},exact);
        require(batch.complete==allowed && doc==preserved,
            "position evidence gates exact physical batch without changing originals");
    };
    for(const auto* raw:{"1","01"," 01 / 02 ","1/2"})
        position_case({raw},true);
    for(const auto* raw:{"2/12","2/2"," 2 ","1/3","1/1","2/1","1/0",
                        "1/2/3","1junk","0","-1","+1","257","1/257",
                        "2147483648",""})
        position_case({raw},false);
    position_case({},false);
    position_case({"1","2"},false);
    auto absent_position=physical;
    absent_position.fields.erase(absent_position.fields.begin()+2);
    require(independently_verified_discogs_track(absent_position,exact,242000).has_value(),
        "genuinely absent optional position remains neutral");
    auto duplicate_position=physical;
    duplicate_position.fields.push_back({"tracknumber",{"1"}});
    const auto duplicate_rows=review_discogs_physical_edition(duplicate_position,exact,242000);
    require(field(duplicate_rows,"Release Track 1 / MATCH")->reason==
        "discogs_live_match_local_position_invalid" &&
        physical_discogs_stageable_evidence(exact,duplicate_position,242000,verified).empty(),
        "duplicate case-insensitive positions remain present-invalid");
    auto numbered=exact;
    numbered.tracks[0].disc_number=1;
    numbered.tracks[1].disc_number=2;
    numbered.tracks[1].track_number=1;
    auto multi_disc=physical;
    multi_disc.fields[2].values={"1/1"};
    multi_disc.fields.push_back({"DISCNUMBER",{"1/2"}});
    require(independently_verified_discogs_track(multi_disc,numbered,242000).has_value(),
        "explicit disc-local total and exact disc/track may match");
    multi_disc.fields[2].values={"1/2"};
    require(independently_verified_discogs_track(multi_disc,numbered,242000).has_value(),
        "whole release total also supported with explicit disc");
    multi_disc.fields.back().values={"2/2"};
    require(!independently_verified_discogs_track(multi_disc,numbered,242000),
        "compound disc position cannot erase conflicting disc");
    multi_disc.fields.back().values={"1/3"};
    const auto wrong_total=review_discogs_physical_edition(multi_disc,numbered,242000);
    require(field(wrong_total,"Release Track 1 / MATCH")->reason==
        "discogs_live_match_position_total_conflict" &&
        !independently_verified_discogs_track(multi_disc,numbered,242000),
        "qualified disc total conflict is visible and blocks staging");
    // Separate totals and compound numbers must agree; preserve all tag
    // vectors and never let a previously rendered review bypass the gate.
    const auto separate_case=[&](djmeta::MetadataDocument doc,bool allowed) {
        const auto original=doc;
        const auto rows=review_discogs_physical_edition(doc,exact,242000);
        const std::vector<PhysicalBatchTrack> sources{
            {7,doc,242000,true},{3,album_case_second,242000,true}};
        const auto batch=review_discogs_physical_batch(sources,exact);
        require((field(rows,"Album / ALBUM")->state!=FieldReviewState::Blocked)==allowed &&
            independently_verified_discogs_track(doc,exact,242000).has_value()==allowed &&
            (!physical_discogs_stageable_evidence(exact,doc,242000,verified).empty())==allowed &&
            batch.complete==allowed && doc==original &&
            sources.front().originals==original,
            "separate totals gate review, staging and original batch IDs");
    };
    for(const auto* name:{"TOTALTRACKS","TRACKTOTAL","totaltracks"}) {
        auto doc=physical;
        doc.fields.push_back({name,{" 02 "}});
        separate_case(doc,true);
        doc.fields.back().values={"3"};
        separate_case(doc,false);
        doc.fields.back().values={"2/2"};
        separate_case(doc,false);
        doc.fields.back().values={"2","2"};
        separate_case(doc,false);
        doc.fields.back().values={};
        separate_case(doc,false);
    }
    auto total_only=absent_position;
    total_only.fields.push_back({"TOTALTRACKS",{"2"}});
    require(discogs_physical_position(total_only,"TRACKNUMBER").number==-1,
        "total alone never supplies a track position");
    separate_case(total_only,true);
    total_only.fields.back().values={"3"};
    separate_case(total_only,false);
    auto aliases=physical;
    aliases.fields[2].values={"1/2"};
    aliases.fields.push_back({"TOTALTRACKS",{"2"}});
    aliases.fields.push_back({"TRACKTOTAL",{"02"}});
    separate_case(aliases,true);
    aliases.fields.back().values={"1"};
    separate_case(aliases,false);
    aliases.fields.pop_back();
    aliases.fields.push_back({"totaltracks",{"2"}});
    separate_case(aliases,false);
    auto separate_disc=multi_disc;
    separate_disc.fields.back().values={"1"};
    separate_disc.fields.push_back({"TOTALDISCS",{"2"}});
    separate_disc.fields.push_back({"DISCTOTAL",{"02"}});
    require(independently_verified_discogs_track(separate_disc,numbered,242000).has_value(),
        "separate matching disc totals retain exact physical identity");
    separate_disc.fields.back().values={"3"};
    require(!independently_verified_discogs_track(separate_disc,numbered,242000),
        "contradictory total aliases cannot become a match");
    separate_disc.fields.pop_back();
    separate_disc.fields.back().values={"3"};
    require(!independently_verified_discogs_track(separate_disc,numbered,242000),
        "separate disc total must agree with explicitly qualified release disc count");
    auto opaque=exact;
    opaque.tracks[0].source_track_id="A1";
    opaque.tracks[0].track_number=-1;
    require(independently_verified_discogs_track(absent_position,opaque,242000).has_value(),
        "provider opaque position stays unknown rather than invented");
    std::cout<<"Discogs read-only physical edition review PASS\n";
}
