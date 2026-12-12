#include "djmeta/precision_cue_apple.h"
#include "djmeta/precision_cue_assemble.h"
#include "djmeta/precision_cue_apple_link.h"
#include "djmeta/precision_cue_apple_selection.h"
#include "djmeta/precision_cue_apple_preview.h"
#include "djmeta/precision_cue_request_revision.h"

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
const std::string valid = R"JSON({"resultCount":5,"results":[
 {"wrapperType":"collection","collectionId":12345,"collectionName":"Synthetic Mix","artistName":"Various Artists","trackCount":4},
 {"wrapperType":"track","kind":"song","collectionId":12345,"collectionName":"Synthetic Mix","collectionArtistName":"Various Artists","trackName":"First (Mixed)","artistName":"Artist One","discNumber":1,"discCount":2,"trackNumber":1,"trackCount":2,"trackTimeMillis":164307},
 {"wrapperType":"track","kind":"song","collectionId":12345,"collectionName":"Synthetic Mix","collectionArtistName":"Various Artists","trackName":"Second (Mixed)","artistName":"Artist Two","discNumber":1,"discCount":2,"trackNumber":2,"trackCount":2,"trackTimeMillis":280867},
 {"wrapperType":"track","kind":"song","collectionId":12345,"collectionName":"Synthetic Mix","collectionArtistName":"Various Artists","trackName":"Teil \u00dcber","artistName":"\u6771\u4eac","discNumber":2,"discCount":2,"trackNumber":1,"trackCount":2,"trackTimeMillis":200001},
 {"wrapperType":"track","kind":"song","collectionId":12345,"collectionName":"Synthetic Mix","collectionArtistName":"Various Artists","trackName":"Last","artistName":"Artist Four","discNumber":2,"discCount":2,"trackNumber":2,"trackCount":2,"trackTimeMillis":200002}
]})JSON";

template<class Func> void rejects(Func func) {
    bool caught = false;
    try { func(); } catch (const std::invalid_argument&) { caught = true; }
    assert(caught);
}

std::string replace_once(std::string input, const std::string& from, const std::string& to) {
    const auto at = input.find(from);
    assert(at != std::string::npos);
    input.replace(at, from.size(), to);
    return input;
}

void request_revision_fixtures() {
    djmeta::PrecisionCueRequestRevision guard;
    assert(!guard.request_is_current()); // No request was started.
    guard.begin_request();
    assert(guard.request_is_current());  // Unchanged Apple URL and selection.
    guard.input_changed();               // User selects another album.
    assert(!guard.request_is_current());
    guard.input_changed();               // User selects the original again.
    assert(!guard.request_is_current()); // Same final text is still stale.
    guard.begin_request();
    assert(guard.request_is_current());  // Explicit retry uses fresh revision.
    guard.input_changed();               // URL edited during lookup.
    assert(!guard.request_is_current());
}

void lookup_positive() {
    auto release = djmeta::parse_apple_precision_cue_lookup(valid, "00012345");
    assert(release.provider == "apple");
    assert(release.provider_release_id == "12345");
    assert(release.album_performer == "Various Artists");
    assert(release.tracks.size() == 4);
    assert(release.tracks[1].duration_ms == 280867);
    assert(release.tracks[2].disc_number == 2 && release.tracks[2].track_number == 1);
    assert(release.tracks[2].title == "Teil Über");
    assert(release.tracks[2].performer == "東京");
    assert(djmeta::apple_precision_cue_lookup_url("00012345") ==
           "https://itunes.apple.com/lookup?id=12345&entity=song&limit=200");
    assert(djmeta::apple_precision_cue_lookup_url("12345", "de") ==
           "https://itunes.apple.com/lookup?id=12345&entity=song&limit=200&country=DE");
    assert(djmeta::apple_precision_cue_album_search_url("Björk & Friends", "DE") ==
           "https://itunes.apple.com/search?media=music&entity=album&limit=25&country=DE&term=Bj%C3%B6rk%20%26%20Friends");

    auto reference = release;
    reference.provider = "deezer";
    reference.provider_release_id = "synthetic-deezer-id";
    djmeta::PrecisionCuePreviewRequest request;
    request.reference = reference;
    request.candidates = {release};
    request.physical_discs = {{"Disc 1.mp3", 445174}, {"Disc 2.mp3", 400003}};
    const auto result = djmeta::make_precision_cue_release_preview(request);
    assert(result.state == djmeta::PrecisionCueMatchState::Review);
    assert(!result.preview_qualified);
    assert(result.discs.size() == 2);
    assert(result.discs[1].boundaries[0].cue_frame == 0);
    assert(result.discs[1].external_cue_utf8.find("Teil Über") != std::string::npos);
    djmeta::ApplePrecisionCuePreviewInput integrated;
    integrated.album_url = "https://music.apple.com/de/album/synthetic-mix/12345";
    integrated.lookup_response_json = valid;
    integrated.reference_release = reference;
    integrated.local_discs = request.physical_discs;
    const auto combined = djmeta::preview_apple_precision_cue_album(integrated);
    assert(combined.state == djmeta::PrecisionCueMatchState::Review);
    assert(!combined.preview_qualified && combined.discs.size() == 2);
    assert(combined.discs[0].boundaries[0].cue_frame == 0);
    assert(combined.discs[1].boundaries[0].cue_frame == 0);

    integrated.album_url = "https://music.apple.com/de/album/synthetic-mix/54321";
    const auto wrong_id = djmeta::preview_apple_precision_cue_album(integrated);
    assert(wrong_id.state == djmeta::PrecisionCueMatchState::Rejected);
    assert(wrong_id.discs.empty() && !wrong_id.preview_qualified);

    integrated.album_url = "https://music.apple.com/de/album/synthetic-mix/12345";
    integrated.local_discs[0].measured_duration_ms += 3001;
    const auto wrong_local_duration = djmeta::preview_apple_precision_cue_album(integrated);
    assert(wrong_local_duration.state == djmeta::PrecisionCueMatchState::Rejected);
    assert(wrong_local_duration.discs.empty());
    integrated.local_discs[0].measured_duration_ms -= 3001;

    integrated.reference_release.tracks[0].duration_ms = 0;
    const auto uncertain = djmeta::preview_apple_precision_cue_album(integrated);
    assert(uncertain.state == djmeta::PrecisionCueMatchState::Review);
    assert(uncertain.discs.empty() && !uncertain.preview_qualified);
}


void selection_lookup_binding() {
    // An unchanged collection ID is insufficient when the search result's
    // edition metadata or track count changes before the full lookup.
    auto full = djmeta::parse_apple_precision_cue_lookup(valid, "12345");
    djmeta::ApplePrecisionCueAlbumHit hit{
        "12345", "  SYNTHETIC   Mix  ", "various artists", 4};
    assert(djmeta::apple_precision_cue_selection_matches_lookup(hit, full));
    hit.title = "Synthetic Mix (Original)";
    assert(!djmeta::apple_precision_cue_selection_matches_lookup(hit, full));
    hit.title = "Synthetic Mix";
    hit.performer = "Different Artist";
    assert(!djmeta::apple_precision_cue_selection_matches_lookup(hit, full));
    hit.performer = "Various Artists";
    hit.collection_id = "12346";
    assert(!djmeta::apple_precision_cue_selection_matches_lookup(hit, full));
    hit.collection_id = "12345";
    hit.track_count = 3;
    assert(!djmeta::apple_precision_cue_selection_matches_lookup(hit, full));
    hit.track_count = 4;
    full.provider = "deezer";
    assert(!djmeta::apple_precision_cue_selection_matches_lookup(hit, full));
    full.provider = "apple";
    full.tracks.pop_back();
    assert(!djmeta::apple_precision_cue_selection_matches_lookup(hit, full));
    full.tracks.push_back({2, 2, "Last", "Artist Four", 200002});
    hit.title = "Café 東京 (DJ Mix)";
    full.album_title = "Café 東京 (DJ Mix)";
    assert(djmeta::apple_precision_cue_selection_matches_lookup(hit, full));
    full.album_title = "Café 東京 (Original)";
    assert(!djmeta::apple_precision_cue_selection_matches_lookup(hit, full));
}

void lookup_synthetic_thirty() {
    std::string json = R"JSON({"resultCount":31,"results":[{"wrapperType":"collection","collectionId":12345,"collectionName":"Synthetic Mix","artistName":"Various Artists","trackCount":30})JSON";
    for (unsigned disc = 1; disc <= 2; ++disc) {
        const auto count = disc == 1 ? 16u : 14u;
        for (unsigned track = 1; track <= count; ++track) {
            json += ",{\"wrapperType\":\"track\",\"kind\":\"song\",\"collectionId\":12345,";
            json += "\"collectionName\":\"Synthetic Mix\",\"collectionArtistName\":\"Various Artists\",";
            json += "\"trackName\":\"Synthetic Track " + std::to_string(track) +
                    "\",\"artistName\":\"Synthetic Performer\",";
            json += "\"discNumber\":" + std::to_string(disc) +
                    ",\"discCount\":2,\"trackNumber\":" + std::to_string(track) +
                    ",\"trackCount\":" + std::to_string(count) +
                    ",\"trackTimeMillis\":" + std::to_string(120000 + track * 17) + "}";
        }
    }
    json += "]}";
    auto release = djmeta::parse_apple_precision_cue_lookup(json, "12345");
    assert(release.tracks.size() == 30);
    assert(release.tracks[15].disc_number == 1 && release.tracks[15].track_number == 16);
    assert(release.tracks[16].disc_number == 2 && release.tracks[16].track_number == 1);
    assert(release.tracks[29].disc_number == 2 && release.tracks[29].track_number == 14);
    rejects([&] {
        auto incomplete = replace_once(json, "\"resultCount\":31", "\"resultCount\":30");
        (void)djmeta::parse_apple_precision_cue_lookup(incomplete, "12345");
    });
    rejects([&] {
        auto incomplete = replace_once(json, "\"trackCount\":30", "\"trackCount\":31");
        (void)djmeta::parse_apple_precision_cue_lookup(incomplete, "12345");
    });
}


void lookup_disc_clock_bounds() {
    // Import enforces each disc's independent 24-hour clock before preview.
    auto exact = replace_once(valid, "\"trackTimeMillis\":164307",
                                    "\"trackTimeMillis\":43200000");
    exact = replace_once(exact, "\"trackTimeMillis\":280867",
                               "\"trackTimeMillis\":43200000");
    const auto boundary = djmeta::parse_apple_precision_cue_lookup(exact, "12345");
    assert(boundary.tracks.size() == 4);
    // +1 ms on disc one must be rejected even though each track is <24h.
    rejects([&] {
        (void)djmeta::parse_apple_precision_cue_lookup(
            replace_once(exact, "\"trackTimeMillis\":43200000",
                               "\"trackTimeMillis\":43200001"), "12345");
    });
    rejects([&] {
        (void)djmeta::parse_apple_precision_cue_lookup(
            replace_once(valid, "\"discNumber\":2", "\"discNumber\":9"), "12345");
    });
}


void sourced_apple_album_metadata() {
    // Collection-row metadata flows to external CUE REM fields, never tags.
    const auto enriched = replace_once(valid, "\"trackCount\":4}",
        "\"releaseDate\":\"2026-10-16T07:00:00Z\",\"primaryGenreName\":\"Electronic\",\"trackCount\":4}");
    const auto release = djmeta::parse_apple_precision_cue_lookup(enriched, "12345");
    assert(release.genre == "Electronic" && release.release_date == "2026-10-16");
    const auto unknown = djmeta::parse_apple_precision_cue_lookup(valid, "12345");
    assert(unknown.genre.empty() && unknown.release_date.empty());
    djmeta::PrecisionCueDisc disc;
    disc.album_title = release.album_title;
    disc.album_performer = release.album_performer;
    disc.audio_file_basename = "Synthetic Disc 1.mp3";
    disc.genre = release.genre;
    disc.release_date = release.release_date;
    disc.disc_number = 1;
    disc.total_discs = 2;
    for (const auto& track : release.tracks)
        if (track.disc_number == 1)
            disc.tracks.push_back({track.title, track.performer, track.duration_ms});
    const auto plan = djmeta::make_precision_cue(disc);
    assert(plan.external_cue_utf8.find("REM DATE \"2026-10-16\"") != std::string::npos);
    assert(plan.external_cue_utf8.find("REM GENRE \"Electronic\"") != std::string::npos);
    const auto leap = replace_once(enriched, "2026-10-16T07:00:00Z",
                                            "2024-02-29T07:00:00Z");
    assert(djmeta::parse_apple_precision_cue_lookup(leap, "12345").release_date ==
           "2024-02-29");
    for (const auto bad : {"2026-02-30T07:00:00Z", "2026-13-16T07:00:00Z",
                           "2026-10-16T25:00:00Z", "2026-10-16T07:00:00+02:00"}) {
        rejects([&] {
            (void)djmeta::parse_apple_precision_cue_lookup(
                replace_once(enriched, "2026-10-16T07:00:00Z", bad), "12345");
        });
    }
    rejects([&] {
        (void)djmeta::parse_apple_precision_cue_lookup(
            replace_once(enriched, "\"primaryGenreName\":\"Electronic\"",
                          "\"primaryGenreName\":null"), "12345");
    });
}

void album_search() {
    const std::string sample = R"JSON({"resultCount":2,"results":[{"wrapperType":"collection","collectionId":12345,"collectionName":"Mix (DJ Mix)","artistName":"Various Artists","trackCount":30},{"wrapperType":"collection","collectionId":67890,"collectionName":"Mix (Original)","artistName":"Various Artists","trackCount":15}]})JSON";
    const auto albums = djmeta::parse_apple_precision_cue_album_search(sample);
    assert(albums.size() == 2);
    assert(albums[0].collection_id == "12345" && albums[0].track_count == 30);
    assert(albums[1].title == "Mix (Original)");
    assert(djmeta::parse_apple_precision_cue_album_search(
        R"JSON({"resultCount":0,"results":[]})JSON").empty());
    rejects([&] {
        (void)djmeta::parse_apple_precision_cue_album_search(
            replace_once(sample, "\"resultCount\":2", "\"resultCount\":3"));
    });
    rejects([&] {
        (void)djmeta::parse_apple_precision_cue_album_search(
            replace_once(sample, "\"collectionId\":67890", "\"collectionId\":12345"));
    });
}

void provider_unicode_admission() {
    const std::string search=R"JSON({"resultCount":1,"results":[{"wrapperType":"collection","collectionId":12345,"collectionName":"Safe","artistName":"Artist","trackCount":4}]})JSON";
    for(const auto* unsafe : {R"(\u0085)",R"(\u202e)",R"(\u2066)",R"(\u200b)",
                              R"(\u00ad)",R"(\ufeff)",R"(\ufdd0)",R"(\uffff)",R"(\udbff\udfff)"}) {
        const std::string bad=std::string("Unsafe")+unsafe;
        rejects([&] {(void)djmeta::parse_apple_precision_cue_album_search(replace_once(search,"Safe",bad));});
        rejects([&] {(void)djmeta::parse_apple_precision_cue_album_search(replace_once(search,"Artist",bad));});
        rejects([&] {(void)djmeta::parse_apple_precision_cue_lookup(replace_once(valid,"Last",bad),"12345");});
        rejects([&] {(void)djmeta::parse_apple_precision_cue_lookup(replace_once(valid,"Artist Four",bad),"12345");});
        rejects([&] {(void)djmeta::parse_apple_precision_cue_lookup(replace_once(valid,
            "\"trackCount\":4","\"primaryGenreName\":\""+bad+"\",\"trackCount\":4"),"12345");});
    }
    const std::string safe="Über 東京 Café 👩‍🎤 می‌کس";
    const auto hit=djmeta::parse_apple_precision_cue_album_search(replace_once(search,"Safe",safe));
    assert(hit.size()==1 && hit[0].title==safe);
    const auto lookup=djmeta::parse_apple_precision_cue_lookup(replace_once(valid,"Last",safe),"12345");
    assert(lookup.tracks.back().title==safe); // preserve bytes and linguistic joiners
    rejects([&] {(void)djmeta::parse_apple_precision_cue_album_search(
        replace_once(search,"Safe",std::string("Unsafe")+"\xE2\x80\xAE"));});
}

void lookup_negative() {
    rejects([] { (void)djmeta::apple_precision_cue_lookup_url("123&entity=podcast"); });
    rejects([] { (void)djmeta::apple_precision_cue_lookup_url("0"); });
    rejects([] { (void)djmeta::apple_precision_cue_lookup_url("123", "D&"); });
    rejects([] { (void)djmeta::apple_precision_cue_album_search_url("bad\nline", "DE"); });
    rejects([] { (void)djmeta::apple_precision_cue_album_search_url("  ", "DE"); });
    rejects([&] { (void)djmeta::parse_apple_precision_cue_lookup(valid, "98765"); });
    for (const auto& [from, to] : std::vector<std::pair<std::string, std::string>>{
        {"\"resultCount\":5", "\"resultCount\":4"},
        {"\"trackTimeMillis\":164307", "\"trackTimeMillis\":164.307"},
        {"\"trackTimeMillis\":164307", "\"trackTimeMillis\":0"},
        {"\"trackCount\":4", "\"trackCount\":5"},
        {"\"discCount\":2", "\"discCount\":3"},
        {"\"discNumber\":2", "\"discNumber\":3"},
        {"\"trackNumber\":2", "\"trackNumber\":1"},
        {"\"kind\":\"song\"", "\"kind\":\"music-video\""},
        {"\"trackName\":\"Last\"", "\"trackName\":\"Bad\\uD800\""},
        {"\"trackName\":\"Last\"", "\"trackName\":\"Last\",\"trackName\":\"Other\""},
        {"\"trackName\":\"Last\"", "\"trackName\":\"Bad\\nNewline\""},
        {"\"collectionId\":12345", "\"collectionId\":99999"},
        {"\"wrapperType\":\"collection\"", "\"wrapperType\":\"track\""},
    }) {
        const auto malformed = replace_once(valid, from, to);
        rejects([&] { (void)djmeta::parse_apple_precision_cue_lookup(malformed, "12345"); });
    }
    rejects([] { (void)djmeta::parse_apple_precision_cue_lookup("{}", "12345"); });
    rejects([] { (void)djmeta::parse_apple_precision_cue_lookup("{\"resultCount\":1,\"results\":[]}", "12345"); });
    rejects([&] {
        const auto duplicate = replace_once(valid, "\"trackName\":\"Last\"", "\"trackName\":\"Last\",\"trackName\":\"Other\"");
        (void)djmeta::parse_apple_precision_cue_lookup(duplicate, "12345");
    });
}
} // namespace

int main() {
    request_revision_fixtures();
    lookup_positive();
    selection_lookup_binding();
    lookup_synthetic_thirty();
    lookup_disc_clock_bounds();
    sourced_apple_album_metadata();
    album_search();
    lookup_negative();
    provider_unicode_admission();
}
