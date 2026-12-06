#include "djmeta/precision_cue_assemble.h"
#include "djmeta/precision_cue_disc_choices.h"
#include "djmeta/precision_cue_mapping_undo.h"

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <algorithm>
#include <string>

using namespace djmeta;

namespace {
PrecisionCuePreviewRequest fixture() {
    PrecisionCuePreviewRequest r;
    r.reference.provider = "deezer";
    r.reference.provider_release_id = "synthetic-reference";
    r.reference.album_title = "Synthetic Mix (DJ Mix)";
    r.reference.album_performer = "Various Artists";
    r.reference.tracks = {
        {1, 1, "Opening (Mixed)", "DJ One", 100001},
        {1, 2, "Second (Mixed)", "DJ Two", 100002},
        {2, 1, "Opening Two (Mixed)", "DJ Three", 200001},
        {2, 2, "Finale (Mixed)", "DJ Four", 200002},
    };
    auto candidate = r.reference;
    candidate.provider = "apple";
    candidate.provider_release_id = "synthetic-apple";
    r.candidates.push_back(candidate);
    r.physical_discs = {{"Disc 1.mp3", 200003}, {"Disc 2.mp3", 400003}};
    r.genre = "Electronic";
    r.release_date = "2026";
    return r;
}

void calendar_date_studio_preview_gates() {
    auto f = fixture();
    f.reference.tracks.resize(2);
    f.candidates[0].tracks.resize(2);
    f.physical_discs.resize(1);
    f.genre.clear();
    f.release_date = "2025-02-29";
    auto preview = make_precision_cue_release_preview(f);
    assert(preview.state == PrecisionCueMatchState::Rejected && preview.discs.empty());
    assert(preview.diagnostics.back() == "CUE_DATE_INVALID");
    f.release_date = "2024-02-29";
    preview = make_precision_cue_release_preview(f);
    assert(preview.state == PrecisionCueMatchState::Review && preview.discs.size() == 1);
    assert(preview.header_provenance.release_date ==
           PrecisionCueHeaderFieldOrigin::ManualUnverified);
    f.release_date.clear();
    f.reference.release_date = "2024-02-29";
    f.candidates[0].release_date = "2024-02-29";
    preview = make_precision_cue_release_preview(f);
    assert(preview.state == PrecisionCueMatchState::Selected && preview.preview_qualified);
    assert(preview.header_provenance.release_date ==
           PrecisionCueHeaderFieldOrigin::SelectedCatalog);
    f.candidates[0].release_date = "2025-02-29";
    preview = make_precision_cue_release_preview(f);
    assert(preview.state == PrecisionCueMatchState::Rejected && preview.discs.empty());
}


void sourced_partial_date_single_disc_review() {
    auto f = fixture();
    f.reference.tracks.resize(2);
    f.candidates[0].tracks.resize(2);
    f.physical_discs.resize(1);
    f.genre.clear();
    f.release_date.clear();
    f.reference.release_date = "2024";
    f.candidates[0].release_date = "2024-02-29";
    // A compatible edition can be discovered, but a standalone preview
    // must not silently promote the missing month/day to sourced proof.
    assert(match_precision_cue_releases(f.reference, f.candidates).state ==
           PrecisionCueMatchState::Selected);
    auto preview = make_precision_cue_release_preview(f);
    assert(preview.state == PrecisionCueMatchState::Review);
    assert(!preview.preview_qualified && preview.discs.size() == 1);
    assert(preview.header_provenance.release_date ==
           PrecisionCueHeaderFieldOrigin::SelectedCatalog);
    assert(preview.discs[0].external_cue_utf8.find(
        "REM DATE \"2024-02-29\"\n") != std::string::npos);
    assert(preview.discs[0].boundaries.front().cue_frame == 0);
    assert(std::find(preview.diagnostics.begin(), preview.diagnostics.end(),
                     "CUE_RELEASE_DATE_PRECISION_REVIEW") != preview.diagnostics.end());

    // Both directions are conservative: do not manufacture a day when the
    // selected provider knows only the year.
    f.reference.release_date = "2024-02-29";
    f.candidates[0].release_date = "2024";
    preview = make_precision_cue_release_preview(f);
    assert(preview.state == PrecisionCueMatchState::Review);
    assert(!preview.preview_qualified && preview.discs.size() == 1);
    assert(preview.discs[0].external_cue_utf8.find(
        "REM DATE \"2024\"\n") != std::string::npos);

    // Equal precision and equal evidence remain a valid preview.
    f.reference.release_date = "2024";
    preview = make_precision_cue_release_preview(f);
    assert(preview.state == PrecisionCueMatchState::Selected);
    assert(preview.preview_qualified && preview.discs.size() == 1);

    // Incompatible known months cannot be rescued by a review checkbox.
    f.reference.release_date = "2024-03";
    f.candidates[0].release_date = "2024-02-29";
    preview = make_precision_cue_release_preview(f);
    assert(preview.state == PrecisionCueMatchState::Review);
    assert(!preview.preview_qualified && preview.discs.empty());
}

void header_catalog_provenance_regressions() {
    auto f = fixture();
    // One unambiguous physical disc isolates the header review gate from
    // the independent multi-disc identity review.
    f.reference.tracks.resize(2);
    f.candidates[0].tracks.resize(2);
    f.physical_discs.resize(1);
    auto manual = make_precision_cue_release_preview(f);
    assert(manual.state == PrecisionCueMatchState::Review);
    assert(!manual.preview_qualified && manual.discs.size() == 1);
    assert(manual.header_provenance.genre == PrecisionCueHeaderFieldOrigin::ManualUnverified);
    assert(manual.header_provenance.release_date == PrecisionCueHeaderFieldOrigin::ManualUnverified);
    assert(manual.discs[0].external_cue_utf8.find("REM GENRE \"Electronic\"\n") != std::string::npos);
    assert(manual.discs[0].external_cue_utf8.find("REM DATE \"2026\"\n") != std::string::npos);

    f.candidates[0].genre = "Electronic";
    f.candidates[0].release_date = "2026";
    auto catalog = make_precision_cue_release_preview(f);
    assert(catalog.state == PrecisionCueMatchState::Selected && catalog.preview_qualified);
    assert(catalog.header_provenance.genre == PrecisionCueHeaderFieldOrigin::SelectedCatalog);
    assert(catalog.header_provenance.release_date == PrecisionCueHeaderFieldOrigin::SelectedCatalog);
    f.genre.clear();
    f.release_date.clear();
    auto inherited = make_precision_cue_release_preview(f);
    assert(inherited.state == PrecisionCueMatchState::Selected && inherited.preview_qualified);
    assert(inherited.discs[0].external_cue_utf8 == catalog.discs[0].external_cue_utf8);
    assert(inherited.header_provenance.genre == PrecisionCueHeaderFieldOrigin::SelectedCatalog);
    assert(inherited.header_provenance.release_date == PrecisionCueHeaderFieldOrigin::SelectedCatalog);

    f.genre = "Different Genre";
    f.release_date = "2025";
    auto conflict = make_precision_cue_release_preview(f);
    assert(conflict.state == PrecisionCueMatchState::Review && !conflict.preview_qualified);
    assert(conflict.header_provenance.genre ==
           PrecisionCueHeaderFieldOrigin::ConflictsWithSelectedCatalog);
    assert(conflict.header_provenance.release_date ==
           PrecisionCueHeaderFieldOrigin::ConflictsWithSelectedCatalog);
    assert(conflict.discs[0].external_cue_utf8.find("REM GENRE \"Different Genre\"\n") != std::string::npos);
    assert(conflict.discs[0].external_cue_utf8.find("REM DATE \"2025\"\n") != std::string::npos);
    f.genre.clear(); f.release_date.clear();
    f.candidates[0].genre.clear(); f.candidates[0].release_date.clear();
    auto absent = make_precision_cue_release_preview(f);
    assert(absent.state == PrecisionCueMatchState::Selected && absent.preview_qualified);
    assert(absent.header_provenance.genre == PrecisionCueHeaderFieldOrigin::Absent);
    assert(absent.header_provenance.release_date == PrecisionCueHeaderFieldOrigin::Absent);
    assert(absent.discs[0].external_cue_utf8.find("REM GENRE") == std::string::npos);
    assert(absent.discs[0].external_cue_utf8.find("REM DATE") == std::string::npos);
}

void selected_two_discs() {
    const auto r = make_precision_cue_release_preview(fixture());
    assert(r.state == PrecisionCueMatchState::Review);
    assert(!r.preview_qualified && r.discs.size() == 2);
    assert(r.provider == "apple" && r.provider_release_id == "synthetic-apple");
    assert(r.discs[0].total_duration_ms == 200003);
    assert(r.discs[1].total_duration_ms == 400003);
    assert(r.discs[0].boundaries[0].cue_frame == 0);
    assert(r.discs[1].boundaries[0].cue_frame == 0);
    assert(r.discs[0].external_cue_utf8.find("FILE \"Disc 1.mp3\" WAVE") != std::string::npos);
    assert(r.discs[1].external_cue_utf8.find("REM DISCNUMBER 2") != std::string::npos);
    assert(r.discs[0].external_cue_utf8.find("INDEX 01 01:40:00") != std::string::npos);
}

void fail_closed() {
    auto f = fixture();
    f.physical_discs.pop_back();
    auto r = make_precision_cue_release_preview(f);
    assert(r.state == PrecisionCueMatchState::Rejected && r.discs.empty());

    f = fixture(); f.physical_discs[1].mp3_basename = "../escape.mp3";
    r = make_precision_cue_release_preview(f);
    assert(r.state == PrecisionCueMatchState::Rejected && r.discs.empty());

    f = fixture(); f.physical_discs[1].mp3_basename = "CON.mp3";
    r = make_precision_cue_release_preview(f);
    assert(r.state == PrecisionCueMatchState::Rejected && r.discs.empty());

    f = fixture(); f.physical_discs[1].measured_duration_ms += 3001;
    r = make_precision_cue_release_preview(f);
    assert(r.state == PrecisionCueMatchState::Rejected && r.discs.empty());

    f = fixture(); f.candidates[0].tracks[2].title = "Opening Two (Original Mix)";
    r = make_precision_cue_release_preview(f);
    assert(r.state == PrecisionCueMatchState::Rejected && r.discs.empty());

    f = fixture(); auto second = f.candidates[0];
    second.provider_release_id = "second-edition"; f.candidates.push_back(second);
    r = make_precision_cue_release_preview(f);
    assert(r.state == PrecisionCueMatchState::Ambiguous && r.discs.empty());

    f = fixture(); f.reference.tracks[0].duration_ms = 0;
    r = make_precision_cue_release_preview(f);
    assert(r.state == PrecisionCueMatchState::Review && r.discs.empty());

    f = fixture(); f.physical_discs[1].measured_duration_ms = -1;
    r = make_precision_cue_release_preview(f);
    assert(r.state == PrecisionCueMatchState::Rejected && r.discs.empty());
}

void duration_review() {
    auto f = fixture(); f.physical_discs[0].measured_duration_ms = 0;
    auto r = make_precision_cue_release_preview(f);
    assert(r.state == PrecisionCueMatchState::Review && !r.preview_qualified);
    assert(r.discs.size() == 2);

    f = fixture(); f.physical_discs[1].measured_duration_ms += 1001;
    r = make_precision_cue_release_preview(f);
    assert(r.state == PrecisionCueMatchState::Review && r.discs.size() == 2);

    f = fixture(); f.physical_discs[1].measured_duration_ms += 1000;
    r = make_precision_cue_release_preview(f);
    assert(r.state == PrecisionCueMatchState::Review && !r.preview_qualified);
}

void disc_mapping_regressions() {
    auto f = fixture();
    // Sorted basenames deliberately disagree with the provider's disc order.
    f.physical_discs = {{"A - Disc 2.mp3", 400003}, {"Z - Disc 1.mp3", 200003}};
    auto r = make_precision_cue_release_preview(f);
    assert(r.state == PrecisionCueMatchState::Review && !r.preview_qualified);
    assert(r.discs.size() == 2);
    assert(r.discs[0].external_cue_utf8.find("FILE \"Z - Disc 1.mp3\" WAVE") != std::string::npos);
    assert(r.discs[1].external_cue_utf8.find("FILE \"A - Disc 2.mp3\" WAVE") != std::string::npos);

    f = fixture();
    f.physical_discs[0].measured_duration_ms = 0;
    f.physical_discs[1].measured_duration_ms = 0;
    r = make_precision_cue_release_preview(f);
    assert(r.state == PrecisionCueMatchState::Ambiguous && r.discs.empty());

    // Identical disc lengths admit two permutations: fail closed.
    const auto ambiguous = resolve_precision_cue_disc_mapping(
        {200003, 200003}, {{"A.mp3", 200003}, {"B.mp3", 200003}});
    assert(ambiguous.state == PrecisionCueMatchState::Ambiguous);
    assert(ambiguous.physical_index_by_disc.empty());

    const auto single = resolve_precision_cue_disc_mapping(
        {200003}, {{"Single.mp3", 200003}});
    assert(single.state == PrecisionCueMatchState::Selected);
    assert(single.physical_index_by_disc.size() == 1 &&
           single.physical_index_by_disc[0] == 0);
    const auto unknown = resolve_precision_cue_disc_mapping(
        {200003}, {{"Single.mp3", 0}});
    assert(unknown.state == PrecisionCueMatchState::Review);

    f = fixture();
    f.physical_discs[1].measured_duration_ms = 24LL * 60 * 60 * 1000 + 1;
    r = make_precision_cue_release_preview(f);
    assert(r.state == PrecisionCueMatchState::Rejected && r.discs.empty());

    f = fixture();
    f.physical_discs[0].mp3_basename = "disc 2.MP3";
    r = make_precision_cue_release_preview(f);
    assert(r.state == PrecisionCueMatchState::Rejected && r.discs.empty());
}

void explicitly_reviewed_disc_mapping() {
    auto f = fixture();
    // Two same-length discs: duration-only matching must remain ambiguous.
    f.reference.tracks[2].duration_ms = 100001;
    f.reference.tracks[3].duration_ms = 100002;
    f.candidates[0].tracks[2].duration_ms = 100001;
    f.candidates[0].tracks[3].duration_ms = 100002;
    f.physical_discs = {{"B.mp3", 200003}, {"A.mp3", 200003}};
    auto r = make_precision_cue_release_preview(f);
    assert(r.state == PrecisionCueMatchState::Ambiguous && r.discs.empty());

    // User explicitly chooses the reversed order: proposal only, never auto-approved.
    f.reviewed_physical_index_by_disc = {1, 0};
    r = make_precision_cue_release_preview(f);
    assert(r.state == PrecisionCueMatchState::Review && !r.preview_qualified);
    assert(r.discs.size() == 2);
    assert(r.discs[0].external_cue_utf8.find("FILE \"A.mp3\" WAVE") != std::string::npos);
    assert(r.discs[1].external_cue_utf8.find("FILE \"B.mp3\" WAVE") != std::string::npos);

    // Explicit duplicate assignment is never accepted, even with equal durations.
    f.reviewed_physical_index_by_disc = {0, 0};
    r = make_precision_cue_release_preview(f);
    assert(r.state == PrecisionCueMatchState::Rejected && r.discs.empty());
    f.reviewed_physical_index_by_disc = {0, 2};
    r = make_precision_cue_release_preview(f);
    assert(r.state == PrecisionCueMatchState::Rejected && r.discs.empty());
    f.reviewed_physical_index_by_disc = {0};
    r = make_precision_cue_release_preview(f);
    assert(r.state == PrecisionCueMatchState::Rejected && r.discs.empty());

    f.reviewed_physical_index_by_disc = {1, 0};
    f.physical_discs[0].measured_duration_ms += 4000;
    r = make_precision_cue_release_preview(f);
    assert(r.state == PrecisionCueMatchState::Rejected && r.discs.empty());

    f.physical_discs[0].measured_duration_ms = 0;
    f.physical_discs[1].measured_duration_ms = 0;
    r = make_precision_cue_release_preview(f);
    assert(r.state == PrecisionCueMatchState::Review && !r.preview_qualified);
    assert(r.discs.size() == 2);
}
}


void partial_disc_mapping_validation() {
    const std::vector<std::int64_t> durations = {200003, 400003};
    const std::vector<PrecisionCuePhysicalDisc> files = {
        {"Disc 1.mp3", 200003}, {"Disc 2.mp3", 400003}
    };
    auto r = validate_precision_cue_partial_disc_mapping(durations, files, {0, 2});
    assert(r.state == PrecisionCueMatchState::Review);
    assert(r.physical_index_by_disc.empty());
    r = validate_precision_cue_partial_disc_mapping(durations, files, {0, 1});
    assert(r.state == PrecisionCueMatchState::Review);
    assert(r.physical_index_by_disc.size() == 2);
    r = validate_precision_cue_partial_disc_mapping(durations, files, {0, 0});
    assert(r.state == PrecisionCueMatchState::Rejected);
    r = validate_precision_cue_partial_disc_mapping(durations, files, {1, 2});
    assert(r.state == PrecisionCueMatchState::Rejected);
    r = validate_precision_cue_partial_disc_mapping(durations, files, {0, 3});
    assert(r.state == PrecisionCueMatchState::Rejected);
    r = validate_precision_cue_partial_disc_mapping(durations, files, {0});
    assert(r.state == PrecisionCueMatchState::Rejected);
    r = validate_precision_cue_partial_disc_mapping(
        {200003, 200003}, {{"A.mp3", 200003}, {"B.mp3", 200003}}, {1, 0});
    assert(r.state == PrecisionCueMatchState::Review);
    assert(r.physical_index_by_disc.size() == 2);
}


void impossible_partial_completion_regression() {
    const std::vector<std::int64_t> durations = {100000, 104000, 110000};
    const std::vector<PrecisionCuePhysicalDisc> files = {
        {"A.mp3", 100000}, {"B.mp3", 102000}, {"C.mp3", 110000}
    };
    const auto valid = validate_precision_cue_partial_disc_mapping(
        durations, files, {0, 3, 3});
    assert(valid.state == PrecisionCueMatchState::Review);
    assert(valid.physical_index_by_disc.empty());
    const auto impossible = validate_precision_cue_partial_disc_mapping(
        durations, files, {1, 3, 3});
    assert(impossible.state == PrecisionCueMatchState::Rejected);
    assert(impossible.physical_index_by_disc.empty());
    assert(!impossible.diagnostics.empty());
    assert(impossible.diagnostics.back() == "PARTIAL_DISC_MAPPING_NO_COMPLETION");
    const auto complete = validate_precision_cue_partial_disc_mapping(
        durations, files, {0, 1, 2});
    assert(complete.state == PrecisionCueMatchState::Review);
    assert(complete.physical_index_by_disc.size() == 3);
}


void disc_choice_inspection_regressions() {
    using Status=PrecisionCueDiscChoiceStatus;
    const std::vector<std::int64_t> totals{100000,104000,110000};
    const std::vector<PrecisionCuePhysicalDisc> files{{"A.mp3",100000},{"B.mp3",102000},{"C.mp3",110000}};
    const std::vector<std::size_t> unassigned{3,3,3};
    const auto choices=inspect_precision_cue_disc_choices(totals,files,unassigned,0);
    assert(choices.size()==3 && choices[0].physical_index==0 && choices[1].physical_index==1 &&
           choices[0].status==Status::Reviewable && choices[0].measured_minus_catalog_ms==0 &&
           choices[1].status==Status::NoCompletion && choices[1].measured_minus_catalog_ms==2000 &&
           choices[2].status==Status::DurationIncompatible && choices[2].measured_minus_catalog_ms==10000);
    assert(unassigned==std::vector<std::size_t>({3,3,3}));
    const std::vector<std::size_t> partial{0,3,3};
    const auto remaining=inspect_precision_cue_disc_choices(totals,files,partial,1);
    assert(remaining[0].status==Status::UsedByOtherDisc && remaining[0].assigned_disc_index==0 &&
           remaining[0].measured_minus_catalog_ms==-4000 && remaining[1].status==Status::Reviewable &&
           !remaining[1].assigned_disc_index && remaining[1].measured_minus_catalog_ms==-2000);
    const std::vector<std::int64_t> equal_totals{100000,100000};
    const std::vector<PrecisionCuePhysicalDisc> unknown{{"Known.mp3",100000},{"Unknown.mp3",0}};
    const std::vector<std::size_t> two_unassigned{2,2};
    const auto ambiguous=inspect_precision_cue_disc_choices(equal_totals,unknown,two_unassigned,0);
    assert(ambiguous[0].status==Status::Reviewable && ambiguous[1].status==Status::Reviewable &&
           !ambiguous[1].measured_minus_catalog_ms && two_unassigned==std::vector<std::size_t>({2,2}));
    const std::vector<std::size_t> complete{0,1,2};
    const auto retained=inspect_precision_cue_disc_choices(totals,files,complete,0);
    assert(retained[0].status==Status::Reviewable && retained[1].status==Status::UsedByOtherDisc &&
           retained[1].assigned_disc_index==1 && complete==std::vector<std::size_t>({0,1,2}));
    const auto rejects=[&](auto action) {
        bool rejected=false; try { action(); } catch(const std::invalid_argument&) { rejected=true; }
        assert(rejected);
    };
    rejects([&]{(void)inspect_precision_cue_disc_choices(totals,files,unassigned,3);});
    const std::vector<std::size_t> duplicate{0,0,3};
    rejects([&]{(void)inspect_precision_cue_disc_choices(totals,files,duplicate,0);});
    const std::vector<std::size_t> impossible{1,3,3};
    rejects([&]{(void)inspect_precision_cue_disc_choices(totals,files,impossible,0);});
    auto invalid_files=files; invalid_files[0].measured_duration_ms=-1;
    rejects([&]{(void)inspect_precision_cue_disc_choices(totals,invalid_files,unassigned,0);});
    invalid_files=files; invalid_files[0].mp3_basename="../unsafe.mp3";
    rejects([&]{(void)inspect_precision_cue_disc_choices(totals,invalid_files,unassigned,0);});
    rejects([&]{(void)precision_cue_disc_choice_label(static_cast<Status>(999));});
    const std::vector<std::int64_t> eight_totals(8,100000);
    std::vector<PrecisionCuePhysicalDisc> eight_files;
    for(std::size_t n=0;n<8;++n) eight_files.push_back({"Choice "+std::to_string(n)+".mp3",100000});
    const std::vector<std::size_t> eight_unassigned(8,8);
    for(std::size_t disc=0;disc<8;++disc) {
        const auto all=inspect_precision_cue_disc_choices(eight_totals,eight_files,eight_unassigned,disc);
        assert(all.size()==8);
        for(std::size_t file=0;file<8;++file)
            assert(all[file].physical_index==file && all[file].status==Status::Reviewable &&
                   all[file].measured_minus_catalog_ms==0);
    }
    assert(eight_unassigned==std::vector<std::size_t>(8,8));
    const std::vector<std::int64_t> single_total{100000};
    const std::vector<PrecisionCuePhysicalDisc> single_file{{"Only.mp3",100000}};
    const std::vector<std::size_t> single_mapping{1};
    assert(inspect_precision_cue_disc_choices(single_total,single_file,single_mapping,0)[0].status==Status::Reviewable);
}

void mapping_only_undo_regressions() {
    const std::vector<std::int64_t> totals{60000,120000};
    const std::vector<PrecisionCuePhysicalDisc> files{{"Second.mp3",120000},{"First.mp3",60000}};
    const std::vector<std::size_t> unassigned{2,2},assigned{1,2},complete{1,0};
    assert(restore_precision_cue_disc_mapping(totals,files,assigned,unassigned,assigned)==unassigned);
    assert(restore_precision_cue_disc_mapping(totals,files,assigned,complete,assigned)==complete);
    // Redo uses the same canonical inverse with endpoints reversed.
    assert(restore_precision_cue_disc_mapping(totals,files,unassigned,assigned,unassigned)==assigned);
    assert(restore_precision_cue_disc_mapping(totals,files,complete,assigned,complete)==assigned);
    assert(assigned==std::vector<std::size_t>({1,2}) && complete==std::vector<std::size_t>({1,0}));
    const auto rejects=[&](auto action) {
        bool rejected=false; try { action(); } catch(const std::invalid_argument&) { rejected=true; }
        assert(rejected);
    };
    rejects([&]{(void)restore_precision_cue_disc_mapping(totals,files,complete,unassigned,assigned);});
    rejects([&]{(void)restore_precision_cue_disc_mapping(totals,files,assigned,assigned,assigned);});
    rejects([&]{(void)restore_precision_cue_disc_mapping(totals,files,complete,unassigned,complete);});
    const std::vector<std::size_t> invalid_previous{0,0};
    rejects([&]{(void)restore_precision_cue_disc_mapping(totals,files,assigned,invalid_previous,assigned);});
    const std::vector<std::size_t> wrong_count{2};
    rejects([&]{(void)restore_precision_cue_disc_mapping(totals,files,assigned,wrong_count,assigned);});
    rejects([&]{(void)restore_precision_cue_disc_mapping(totals,files,unassigned,assigned,complete);});
    const std::vector<std::int64_t> ambiguous_totals{60000,60000};
    const std::vector<PrecisionCuePhysicalDisc> unknown{{"A.mp3",0},{"B.mp3",0}};
    const std::vector<std::size_t> ambiguous_applied{0,2};
    assert(restore_precision_cue_disc_mapping(ambiguous_totals,unknown,ambiguous_applied,
        unassigned,ambiguous_applied)==unassigned);
}

void explicit_disc_swap_regressions() {
    const std::vector<std::int64_t> totals{60000,60000,60000};
    const std::vector<PrecisionCuePhysicalDisc> files{{"A.mp3",60000},{"B.mp3",60000},{"C.mp3",60000}};
    const std::vector<std::size_t> before{0,1,3},after{1,0,3};
    assert(swap_precision_cue_disc_mapping(totals,files,before,0,1)==after);
    assert(swap_precision_cue_disc_mapping(totals,files,after,1,1)==before);
    assert(restore_precision_cue_disc_mapping(totals,files,after,before,after)==before);
    assert(restore_precision_cue_disc_mapping(totals,files,before,after,before)==after);
    assert(before==std::vector<std::size_t>({0,1,3}) && files[0].mp3_basename=="A.mp3");
    const auto rejects=[](auto action) {
        bool denied=false; try {action();} catch(const std::invalid_argument&) {denied=true;}
        assert(denied);
    };
    rejects([&]{(void)swap_precision_cue_disc_mapping(totals,files,before,0,0);}); // same file
    rejects([&]{(void)swap_precision_cue_disc_mapping(totals,files,before,0,2);}); // free MP3
    rejects([&]{(void)swap_precision_cue_disc_mapping(totals,files,before,2,1);}); // unassigned disc
    rejects([&]{(void)swap_precision_cue_disc_mapping(totals,files,before,3,1);});
    rejects([&]{(void)swap_precision_cue_disc_mapping(totals,files,before,0,3);});
    rejects([&]{(void)swap_precision_cue_disc_mapping(totals,files,{0,0,3},0,1);});
    rejects([&]{(void)swap_precision_cue_disc_mapping({60000,120000},
        {{"Long.mp3",120000},{"Short.mp3",60000}},{1,0},0,0);});
    // Valid partial endpoints alone cannot authorize arbitrary two-disc edits.
    rejects([&]{(void)restore_precision_cue_disc_mapping(totals,files,{1,2,3},before,{1,2,3});});
    rejects([&]{(void)restore_precision_cue_disc_mapping(totals,files,{1,2,0},{0,1,2},{1,2,0});});
    rejects([&]{(void)restore_precision_cue_disc_mapping(totals,files,before,before,after);});
    const std::vector<PrecisionCuePhysicalDisc> unknown{{"A.mp3",0},{"B.mp3",0},{"C.mp3",0}};
    assert(swap_precision_cue_disc_mapping(totals,unknown,before,0,1)==after);
}

void eight_disc_end_to_end_read_only_preview() {
    auto request = fixture();
    request.reference.tracks.clear();
    request.candidates[0].tracks.clear();
    request.physical_discs.clear();
    for (unsigned disc = 1; disc <= 8; ++disc) {
        const std::int64_t track_ms = 1000 + 137 * disc;
        for (unsigned track = 1; track <= 99; ++track) {
            const PrecisionCueReleaseTrack entry{
                disc, track, "Synthetic Mixed Track", "Synthetic DJ", track_ms};
            request.reference.tracks.push_back(entry);
            request.candidates[0].tracks.push_back(entry);
        }
        request.physical_discs.push_back({
            "Synthetic Disc " + std::to_string(disc) + ".mp3", 99 * track_ms});
    }
    const auto preview = make_precision_cue_release_preview(request);
    assert(preview.state == PrecisionCueMatchState::Review);
    assert(!preview.preview_qualified && preview.discs.size() == 8);
    for (unsigned disc = 1; disc <= 8; ++disc) {
        const auto& plan = preview.discs[disc - 1];
        assert(plan.boundaries.size() == 99);
        assert(plan.boundaries.front().cue_frame == 0);
        assert(plan.total_duration_ms == 99 * (1000 + 137 * disc));
        assert(plan.external_cue_utf8.find(
            "REM DISCNUMBER " + std::to_string(disc) + "\n") != std::string::npos);
        assert(plan.external_cue_utf8.find(
            "FILE \"Synthetic Disc " + std::to_string(disc) + ".mp3\" WAVE") !=
            std::string::npos);
    }

    request.candidates[0].tracks[99].disc_number = 1;
    const auto invalid = make_precision_cue_release_preview(request);
    assert(invalid.state == PrecisionCueMatchState::Rejected && invalid.discs.empty());
}

int main() {
    header_catalog_provenance_regressions();
    calendar_date_studio_preview_gates();
    sourced_partial_date_single_disc_review();
    selected_two_discs();
    fail_closed();
    duration_review();
    disc_mapping_regressions();
    explicitly_reviewed_disc_mapping();
    partial_disc_mapping_validation();
    impossible_partial_completion_regression();
    disc_choice_inspection_regressions();
    mapping_only_undo_regressions();
    explicit_disc_swap_regressions();
    eight_disc_end_to_end_read_only_preview();
    return 0;
}
