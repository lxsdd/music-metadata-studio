#pragma once
// Explicit offline text interchange, NOT a provider client or an audio clock.
// The caller must separately record the user's deliberate review gesture.
#include "djmeta/precision_cue_optional_provider_review.h"
#include <charconv>
#include <stdexcept>
#include <string_view>

namespace djmeta {
inline constexpr std::size_t kPrecisionCueOptionalTextLimit=1024u*1024u;

inline bool same_precision_cue_optional_sources(
    const std::vector<PrecisionCueOptionalSource>& a,
    const std::vector<PrecisionCueOptionalSource>& b) noexcept {
    if(a.size()!=b.size()) return false;
    for(std::size_t i=0;i<a.size();++i)
        if(a[i].format!=b[i].format || a[i].offline_user_reviewed!=b[i].offline_user_reviewed ||
           !same_precision_cue_release_review(a[i].release,b[i].release)) return false;
    return true;
}

// Format (TAB-separated, LF or CRLF; exactly one complete release):
// @precision-cue-offline-v1<TAB>spotify-web-ms|amazon-web-s|amazon-device-ms
// album<TAB>release ID<TAB>title<TAB>performer<TAB>genre or empty<TAB>date or empty
// track<TAB>disc<TAB>track<TAB>duration in declared units<TAB>title<TAB>performer
// No implicit duration units, copied Apple fallback values, URLs to fetch,
// unrecognized fields, duplicated positions or partial album admission.
inline PrecisionCueOptionalSource parse_precision_cue_optional_source_text(std::string_view input) {
    constexpr auto fail="Invalid offline reference format or release data";
    if(input.empty() || input.size()>kPrecisionCueOptionalTextLimit)
        throw std::invalid_argument(fail);
    auto next_line=[&]() {
        auto n=input.find('\n');
        auto row=input.substr(0,n);
        if(n==std::string_view::npos) input={}; else input.remove_prefix(n+1);
        if(!row.empty() && row.back()=='\r' && n!=std::string_view::npos) row.remove_suffix(1);
        if(row.empty() || row.find('\r')!=std::string_view::npos)
            throw std::invalid_argument(fail);
        return row;
    };
    auto fields=[](std::string_view line) {
        std::vector<std::string_view> out;
        for(;;) {
            const auto tab=line.find('\t');
            out.push_back(line.substr(0,tab));
            if(tab==std::string_view::npos) return out;
            if(out.size()>=6) throw std::invalid_argument("Invalid offline reference field count");
            line.remove_prefix(tab+1);
        }
    };
    auto number=[&](std::string_view value,std::uint64_t maximum) {
        std::uint64_t parsed=0;
        if(value.empty() || value.front()<'0' || value.front()>'9')
            throw std::invalid_argument(fail);
        const auto result=std::from_chars(value.data(),value.data()+value.size(),parsed);
        if(result.ec!=std::errc{} || result.ptr!=value.data()+value.size() ||
           parsed==0 || parsed>maximum) throw std::invalid_argument(fail);
        return parsed;
    };
    auto header=fields(next_line());
    if(header.size()!=2 || header[0]!="@precision-cue-offline-v1")
        throw std::invalid_argument(fail);
    PrecisionCueOptionalSource out;
    std::uint64_t multiplier=1;
    if(header[1]=="spotify-web-ms") {
        out.release.provider="spotify";
        out.format=PrecisionCueOptionalFormat::SpotifyWebMilliseconds;
    } else if(header[1]=="amazon-web-s") {
        out.release.provider="amazon_music";
        out.format=PrecisionCueOptionalFormat::AmazonWebSeconds;
        multiplier=1000;
    } else if(header[1]=="amazon-device-ms") {
        out.release.provider="amazon_music";
        out.format=PrecisionCueOptionalFormat::AmazonDeviceApproximateMilliseconds;
    } else throw std::invalid_argument(fail);
    auto album=fields(next_line());
    if(album.size()!=6 || album[0]!="album") throw std::invalid_argument(fail);
    out.release.provider_release_id=album[1];
    out.release.album_title=album[2];
    out.release.album_performer=album[3];
    out.release.genre=album[4];
    out.release.release_date=album[5];
    while(!input.empty()) {
        auto row=fields(next_line());
        if(row.size()!=6 || row[0]!="track" || out.release.tracks.size()>=8u*99u)
            throw std::invalid_argument(fail);
        out.release.tracks.push_back({
            static_cast<unsigned>(number(row[1],8)),static_cast<unsigned>(number(row[2],99)),
            std::string(row[4]),std::string(row[5]),
            static_cast<std::int64_t>(number(row[3],86400000u/multiplier)*multiplier)});
    }
    if(!precision_cue_consensus_detail::valid_release_structure(out.release))
        throw std::invalid_argument(fail);
    // Parsing alone never attests an explicit user review.
    return out;
}
} // namespace djmeta
