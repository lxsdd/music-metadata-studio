#include "djmeta/precision_cue_optional_provider_import.h"
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <string>

using namespace djmeta;
static PrecisionCueRelease release(const char* provider) {
    PrecisionCueRelease r;
    r.provider = provider;
    r.provider_release_id = provider;
    r.album_title = "Synthetic Continuous Mix (DJ Mix)";
    r.album_performer = "Various Artists";
    r.tracks = {
        {1, 1, "Track One (Mixed)", "Artist One", 61234},
        {1, 2, "Track Two (Mixed)", "Artist Two", 123456},
        {2, 1, "Track Three (Mixed)", "Artist Three", 80000}
    };
    return r;
}
int main() {
    const auto apple = release("apple");
    const std::string spotify_text=
        "@precision-cue-offline-v1\tspotify-web-ms\r\n"
        "album\tspotify-id\tSynthetic Continuous Mix (DJ Mix)\tVarious Artists\t\t\r\n"
        "track\t1\t1\t61234\tTrack One (Mixed)\tArtist One\r\n"
        "track\t1\t2\t123456\tTrack Two (Mixed)\tArtist Two\r\n"
        "track\t2\t1\t80000\tTrack Three (Mixed)\tArtist Three\r\n";
    auto parsed=parse_precision_cue_optional_source_text(spotify_text);
    assert(parsed.release.provider=="spotify" && parsed.release.provider_release_id=="spotify-id" &&
           parsed.release.tracks.size()==3 && parsed.release.tracks[0].duration_ms==61234 &&
           !parsed.offline_user_reviewed);
    assert(audit_precision_cue_optional_source(apple,parsed).state==PrecisionCueOptionalState::Blocked);
    parsed.offline_user_reviewed=true;
    assert(audit_precision_cue_optional_source(apple,parsed).state==PrecisionCueOptionalState::ReviewOnly);
    auto amazon=parse_precision_cue_optional_source_text(
        "@precision-cue-offline-v1\tamazon-web-s\n"
        "album\tamazon-id\tSynthetic Continuous Mix (DJ Mix)\tVarious Artists\t\t\n"
        "track\t1\t1\t61\tTrack One (Mixed)\tArtist One\n"
        "track\t1\t2\t123\tTrack Two (Mixed)\tArtist Two\n"
        "track\t2\t1\t80\tTrack Three (Mixed)\tArtist Three");
    assert(amazon.release.provider=="amazon_music" && amazon.release.tracks[0].duration_ms==61000 &&
           amazon.format==PrecisionCueOptionalFormat::AmazonWebSeconds);
    amazon.offline_user_reviewed=true;
    assert(audit_precision_cue_optional_source(apple,amazon).comparison_resolution_ms==1000);
    auto mutated=parsed; mutated.release.tracks[0].duration_ms++;
    assert(same_precision_cue_optional_sources({parsed},{parsed}));
    assert(!same_precision_cue_optional_sources({parsed},{mutated}));
    assert(precision_cue_optional_editions_compatible(nullptr,{parsed,amazon}));
    auto different_date=parsed; different_date.release.release_date="2026-10";
    auto other_month=amazon; other_month.release.release_date="2026-11";
    assert(audit_precision_cue_optional_source(apple,different_date).state==PrecisionCueOptionalState::ReviewOnly);
    assert(audit_precision_cue_optional_source(apple,other_month).state==PrecisionCueOptionalState::ReviewOnly);
    assert(!precision_cue_optional_editions_compatible(nullptr,{different_date,other_month}));
    auto known_reference=apple; known_reference.release_date="2026-11-02";
    assert(!precision_cue_optional_editions_compatible(&known_reference,{different_date}));
    assert(precision_cue_optional_editions_compatible(&known_reference,{other_month}));
    const auto reject=[](std::string value) {
        bool blocked=false;
        try {(void)parse_precision_cue_optional_source_text(value);}
        catch(const std::invalid_argument&) {blocked=true;}
        assert(blocked);
    };
    const auto changed=[&](std::string_view before,std::string_view after) {
        auto value=spotify_text;
        const auto pos=value.find(before);
        assert(pos!=std::string::npos);
        value.replace(pos,before.size(),after);
        return value;
    };
    reject(""); reject("https://example.invalid/album");
    reject(changed("spotify-web-ms","spotify-web-s"));
    reject(changed("61234","61234.0"));
    reject(changed("61234","+61234"));
    reject(changed("61234","0"));
    reject(changed("61234","18446744073709551616"));
    reject(changed("track\t1\t2\t","track\t1\t1\t"));
    reject(changed("track\t2\t1\t","track\t3\t1\t"));
    reject(changed("Artist One","Artist\tOne"));
    reject(changed("Track One (Mixed)","Track\rOne"));
    reject(changed("Track One (Mixed)",std::string("Bad\0title",9)));
    reject(changed("Track One (Mixed)",std::string("\xc0\xaf",2)));
    reject(spotify_text+"\r\n");
    reject(std::string(kPrecisionCueOptionalTextLimit+1,'x'));
    auto partial=parse_precision_cue_optional_source_text(
        "@precision-cue-offline-v1\tspotify-web-ms\n"
        "album\tspotify-id\tSynthetic Continuous Mix (DJ Mix)\tVarious Artists\t\t\n"
        "track\t1\t1\t61234\tTrack One (Mixed)\tArtist One");
    partial.offline_user_reviewed=true;
    assert(audit_precision_cue_optional_source(apple,partial).state==PrecisionCueOptionalState::Blocked);
    auto wrong_edition=parse_precision_cue_optional_source_text(changed("Track One (Mixed)","Track One (Original Mix)"));
    wrong_edition.offline_user_reviewed=true;
    assert(audit_precision_cue_optional_source(apple,wrong_edition).state==PrecisionCueOptionalState::Blocked);
    PrecisionCueOptionalSource s{
        release("spotify"), PrecisionCueOptionalFormat::SpotifyWebMilliseconds, true};
    auto r = audit_precision_cue_optional_source(apple, s);
    assert(r.state == PrecisionCueOptionalState::ReviewOnly);
    assert(r.comparison.state == PrecisionCueConsensusState::Agreed);
    assert(r.field_unit_ms == 1 && r.comparison_resolution_ms == 1);
    assert(r.comparison.differences.size() == 3);
    assert(r.comparison.differences[2].signed_start_cumulative_delta_ms == 0);
    assert(r.comparison.differences[0].signed_start_frame_delta == 0);
    assert(r.comparison.differences[2].signed_start_frame_delta == 0);
    // Independent end-of-disc tail vs actual INDEX 01 marker evidence.
    s.release.tracks[1].duration_ms += 14;
    r = audit_precision_cue_optional_source(apple, s);
    assert(r.state == PrecisionCueOptionalState::ReviewOnly);
    assert(r.comparison.state == PrecisionCueConsensusState::Review);
    assert(r.comparison.diagnostics[0] == "DISC_TAIL_DURATION_DISAGREEMENT_REVIEW");
    assert(r.comparison.differences[1].signed_start_frame_delta == 0);
    assert(r.comparison.differences[2].signed_start_frame_delta == 0);
    s.release.tracks[1].duration_ms -= 14;
    s.release.tracks[1].duration_ms += 1;
    r = audit_precision_cue_optional_source(apple, s);
    assert(r.comparison.state == PrecisionCueConsensusState::Review);
    assert(r.comparison.diagnostics[0] == "DISC_TAIL_DURATION_DISAGREEMENT_REVIEW");
    assert(r.comparison.differences[1].signed_end_frame_delta == 0);
    s.release.tracks[1].duration_ms -= 1;
    // Make the compensated pair non-terminal. Otherwise the final-track
    // mismatch correctly takes precedence as DISC_TAIL review.
    auto three_track_apple = apple;
    auto three_track_spotify = s;
    three_track_apple.tracks.insert(three_track_apple.tracks.begin() + 2,
        {1, 3, "Extra Track (Mixed)", "Artist Three", 90000});
    three_track_spotify.release.tracks.insert(
        three_track_spotify.release.tracks.begin() + 2,
        {1, 3, "Extra Track (Mixed)", "Artist Three", 90000});
    three_track_spotify.release.tracks[0].duration_ms += 1;
    three_track_spotify.release.tracks[1].duration_ms -= 1;
    r = audit_precision_cue_optional_source(three_track_apple, three_track_spotify);
    assert(r.comparison.state == PrecisionCueConsensusState::Review);
    assert(r.comparison.diagnostics[0] ==
           "SUBFRAME_TRACK_DURATION_DISAGREEMENT_REVIEW");
    assert(r.comparison.differences[1].signed_start_frame_delta == 0);
    s.release.tracks[0].duration_ms += 14;
    r = audit_precision_cue_optional_source(apple, s);
    assert(r.comparison.state == PrecisionCueConsensusState::Review);
    assert(r.comparison.differences[1].signed_start_cumulative_delta_ms == 14);
    assert(r.comparison.differences[1].signed_start_frame_delta == 1);
    assert(r.comparison.differences[2].signed_start_frame_delta == 0);
    s.offline_user_reviewed = false;
    assert(audit_precision_cue_optional_source(apple, s).state ==
        PrecisionCueOptionalState::Blocked);
    s.offline_user_reviewed = true;
    s.release.tracks[0].title = "Track One (Original Mix)";
    assert(audit_precision_cue_optional_source(apple, s).state ==
        PrecisionCueOptionalState::Blocked);
    s.release = release("amazon_music");
    s.format = PrecisionCueOptionalFormat::AmazonWebSeconds;
    for (auto& t : s.release.tracks)
        t.duration_ms = (t.duration_ms / 1000) * 1000;
    r = audit_precision_cue_optional_source(apple, s);
    assert(r.state == PrecisionCueOptionalState::ReviewOnly);
    assert(r.comparison.state == PrecisionCueConsensusState::SingleHighResolutionSource);
    assert(r.field_unit_ms == 1000 && r.comparison_resolution_ms == 1000);
    s.release.tracks[0].duration_ms += 1;
    r = audit_precision_cue_optional_source(apple, s);
    assert(std::string(r.diagnostic) == "AMAZON_WEB_DURATION_MUST_BE_WHOLE_SECONDS");
    s.format = PrecisionCueOptionalFormat::AmazonDeviceApproximateMilliseconds;
    s.release = release("amazon_music");
    r = audit_precision_cue_optional_source(apple, s);
    assert(r.state == PrecisionCueOptionalState::ReviewOnly);
    assert(r.field_unit_ms == 1 && r.comparison_resolution_ms == 1000);
    assert(r.comparison.state == PrecisionCueConsensusState::SingleHighResolutionSource);
    // Device-millisecond display is conservatively 1000-ms evidence;
    // it must not trigger the high-resolution subframe review rule.
    s.release.tracks[1].duration_ms += 1;
    r = audit_precision_cue_optional_source(apple, s);
    assert(r.comparison.state == PrecisionCueConsensusState::SingleHighResolutionSource);
    s.release.tracks[1].duration_ms -= 1;
    s.release.tracks[1].duration_ms += 5000;
    r = audit_precision_cue_optional_source(apple, s);
    assert(r.comparison.state == PrecisionCueConsensusState::Review);
    s.release.provider = "youtube_music";
    assert(audit_precision_cue_optional_source(apple, s).state ==
        PrecisionCueOptionalState::Blocked);
    s.release = release("amazon_music");
    s.release.release_date = "2026-10-26";
    auto apple_edition = apple;
    apple_edition.release_date = "2026-10-27";
    assert(audit_precision_cue_optional_source(apple_edition, s).state ==
        PrecisionCueOptionalState::Blocked);
    assert(audit_precision_cue_optional_source(release("deezer"), s).state ==
        PrecisionCueOptionalState::Blocked);
    // Full 2-disc synthetic album, no audio, credentials or network.
    auto thirty_apple = release("apple");
    auto thirty_spotify = release("spotify");
    thirty_apple.tracks.clear();
    thirty_spotify.tracks.clear();
    for (unsigned disc = 1; disc <= 2; ++disc) {
        for (unsigned i = 1; i <= 15; ++i) {
            const auto t = PrecisionCueReleaseTrack{
                disc, i, "Synthetic Mix (Mixed)", "Artist", 180000};
            thirty_apple.tracks.push_back(t);
            thirty_spotify.tracks.push_back(t);
        }
    }
    s.release = thirty_spotify;
    s.format = PrecisionCueOptionalFormat::SpotifyWebMilliseconds;
    r = audit_precision_cue_optional_source(thirty_apple, s);
    assert(r.comparison.differences.size() == 30);
    assert(r.comparison.state == PrecisionCueConsensusState::Agreed);
    s.release.tracks[0].duration_ms += 14;
    s.release.tracks[16].duration_ms -= 14;
    r = audit_precision_cue_optional_source(thirty_apple, s);
    assert(r.comparison.state == PrecisionCueConsensusState::Review);
    assert(r.comparison.differences[15].signed_start_cumulative_delta_ms == 0);
    assert(r.comparison.differences[16].signed_start_cumulative_delta_ms == 0);
    assert(r.comparison.differences[0].signed_start_frame_delta == 0);
    assert(r.comparison.differences[1].signed_start_frame_delta == 1);
    assert(r.comparison.differences[15].signed_start_frame_delta == 0);
    assert(r.comparison.differences[16].signed_start_frame_delta == 0);
    assert(r.comparison.differences[17].signed_start_frame_delta == -1);
    assert(r.comparison.differences[18].signed_start_frame_delta == -1);
    s.release.tracks[22].title = "Not this edition";
    assert(audit_precision_cue_optional_source(thirty_apple, s).state ==
        PrecisionCueOptionalState::Blocked);
    return 0;
}
