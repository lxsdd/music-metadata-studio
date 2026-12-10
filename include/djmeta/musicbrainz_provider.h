#pragma once

// Official MusicBrainz WS/2 read-only provider contract, pure C++20.
// No network, SDK, tokens, filesystem, credentials, or writes in this layer.
// A host may execute ONLY the fixed HTTPS paths produced here after a click.
#include "djmeta/online_fields.h"

#include <algorithm>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <map>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace djmeta::online::musicbrainz {

enum class SearchKind { Recording, Release };

// Physical-source release browsing is always a visibly typed user intent.
// Never reinterpret ordinary TITLE search, a recording URL, or CUE search.
inline std::optional<std::string> explicit_physical_album_term(
    std::string_view entered) {
    constexpr std::string_view prefix="album:";
    if (entered.size()<prefix.size()) return std::nullopt;
    for (std::size_t i=0;i<prefix.size();++i) {
        char c=entered[i];
        if (c>='A'&&c<='Z') c=static_cast<char>(c-'A'+'a');
        if (c!=prefix[i]) return std::nullopt;
    }
    entered.remove_prefix(prefix.size());
    while(!entered.empty() && (entered.front()==' '||entered.front()=='\t'))
        entered.remove_prefix(1);
    while(!entered.empty() && (entered.back()==' '||entered.back()=='\t'))
        entered.remove_suffix(1);
    if (entered.empty())
        throw std::invalid_argument("album: requires an explicit release title");
    return std::string(entered);
}

// Keep official search and exact-release HTTP boundaries in one source of
// truth. The native allowlist must not reject an URL built by this provider.
inline constexpr std::size_t max_search_candidates=25;
inline constexpr std::string_view search_request_suffix="&fmt=json&limit=25";
inline constexpr std::string_view release_lookup_request_suffix=
    "?inc=recordings%2Bartist-credits%2Bisrcs%2Blabels&fmt=json";
struct SearchCandidate {
    SearchKind kind = SearchKind::Recording;
    std::string mbid;
    std::string title;
    std::string artist;
    std::string release_date;
    // Optional recording-only API evidence; never a tag write or automatic
    // choice between multiple legitimate ISRC identities.
    std::vector<std::string> recording_isrcs;
    std::int64_t duration_ms = -1;
    int search_score = 0; // MusicBrainz search rank, NOT match confidence.
    // Set only by a published native discovery stage, never by HTTP parsing.
    std::string discovery_strategy;
    bool repeated_identity_conflict = false;
};
struct SearchResult {
    SearchKind kind = SearchKind::Recording;
    std::vector<SearchCandidate> candidates;
    // Official page metadata, only from a parsed SEARCH response.
    // Missing/malformed count or offset disables next-page navigation.
    std::int64_t total_count=-1,offset=-1;
    std::size_t page_items=0;
};
inline constexpr std::size_t max_search_page=4;
inline bool musicbrainz_has_next_page(
    const SearchResult& page,std::size_t current_page) noexcept {
    return current_page>=1 && current_page<max_search_page &&
        page.offset==static_cast<std::int64_t>(
            (current_page-1)*max_search_candidates) &&
        page.page_items==max_search_candidates &&
        page.total_count>page.offset+
            static_cast<std::int64_t>(page.page_items);
}
struct Json {
    enum class Type { Null, Bool, Number, String, Object, Array };
    Type type = Type::Null;
    std::string text;
    std::map<std::string, Json> object;
    std::vector<Json> array;
    const Json* get(std::string_view key) const {
        if (type != Type::Object) return nullptr;
        auto it = object.find(std::string(key));
        return it == object.end() ? nullptr : &it->second;
    }
    std::string str() const { return type == Type::String ? text : std::string{}; }
};
class JsonParser {
public:
    explicit JsonParser(std::string_view source) : source_(source) {
        if (source.size() > 2u * 1024u * 1024u)
            throw std::invalid_argument("MusicBrainz response exceeds 2 MiB");
    }
    Json parse() {
        auto root = value(0);
        ws();
        if (pos_ != source_.size()) fail("trailing JSON");
        return root;
    }
private:
    std::string_view source_;
    std::size_t pos_ = 0;
    std::size_t nodes_ = 0;
    [[noreturn]] void fail(const char* message) const {
        throw std::invalid_argument(
            std::string("Invalid MusicBrainz JSON: ") + message);
    }
    void ws() {
        while (pos_ < source_.size() && (source_[pos_] == ' ' ||
               source_[pos_] == '\n' || source_[pos_] == '\r' ||
               source_[pos_] == '\t')) ++pos_;
    }
    bool take(char expected) {
        ws();
        if (pos_ < source_.size() && source_[pos_] == expected) {
            ++pos_;
            return true;
        }
        return false;
    }
    void need(char expected) { if (!take(expected)) fail("unexpected JSON token"); }
    static void append_unicode(std::string& out, std::uint32_t code) {
        if (code <= 0x7f) out.push_back(static_cast<char>(code));
        else if (code <= 0x7ff) {
            out.push_back(static_cast<char>(0xc0 | (code >> 6)));
            out.push_back(static_cast<char>(0x80 | (code & 63)));
        } else if (code <= 0xffff) {
            out.push_back(static_cast<char>(0xe0 | (code >> 12)));
            out.push_back(static_cast<char>(0x80 | ((code >> 6) & 63)));
            out.push_back(static_cast<char>(0x80 | (code & 63)));
        } else {
            out.push_back(static_cast<char>(0xf0 | (code >> 18)));
            out.push_back(static_cast<char>(0x80 | ((code >> 12) & 63)));
            out.push_back(static_cast<char>(0x80 | ((code >> 6) & 63)));
            out.push_back(static_cast<char>(0x80 | (code & 63)));
        }
    }
    std::uint32_t hex4() {
        if (pos_ + 4 > source_.size()) fail("short unicode escape");
        std::uint32_t n = 0;
        for (int i=0;i<4;++i) {
            const char c=source_[pos_++];
            n <<= 4;
            if (c >= '0' && c <= '9') n |= static_cast<unsigned>(c-'0');
            else if(c >= 'a' && c <= 'f') n |= static_cast<unsigned>(c-'a'+10);
            else if(c >= 'A' && c <= 'F') n |= static_cast<unsigned>(c-'A'+10);
            else fail("invalid unicode hex");
        }
        return n;
    }
    std::string string() {
        need('"');
        std::string result;
        while (pos_ < source_.size()) {
            unsigned char c=static_cast<unsigned char>(source_[pos_++]);
            if (c == '"') {
                if (!valid_utf8_metadata_text(result))
                    fail("invalid UTF-8");
                return result;
            }
            if (c < 0x20) fail("raw control char in string");
            if (c != '\\') { result.push_back(static_cast<char>(c)); continue; }
            if (pos_ == source_.size()) fail("short string escape");
            const char esc=source_[pos_++];
            switch(esc) {
            case '"': case '\\': case '/': result.push_back(esc); break;
            case 'b': result.push_back('\b'); break;
            case 'f': result.push_back('\f'); break;
            case 'n': result.push_back('\n'); break;
            case 'r': result.push_back('\r'); break;
            case 't': result.push_back('\t'); break;
            case 'u': {
                std::uint32_t code=hex4();
                if (code >= 0xd800 && code <= 0xdbff) {
                    if (pos_ + 2 > source_.size() ||
                        source_[pos_++] != '\\' || source_[pos_++] != 'u')
                        fail("unpaired surrogate");
                    const auto low=hex4();
                    if (low < 0xdc00 || low > 0xdfff) fail("bad surrogate pair");
                    code=0x10000 + ((code-0xd800) << 10) + (low-0xdc00);
                } else if (code >= 0xdc00 && code <= 0xdfff) {
                    fail("unpaired low surrogate");
                }
                append_unicode(result, code);
                break;
            }
            default: fail("bad string escape");
            }
        }
        fail("unterminated string");
    }
    Json value(std::size_t depth) {
        if (depth > 32 || ++nodes_ > 40000) fail("JSON nesting/node limit");
        ws();
        if (pos_ >= source_.size()) fail("missing value");
        Json out;
        const char c=source_[pos_];
        if (c == '"') { out.type=Json::Type::String; out.text=string(); }
        else if (c == '{') {
            out.type=Json::Type::Object;
            ++pos_;
            if (!take('}')) while (true) {
                const auto name=string();
                need(':');
                auto entry=value(depth+1);
                if (!out.object.emplace(name,std::move(entry)).second)
                    fail("duplicate object key");
                if (take('}')) break;
                need(',');
            }
        } else if (c == '[') {
            out.type=Json::Type::Array;
            ++pos_;
            if (!take(']')) while (true) {
                out.array.push_back(value(depth+1));
                if (take(']')) break;
                need(',');
            }
        } else if (c == '-' || (c >= '0' && c <= '9')) {
            out.type=Json::Type::Number;
            const auto start=pos_;
            if (source_[pos_] == '-') ++pos_;
            if (pos_ >= source_.size()) fail("invalid number");
            if (source_[pos_] == '0') ++pos_;
            else {
                if (source_[pos_] < '1' || source_[pos_] > '9')
                    fail("invalid number");
                while (pos_ < source_.size() && source_[pos_] >= '0' &&
                       source_[pos_] <= '9') ++pos_;
            }
            if (pos_ < source_.size() && source_[pos_] == '.') {
                ++pos_;
                const auto start_digits=pos_;
                while (pos_ < source_.size() && source_[pos_] >= '0' &&
                       source_[pos_] <= '9') ++pos_;
                if (pos_ == start_digits) fail("invalid decimal");
            }
            if (pos_ < source_.size() &&
                (source_[pos_] == 'E' || source_[pos_] == 'e')) {
                ++pos_;
                if (pos_ < source_.size() &&
                    (source_[pos_] == '-' || source_[pos_] == '+')) ++pos_;
                const auto start_digits=pos_;
                while (pos_ < source_.size() && source_[pos_] >= '0' &&
                       source_[pos_] <= '9') ++pos_;
                if (pos_ == start_digits) fail("invalid exponent");
            }
            out.text=std::string(source_.substr(start,pos_-start));
        } else {
            const auto remaining=source_.substr(pos_);
            if (remaining.starts_with("true")) {
                out.type=Json::Type::Bool; out.text="true"; pos_+=4;
            } else if (remaining.starts_with("false")) {
                out.type=Json::Type::Bool; out.text="false"; pos_+=5;
            } else if (remaining.starts_with("null")) {
                pos_+=4;
            } else fail("unknown token");
        }
        return out;
    }
};

inline std::int64_t number_or(const Json* value, std::int64_t fallback = -1) {
    if (!value || value->type != Json::Type::Number) return fallback;
    std::int64_t num=0;
    const auto p=std::from_chars(value->text.data(),
        value->text.data()+value->text.size(),num);
    return p.ec == std::errc{} &&
        p.ptr == value->text.data()+value->text.size() ? num : fallback;
}
inline std::string str(const Json& obj, std::string_view field) {
    const auto* item=obj.get(field);
    return item ? item->str() : std::string{};
}
inline bool valid_mbid(std::string_view id) {
    if (id.size() != 36) return false;
    for (std::size_t i=0;i<36;++i) {
        const char c=id[i];
        if (i==8||i==13||i==18||i==23) {
            if (c!='-') return false;
        } else if (!((c>='0'&&c<='9') || (c>='a'&&c<='f') ||
                     (c>='A'&&c<='F'))) return false;
    }
    return true;
}
// Retain one visible recording/release per exact MBID across successful
// user-triggered search stages of the SAME selected source and query.
// First-seen rank/evidence/order win; contradictory repeated snippets are
// marked for manual review rather than silently replacing earlier evidence.
struct SearchStageMerge {
    SearchResult result;
    std::size_t added=0;
    std::size_t repeated=0;
    std::size_t conflicting=0;
};
inline bool search_identity_conflicts(const SearchCandidate& prior,const SearchCandidate& incoming) {
    return 
                (!prior.title.empty() && !incoming.title.empty() &&
                    prior.title!=incoming.title) ||
                (!prior.artist.empty() && !incoming.artist.empty() &&
                    prior.artist!=incoming.artist) ||
                (!prior.release_date.empty() && !incoming.release_date.empty() &&
                    prior.release_date!=incoming.release_date) ||
                (!prior.recording_isrcs.empty() && !incoming.recording_isrcs.empty() &&
                    prior.recording_isrcs!=incoming.recording_isrcs) ||
                (prior.duration_ms>=0 && incoming.duration_ms>=0 &&
                    prior.duration_ms!=incoming.duration_ms);
}
inline SearchStageMerge merge_search_stage_results(
    const SearchResult& previous, const SearchResult& fresh,
    std::string_view stage_label, bool append_same_plan) {
    if(stage_label.empty() || stage_label.size()>128 ||
       std::any_of(stage_label.begin(),stage_label.end(),
           [](unsigned char c) {return c<0x20u || c==0x7fu;}))
        throw std::invalid_argument("Invalid MusicBrainz discovery stage");
    if(fresh.candidates.size()>max_search_candidates ||
       (append_same_plan && previous.kind!=fresh.kind))
        throw std::invalid_argument("Unqualified MusicBrainz stage identity");
    SearchStageMerge merged;
    merged.result.kind=fresh.kind;
    if(append_same_plan) merged.result.candidates=previous.candidates;
    constexpr std::size_t max_accumulated=max_search_candidates*8;
    if(merged.result.candidates.size()>max_accumulated)
        throw std::invalid_argument("MusicBrainz accumulated results exceed bounds");
    for(auto hit:fresh.candidates) {
        if(hit.kind!=fresh.kind || !valid_mbid(hit.mbid))
            throw std::invalid_argument("Unqualified MusicBrainz hit identity");
        const auto it=std::find_if(merged.result.candidates.begin(),
            merged.result.candidates.end(),[&](const SearchCandidate& prior) {
                return prior.kind==hit.kind && prior.mbid==hit.mbid;
            });
        if(it!=merged.result.candidates.end()) {
            ++merged.repeated;
            const bool conflict=hit.repeated_identity_conflict || search_identity_conflicts(*it,hit);
            if(conflict) {
                if(!it->repeated_identity_conflict) ++merged.conflicting;
                it->repeated_identity_conflict=true;
            }
            continue;
        }
        if(merged.result.candidates.size()==max_accumulated)
            throw std::invalid_argument("MusicBrainz stage results exceed 200 hits");
        hit.discovery_strategy=std::string(stage_label);
        if(hit.repeated_identity_conflict) ++merged.conflicting;
        merged.result.candidates.push_back(std::move(hit));
        ++merged.added;
    }
    return merged;
}
// Browser URL input is NOT a network URL. Accept only an exact official
// recording or release identity, then rebuild the fixed-host WS/2 route.
// This prevents userinfo, lookalike domains, query/fragment injection,
// redirects, release-group/track confusion and arbitrary HTTP requests.
// Ordinary free-text titles are not treated as URLs.
struct ExactEntityUrl {
    SearchKind kind=SearchKind::Recording;
    std::string mbid;
};
inline std::optional<ExactEntityUrl> parse_exact_entity_url(
    std::string_view entered) {
    const auto begin=entered.find_first_not_of(" \t\r\n");
    if(begin==std::string_view::npos) return std::nullopt;
    const auto end=entered.find_last_not_of(" \t\r\n");
    entered=entered.substr(begin,end-begin+1);
    std::string folded(entered);
    for(char& c:folded)
        if(c>='A' && c<='Z') c=static_cast<char>(c+('a'-'A'));
    const bool url_like=folded.find("://")!=std::string::npos ||
        folded.starts_with("musicbrainz.org") ||
        folded.starts_with("www.musicbrainz.org") ||
        folded.starts_with("http:");
    if(!url_like) return std::nullopt;
    std::string_view path;
    for(const std::string_view host:{
            std::string_view("https://musicbrainz.org/"),
            std::string_view("https://www.musicbrainz.org/")}) {
        if(folded.starts_with(host)) {
            path=entered.substr(host.size());
            break;
        }
    }
    if(path.empty())
        throw std::invalid_argument(
            "Only exact HTTPS musicbrainz.org recording/release URLs are accepted");
    ExactEntityUrl out;
    const std::string_view lower_path(folded.data()+
        (entered.size()-path.size()),path.size());
    if(lower_path.starts_with("recording/")) {
        out.kind=SearchKind::Recording;
        path.remove_prefix(std::string_view("recording/").size());
    } else if(lower_path.starts_with("release/")) {
        out.kind=SearchKind::Release;
        path.remove_prefix(std::string_view("release/").size());
    } else
        throw std::invalid_argument(
            "MusicBrainz URL must identify one recording or exact release");
    if(path.ends_with("/")) path.remove_suffix(1);
    if(!valid_mbid(path))
        throw std::invalid_argument(
            "MusicBrainz URL has no single valid recording/release MBID");
    out.mbid.assign(path);
    for(char& c:out.mbid)
        if(c>='A' && c<='F') c=static_cast<char>(c+('a'-'A'));
    return out;
}

// Official MusicBrainz edition dates have three supported precisions.
// Validate known calendar components before presenting a provider value as
// edition evidence. This is shared by search snippets and exact lookups.
inline bool valid_partial_edition_date(std::string_view date) noexcept {
    if (date.size()!=4 && date.size()!=7 && date.size()!=10) return false;
    for (std::size_t i=0;i<date.size();++i) {
        if (i==4 || i==7) {
            if (date[i]!='-') return false;
        } else if (date[i]<'0' || date[i]>'9') return false;
    }
    const auto digits=[&](std::size_t start,std::size_t count) {
        unsigned value=0;
        for(std::size_t i=0;i<count;++i)
            value=value*10u+static_cast<unsigned>(date[start+i]-'0');
        return value;
    };
    const unsigned year=digits(0,4);
    if(year==0) return false;
    if(date.size()==4) return true;
    const unsigned month=digits(5,2);
    if(month<1 || month>12) return false;
    if(date.size()==7) return true;
    constexpr unsigned days_in_month[]={0,31,28,31,30,31,30,31,31,30,31,30,31};
    const bool leap=year%4==0 && (year%100!=0 || year%400==0);
    const unsigned last=days_in_month[month]+(month==2 && leap?1u:0u);
    const unsigned day=digits(8,2);
    return day>=1 && day<=last;
}

// Incomplete credit arrays cannot establish recording or album-artist
// identity. Preserve complete ordered credits (including repeated names).
inline std::string artist_credit(const Json& obj) {
    const auto* arr=obj.get("artist-credit");
    if(!arr || arr->type!=Json::Type::Array || arr->array.empty() ||
       arr->array.size()>32) return {};
    const auto safe_text=[](std::string_view value) {
        return valid_utf8_metadata_text(value) &&
            std::none_of(value.begin(),value.end(),[](unsigned char c) {
                return c<0x20u || c==0x7fu;
            });
    };
    std::string combined;
    for(std::size_t i=0;i<arr->array.size();++i) {
        const auto& piece=arr->array[i];
        std::string label,join;
        if(piece.type==Json::Type::String) {
            label=piece.text;
        } else if(piece.type==Json::Type::Object) {
            const auto* name=piece.get("name");
            if(name) {
                if(name->type!=Json::Type::String) return {};
                label=name->text;
            } else if(const auto* artist=piece.get("artist")) {
                label=str(*artist,"name");
            }
            if(const auto* phrase=piece.get("joinphrase")) {
                if(phrase->type!=Json::Type::String) return {};
                join=phrase->text;
            }
        } else return {};
        if(label.empty() || label.find_first_not_of(' ')==std::string::npos ||
           !safe_text(label) || !safe_text(join) ||
           (i+1<arr->array.size() ? join.empty() : !join.empty()) ||
           label.size()>512 || join.size()>512 ||
           combined.size()+label.size()+join.size()>512) return {};
        combined+=label;
        combined+=join;
    }
    return combined;
}
inline std::string encode_url_query(std::string_view value) {
    static constexpr char hex[]="0123456789ABCDEF";
    std::string out;
    for (const unsigned char c:value) {
        if ((c>='a'&&c<='z')||(c>='A'&&c<='Z')||
            (c>='0'&&c<='9')||c=='-'||c=='_'||c=='.'||c=='~')
            out.push_back(static_cast<char>(c));
        else {
            out.push_back('%');
            out.push_back(hex[c>>4]);
            out.push_back(hex[c&15]);
        }
    }
    return out;
}
// Optional ARTIST evidence must not make an otherwise valid TITLE/ISRC
// search unusable. Keep the original tag untouched but never transmit an
// invalid, control-character-bearing or unbounded Lucene term.
inline bool valid_search_term(std::string_view value) {
    if(value.empty() || value.size()>150 || !valid_utf8_metadata_text(value))
        return false;
    for(const unsigned char ch:value)
        if(ch<0x20u || ch==0x7fu) return false;
    return true;
}
inline std::string lucene_literal(std::string_view value) {
    if (!valid_search_term(value))
        throw std::invalid_argument("MusicBrainz search term invalid or too long");
    std::string out="\"";
    for (char c:value) {
        // Backslash and quote are escaped within Lucene quoted strings;
        // every ASCII control and DEL is forbidden even when UTF-8-valid.
        // Percent-encoding alone cannot make such invisible metadata a
        // qualified, user-intended provider query.
        if (static_cast<unsigned char>(c) < 0x20u ||
            static_cast<unsigned char>(c) == 0x7fu)
            throw std::invalid_argument("MusicBrainz search control character");
        if (c=='"' || c=='\\') out.push_back('\\');
        out.push_back(c);
    }
    out += '"';
    return out;
}
inline std::string make_search_path(SearchKind kind,
                                    std::string_view title,
                                    std::string_view artist) {
    const auto title_query=lucene_literal(title);
    const auto query=(kind == SearchKind::Recording ? "recording:" : "release:")+
        title_query+(artist.empty() ? "" : " AND artist:"+lucene_literal(artist));
    return std::string(kind==SearchKind::Recording
        ? "/ws/2/recording?query=" : "/ws/2/release?query=") +
        encode_url_query(query)+std::string(search_request_suffix);
}

// The official MusicBrainz recording search documents rid as its MBID.
// The native publisher must independently retain ONLY the exact returned
// recording ID, not a similarly titled recording or a different mix.
inline std::string make_exact_recording_search_path(std::string_view mbid) {
    if(!valid_mbid(mbid))
        throw std::invalid_argument("Invalid exact MusicBrainz recording identity");
    return "/ws/2/recording?query="+
        encode_url_query("rid:"+std::string(mbid))+
        std::string(search_request_suffix);
}

struct RecordingSearchAttempt {
    std::string label; // Explicit, human-readable provenance of one HTTPS request.
    std::string path;
};
struct RecordingSearchPlan {
    std::string full_title;
    std::string core_title;
    std::string artist;
    std::vector<RecordingSearchAttempt> attempts;
};

// Only a bounded plan produced by an explicit Search gesture may continue
// after an empty provider response. The host separately rechecks source,
// selected tab, cancellation generation and fresh physical/CUE snapshot.
inline constexpr bool continue_empty_search_plan(
    std::size_t attempted_index, std::size_t total,
    bool result_empty, bool context_qualified) noexcept {
    return context_qualified && result_empty &&
           total>1 && total<=8 && attempted_index<total-1;
}

// Every explicit additional Search click may inspect another bounded
// strategy, even when the previous stage returned unrelated candidates.
// Fresh sources/queries start at zero; an exhausted plan cycles to zero.
inline constexpr std::size_t next_clicked_search_attempt(
    std::size_t attempted_index, std::size_t total,
    bool same_qualified_result_view) noexcept {
    if(!same_qualified_result_view || total==0 || total>8 ||
       attempted_index>=total-1) return 0;
    return attempted_index+1;
}

// Exact recording/mix identity and search recall are separate questions.
// Remove a *known trailing* parenthetical version ONLY for discovery, never
// for metadata replacement or match approval. Unknown parentheticals stay.
inline bool known_search_version_label(std::string_view text) {
    std::string qualifier(text);
    for(char& c:qualifier)
        if(c>='A'&&c<='Z') c=static_cast<char>(c+('a'-'A'));
    static constexpr std::string_view generic[]={
        "original version","original mix","original edit","original","album version",
        "album mix","radio edit","radio version","radio mix",
        "extended version","extended mix","extended","club mix",
        "single version","single mix","instrumental","edit",
        "remastered","remaster","remastered version",
        "dj version","dj mix","dj edit",
        // Generic DJ versions are only search hints, never a match or write.
        "vocal mix","dub mix","instrumental mix","main mix",
        "club edit","extended edit","original club mix",
        "original extended mix","extended club mix"
    };
    for(const auto key:generic) if(qualifier==key) return true;
    return false;
}

// Exact recording/mix identity and search recall are separate questions.
// Strip only a recognized trailing version for DISCOVERY, keeping the full
// title available to a separate query and every original metadata field
// untouched. Named-remixer suffixes require explicit brackets: an arbitrary
// hyphenated title segment must never be mistaken for a version.
inline std::string search_title_core(std::string_view full) {
    std::string trimmed(full);
    const auto end=trimmed.find_last_not_of(" \t");
    if(end==std::string::npos) return {};
    trimmed.resize(end+1);
    // Two explicit, recognized version decorations commonly occur together:
    // "Title (DJ Version) [Remastered]". Apply a bounded recall-only
    // reduction; never remove unknown/live/edition qualifiers, mutate the
    // physical TITLE, or skip the separate exact full-title search attempt.
    for(int pass=0;pass<2 && trimmed.size()>=4;++pass) {
        const auto prefix=[&](std::size_t pos) {
            std::string core=trimmed.substr(0,pos);
            const auto last=core.find_last_not_of(" \t");
            if(last==std::string::npos) return trimmed;
            core.resize(last+1);
            return core;
        };
        bool stripped=false;
        if(trimmed.back()==')' || trimmed.back()==']') {
            const char opening=trimmed.back()==')' ? '(' : '[';
            const auto pos=trimmed.find_last_of(opening);
            if(pos!=std::string::npos && pos>0) {
                const auto qualifier=trimmed.substr(pos+1,trimmed.size()-pos-2);
                bool known=known_search_version_label(qualifier);
                // A named remix/rework/mix in parentheses is a safe recall hint
                // only. The full exact mix title stays in the second query.
                if(!known) {
                    std::string folded=qualifier;
                    for(char& c:folded)
                        if(c>='A'&&c<='Z') c=static_cast<char>(c+('a'-'A'));
                    for(const std::string_view suffix : {
                            " remix", " rework", " mix"}) {
                        if(folded.size() > suffix.size() &&
                           folded.ends_with(suffix) &&
                           (suffix!=" mix" ||
                            (folded.find(" live ")==std::string::npos &&
                             !folded.starts_with("live "))) &&
                           std::string_view(folded)
                               .substr(0,folded.size()-suffix.size())
                               .find_first_not_of(" \t")!=std::string_view::npos) {
                            known=true;
                            break;
                        }
                    }
                }
                if(known) {
                    trimmed=prefix(pos);
                    stripped=true;
                }
            }
        }
        if(stripped) continue;
        // Dash-delimited variants must be exactly recognized generic
        // versions. Never split an arbitrary hyphenated track title.
        for(const std::string_view separator : {
                std::string_view(" - "),
                std::string_view(" \xE2\x80\x93 "), // en dash, UTF-8
                std::string_view(" \xE2\x80\x94 ")  // em dash, UTF-8
            }) {
            const auto pos=trimmed.rfind(separator);
            if(pos!=std::string::npos && pos>0 &&
               known_search_version_label(std::string_view(trimmed).substr(
                   pos+separator.size()))) {
                trimmed=prefix(pos);
                stripped=true;
                break;
            }
        }
        if(!stripped) break;
    }
    return trimmed;
}

// Extract a leading artist for OPTIONAL search recall when the recording
// credit is a collaboration. This is deliberately not a normalization rule:
// the complete ARTIST value and exact candidate identity are preserved.
inline std::string lead_credit_search_artist(std::string_view credit) {
    const auto first=credit.find_first_not_of(" \t");
    if(first==std::string_view::npos) return {};
    const auto last=credit.find_last_not_of(" \t");
    const std::string trimmed(credit.substr(first,last-first+1));
    std::string folded=trimmed;
    for(char& c:folded)
        if(c>='A' && c<='Z') c=static_cast<char>(c+('a'-'A'));
    static constexpr std::string_view separators[]={
        " x ", " vs. ", " vs ", " feat. ", " feat ",
        " ft. ", " ft ", " featuring ", " w/ "
    };
    std::size_t cut=std::string::npos;
    for(const auto separator:separators) {
        const auto pos=folded.find(separator);
        if(pos!=std::string::npos && (cut==std::string::npos || pos<cut))
            cut=pos;
    }
    if(cut==std::string::npos) return {};
    std::string lead=trimmed.substr(0,cut);
    const auto end=lead.find_last_not_of(" \t");
    if(end==std::string::npos) return {};
    lead.resize(end+1);
    return lead.size()>=3 ? lead : std::string{};
}

// The other uniquely delimited collaborator is a useful last-resort
// SEARCH hint when catalogues index a recording under that artist alone.
// Never split nested credits: the remaining text would be ambiguous.
inline std::string partner_credit_search_artist(std::string_view credit) {
    const auto first=credit.find_first_not_of(" \t");
    if(first==std::string_view::npos) return {};
    const auto last=credit.find_last_not_of(" \t");
    const std::string trimmed(credit.substr(first,last-first+1));
    std::string folded=trimmed;
    for(char& c:folded)
        if(c>='A' && c<='Z') c=static_cast<char>(c+('a'-'A'));
    static constexpr std::string_view separators[]={
        " x ", " vs. ", " vs ", " feat. ", " feat ",
        " ft. ", " ft ", " featuring ", " w/ "
    };
    std::size_t cut=std::string::npos, delimiter_size=0;
    for(const auto separator:separators) {
        const auto pos=folded.find(separator);
        if(pos!=std::string::npos && (cut==std::string::npos || pos<cut)) {
            cut=pos;
            delimiter_size=separator.size();
        }
    }
    if(cut==std::string::npos) return {};
    auto tail=trimmed.substr(cut+delimiter_size);
    const auto begin=tail.find_first_not_of(" \t");
    if(begin==std::string::npos) return {};
    tail.erase(0,begin);
    const auto end=tail.find_last_not_of(" \t");
    tail.resize(end+1);
    auto folded_tail=folded.substr(cut+delimiter_size);
    for(const auto separator:separators)
        if(folded_tail.find(separator)!=std::string::npos)
            return {};
    return tail.size()>=3 ? tail : std::string{};
}

// MusicBrainz's one-request-per-second boundary is enforced by the HTTP
// worker. Staged manual discovery must wait rather than reject a valid
// second click; the UI thread must never sleep.
inline constexpr std::uint64_t minimum_request_spacing_ms=1200;
inline std::uint64_t request_spacing_wait_ms(
    std::uint64_t last_tick, std::uint64_t now_tick) noexcept {
    if(last_tick==0) return 0;
    if(now_tick<last_tick) return minimum_request_spacing_ms;
    const auto elapsed=now_tick-last_tick;
    return elapsed>=minimum_request_spacing_ms?0:
        minimum_request_spacing_ms-elapsed;
}

inline bool valid_search_isrc(std::string_view value) {
    if(value.size()!=12) return false;
    for(std::size_t i=0;i<value.size();++i) {
        const char c=value[i];
        const bool letter=(c>='A'&&c<='Z')||(c>='a'&&c<='z');
        const bool digit=(c>='0'&&c<='9');
        if((i<2 && !letter) || (i>=2 && i<5 && !letter && !digit) ||
           (i>=5 && !digit)) return false;
    }
    return true;
}

inline RecordingSearchPlan recording_search_plan(
    std::string_view full_title, std::string_view artist,
    std::string_view isrc = {}) {
    RecordingSearchPlan p;
    p.full_title=std::string(full_title);
    p.core_title=search_title_core(full_title);
    p.artist=std::string(artist);
    const auto add=[&](std::string label,std::string path) {
        for(const auto& a:p.attempts) if(a.path==path) return;
        p.attempts.push_back({std::move(label),std::move(path)});
    };
    if(valid_search_isrc(isrc)) {
        std::string code(isrc);
        for(char& ch:code) if(ch>='a'&&ch<='z') ch=static_cast<char>(ch-32);
        add("Exact ISRC identifier", "/ws/2/recording?query="+
            encode_url_query("isrc:"+code)+std::string(search_request_suffix));
    }
    // The original TITLE may be very long or include malformed/invisible
    // bytes. Never send a lossy substring from an unsafe source. If its
    // text is clean but merely overlong, a qualified shorter mix-core is
    // still useful for read-only discovery. A valid ISRC is always allowed
    // independently; an unqualified TITLE cannot cancel that lookup.
    const bool clean_source_title=valid_utf8_metadata_text(full_title) &&
        std::none_of(full_title.begin(),full_title.end(),[](unsigned char c) {
            return c<0x20u || c==0x7fu;
        });
    const bool core_ok=clean_source_title && valid_search_term(p.core_title);
    const bool full_ok=clean_source_title && valid_search_term(p.full_title);
    if(!core_ok && !full_ok) {
        if(p.attempts.empty())
            throw std::invalid_argument("A qualified title or valid ISRC is required for discovery");
        return p;
    }
    const auto add_titles=[&](std::string_view who, std::string core_label,
                              std::string full_label) {
        if(core_ok) add(std::move(core_label),
            make_search_path(SearchKind::Recording,p.core_title,who));
        if(full_ok && (!core_ok || p.core_title!=p.full_title))
            add(std::move(full_label),
                make_search_path(SearchKind::Recording,p.full_title,who));
    };
    // Never derive a plausible-looking fragment from a malformed or
    // overlong physical ARTIST. Fall back to the verified title/ISRC only.
    if(valid_search_term(p.artist)) {
        add_titles(p.artist,
            p.full_title==p.core_title ? "Original title + artist" :
                "Main title + artist (version kept for review)",
            "Full title + artist");
        // Credit fallbacks expand DISCOVERY ONLY. Neither the source tag nor
        // the recording/mix identity comparison is relaxed in any way.
        const auto lead=lead_credit_search_artist(p.artist);
        if(!lead.empty() && lead!=p.artist && valid_search_term(lead)) {
            add_titles(lead,
                p.full_title==p.core_title ? "Original title + lead credited artist" :
                    "Main title + lead credited artist (identity review)",
                "Full title + lead credited artist (identity review)");
        }
        const auto partner=partner_credit_search_artist(p.artist);
        // One partner CORE-title attempt keeps even the maximal ISRC + full
        // versioned collaboration plan within eight official HTTP requests.
        if(!partner.empty() && partner!=p.artist && core_ok &&
           valid_search_term(partner))
            add("Main title + other credited artist (identity review)",
                make_search_path(SearchKind::Recording,p.core_title,partner));
    }
    add_titles("",
        p.full_title==p.core_title ? "Title only" :
            "Main title only (version kept for review)",
        "Full title only");
    return p;
}

// CUE CATALOG is the disc's media code, not a label catalog number.
// Only check-digit-valid UPC-A / EAN-13 may become an exact identifier query;
// malformed values remain original source facts without a provider request.
inline bool valid_release_search_barcode(std::string_view value) {
    if(value.size()!=12 && value.size()!=13) return false;
    int sum=0;
    for(std::size_t i=0;i<value.size();++i) {
        if(value[i]<'0' || value[i]>'9') return false;
        const int digit=value[i]-'0';
        if(i+1==value.size()) return (sum+digit)%10==0;
        sum+=digit*((value.size()-2-i)%2==0?3:1);
    }
    return false;
}

// Albums/CUE releases are often indexed with a different joined or release
// artist credit. A CUE media barcode can provide a bounded exact discovery
// stage; neither it nor the title-only fallback authorizes an edition match.
inline std::vector<RecordingSearchAttempt> release_search_plan(
    std::string_view album, std::string_view artist,
    std::string_view cue_barcode = {}) {
    std::vector<RecordingSearchAttempt> attempts;
    if(valid_release_search_barcode(cue_barcode))
        attempts.push_back({"Exact CUE barcode (edition review)",
            "/ws/2/release?query="+
            encode_url_query("barcode:"+std::string(cue_barcode))+
            std::string(search_request_suffix)});
    if(valid_search_term(album)) {
        // A joined CUE ALBUM ARTIST is not necessarily how MusicBrainz
        // indexes the edition. Offer bounded additional official discovery
        // stages under EACH uniquely delimited credited artist. These are
        // read-only SEARCH hints; the original full credit, exact release
        // MBID and explicit user choice remain authoritative for comparison.
        // Never split ambiguous "&" artist names (e.g. "Kyau & Albert").
        // Full-credit search is always first; title-only is last.
        const auto add_artist=[&](std::string_view who,
                                  std::string label) {
            if(!valid_search_term(who)) return;
            const auto path=make_search_path(SearchKind::Release,album,who);
            for(const auto& prior:attempts)
                if(prior.path==path) return;
            attempts.push_back({std::move(label),std::move(path)});
        };
        if(valid_search_term(artist)) {
            add_artist(artist,"Release title + full album artist");
            const auto lead=lead_credit_search_artist(artist);
            if(lead!=artist)
                add_artist(lead,"Release title + lead credited artist (identity review)");
            const auto partner=partner_credit_search_artist(artist);
            if(partner!=artist && partner!=lead)
                add_artist(partner,"Release title + other credited artist (identity review)");
        }
        attempts.push_back({"Release title only (artist unverified)",
            make_search_path(SearchKind::Release,album,"")});
    }
    if(attempts.empty())
        throw std::invalid_argument("A qualified release title or CUE barcode is required");
    return attempts;
}

inline std::string comparable_search_key(std::string_view v) {
    std::string s;
    bool separator=false;
    for(unsigned char c:v) {
        if((c>='A'&&c<='Z')||(c>='a'&&c<='z')||(c>='0'&&c<='9')||c>=128) {
            if(separator && !s.empty()) s.push_back(' ');
            separator=false;
            s.push_back(static_cast<char>(
                c>='A'&&c<='Z'?c+('a'-'A'):c));
        } else separator=true;
    }
    return s;
}

// Descriptive alignment, NOT automatic confidence or permission to import.
inline std::string recording_identity_label(std::string_view source_title,
    std::string_view source_artist, std::string_view candidate_title,
    std::string_view candidate_artist) {
    const auto artist=comparable_search_key(source_artist);
    const auto matched_artist=comparable_search_key(candidate_artist);
    // An absent local TITLE or ARTIST must not masquerade as confirmation:
    // distinguish exact-title/artist-unknown from version differences and
    // unrelated candidates. None of these labels is write authorization.
    const bool artist_verified=!artist.empty() && !matched_artist.empty();
    if(artist_verified && artist!=matched_artist)
        return "Artist differs";
    const auto full=comparable_search_key(source_title);
    const auto match=comparable_search_key(candidate_title);
    if(full==match && !full.empty())
        return artist_verified ? "Title+artist" : "Artist unverified";
    const auto core=comparable_search_key(search_title_core(source_title));
    const auto candidate_core=comparable_search_key(search_title_core(candidate_title));
    if(!core.empty() && core==candidate_core)
        return artist_verified ? "Version review" : "Version and artist review";
    return "Identity review";
}

inline std::string make_release_lookup_path(std::string_view mbid) {
    if (!valid_mbid(mbid))
        throw std::invalid_argument("Invalid MusicBrainz release identity");
    return "/ws/2/release/"+std::string(mbid)+
        std::string(release_lookup_request_suffix);
}

// The ONLY path allowlist for the official fixed-host MusicBrainz HTTPS
// adapter. Both core tests and native WinHTTP execute this same predicate.
// Search is bounded to the provider's request suffix, release lookup to the
// exact edition MBID and required official label/recording includes.
inline bool qualified_musicbrainz_request_path(std::string_view path) {
    if(path.empty() || path.size()>2048) return false;
    for(unsigned char c:path)
        if(c<0x21 || c>0x7e || c=='#' || c=='\\') return false;
    // Only the three explicit bounded follow-up offsets are permitted.
    // Never accept arbitrary query parameters, chained offsets or a URL.
    for(const std::string_view suffix:{
        std::string_view("&offset=25"),std::string_view("&offset=50"),
        std::string_view("&offset=75")}) {
        if(path.ends_with(suffix)) {
            const auto base=path.substr(0,path.size()-suffix.size());
            if(base.find("&offset=")!=std::string_view::npos ||
               (!base.starts_with("/ws/2/recording?query=") &&
                !base.starts_with("/ws/2/release?query=")))
                return false;
            return qualified_musicbrainz_request_path(base);
        }
    }
    for(const std::string_view prefix:{
        std::string_view("/ws/2/recording?query="),
        std::string_view("/ws/2/release?query=")}) {
        if(!path.starts_with(prefix) ||
           !path.ends_with(search_request_suffix)) continue;
        const auto encoded=path.substr(prefix.size(),
            path.size()-prefix.size()-search_request_suffix.size());
        if(encoded.empty()) return false;
        for(std::size_t i=0;i<encoded.size();++i) {
            const auto c=static_cast<unsigned char>(encoded[i]);
            if((c>='A'&&c<='Z')||(c>='a'&&c<='z')||
               (c>='0'&&c<='9')||c=='-'||c=='_'||
               c=='.'||c=='~') continue;
            if(c!='%' || i+2>=encoded.size()) return false;
            const auto hex=[](unsigned char x)->int {
                if(x>='0'&&x<='9') return x-'0';
                if(x>='A'&&x<='F') return x-'A'+10;
                return -1; // canonical uppercase ASCII URL encoding only
            };
            const int hi=hex(static_cast<unsigned char>(encoded[i+1]));
            const int lo=hex(static_cast<unsigned char>(encoded[i+2]));
            if(hi<0 || lo<0) return false;
            const int octet=(hi<<4)|lo;
            if(octet<0x20 || octet==0x7f) return false; // no encoded controls
            i+=2;
        }
        return true;
    }
    constexpr std::string_view prefix="/ws/2/release/";
    if(path.starts_with(prefix) &&
       path.ends_with(release_lookup_request_suffix)) {
        const auto id=path.substr(prefix.size(),
            path.size()-prefix.size()-release_lookup_request_suffix.size());
        return valid_mbid(id);
    }
    return false;
}

inline std::string musicbrainz_search_page_path(
    std::string_view page_one_path,std::size_t page) {
    if(page<2 || page>max_search_page ||
       page_one_path.find("&offset=")!=std::string_view::npos ||
       !qualified_musicbrainz_request_path(page_one_path) ||
       (!page_one_path.starts_with("/ws/2/recording?query=") &&
        !page_one_path.starts_with("/ws/2/release?query=")))
        throw std::invalid_argument("Invalid MusicBrainz next-page request");
    auto next=std::string(page_one_path)+"&offset="+
        std::to_string((page-1)*max_search_candidates);
    if(!qualified_musicbrainz_request_path(next))
        throw std::invalid_argument("Unqualified MusicBrainz next-page path");
    return next;
}

inline SearchResult parse_search(std::string_view json, SearchKind kind) {
    const auto root=JsonParser(json).parse();
    if (root.type != Json::Type::Object)
        throw std::invalid_argument("MusicBrainz search response must be an object");
    const auto* arr=root.get(kind==SearchKind::Recording?"recordings":"releases");
    if (!arr || arr->type != Json::Type::Array)
        throw std::invalid_argument("MusicBrainz response has no expected candidates");
    SearchResult output;
    output.kind=kind;
    const auto count=number_or(root.get("count"));
    const auto offset=number_or(root.get("offset"));
    if(count>=0 && count<=1000000 && offset>=0 && offset<=count) {
        output.total_count=count;
        output.offset=offset;
    }
    output.page_items=arr->array.size();
    // Keep the first visible hit and compare later occurrences with that
    // same identity. Scan the bounded JSON page even after the visible cap,
    // so a late duplicate cannot hide a conflict on an already visible hit.
    for (const auto& raw:arr->array) {
        if (raw.type != Json::Type::Object) continue;
        SearchCandidate row;
        row.kind=kind;
        row.mbid=str(raw,"id");
        row.title=str(raw,"title");
        row.artist=artist_credit(raw);
        // Search snippets describe an edition only for release searches.
        // Malformed/unknown calendar values remain absent, never tag evidence.
        const auto date=str(raw,"date");
        if (kind==SearchKind::Release && valid_partial_edition_date(date))
            row.release_date=date;
        // Search results do not guarantee isrcs. If MusicBrainz explicitly
        // supplies them, keep distinct valid identifiers as read-only
        // recording evidence. An unsupported/oversized list stays absent;
        // it must never be guessed from an edition or written to the source.
        if (kind==SearchKind::Recording) {
            const auto* isrcs=raw.get("isrcs");
            if (isrcs && isrcs->type==Json::Type::Array &&
                isrcs->array.size()<=32) {
                std::set<std::string> unique;
                for (const auto& item:isrcs->array) {
                    if (item.type!=Json::Type::String ||
                        !valid_search_isrc(item.text)) continue;
                    auto code=item.text;
                    for (auto& ch:code)
                        if (ch>='a' && ch<='z')
                            ch=static_cast<char>(ch-('a'-'A'));
                    unique.insert(std::move(code));
                }
                row.recording_isrcs.assign(unique.begin(),unique.end());
            }
        }
        const auto length=number_or(raw.get("length"));
        if (length>=0 && length<=10LL*60*60*1000) row.duration_ms=length;
        const auto score=number_or(raw.get("score"),0);
        row.search_score=static_cast<int>((std::clamp<std::int64_t>)(score,0,100));
        // An exact release MBID and title are sufficient to *display* an
        // edition candidate and let the user load its full official details.
        // A missing release artist stays unknown: it is never invented from
        // the local CUE, another edition or a recording. Recordings without
        // an artist still lack enough identity evidence for this search lane.
        if (!valid_mbid(row.mbid) || row.title.empty() ||
            (kind==SearchKind::Recording && row.artist.empty()) ||
            row.title.size()>1024 || row.artist.size()>512) continue;
        const auto prior=std::find_if(output.candidates.begin(),output.candidates.end(),
            [&](const SearchCandidate& hit){return hit.mbid==row.mbid;});
        if(prior!=output.candidates.end()) {
            prior->repeated_identity_conflict=prior->repeated_identity_conflict ||
                search_identity_conflicts(*prior,row);
        } else if(output.candidates.size()<max_search_candidates) {
            output.candidates.push_back(std::move(row));
        }
    }
    return output;
}

inline ReleaseEdition parse_release_lookup(std::string_view json,
                                           std::string_view required_mbid) {
    if (!valid_mbid(required_mbid))
        throw std::invalid_argument("Missing verified release MBID");
    const auto obj=JsonParser(json).parse();
    if (obj.type!=Json::Type::Object ||
        str(obj,"id")!=required_mbid)
        throw std::invalid_argument("Unexpected MusicBrainz release identity");
    ReleaseEdition edition;
    edition.provider="musicbrainz";
    edition.edition_id=std::string(required_mbid);
    const auto title=str(obj,"title");
    const auto artist=artist_credit(obj);
    if (!title.empty())
        edition.fields.push_back({"ALBUM",{title},"musicbrainz",edition.edition_id,
                                  EvidenceScope::Edition,DateMeaning::NotDate});
    if (!artist.empty())
        edition.fields.push_back({"ALBUM ARTIST",{artist},"musicbrainz",edition.edition_id,
                                  EvidenceScope::Edition,DateMeaning::NotDate});
    const auto date=str(obj,"date");
    if (valid_partial_edition_date(date))
        edition.fields.push_back({"DATE",{date},"musicbrainz",edition.edition_id,
                                  EvidenceScope::Edition,DateMeaning::EditionRelease});
    // Labels are an official per-EDITION subquery, never inferred from a
    // release-group or recording search hit. Preserve distinct entries as
    // true multivalues, but don't treat null/unknown metadata as deletions.
    // All source IDs are the verified exact release MBID.
    const auto* label_info=obj.get("label-info");
    if (label_info && label_info->type!=Json::Type::Null) {
        if (label_info->type!=Json::Type::Array || label_info->array.size()>64)
            throw std::invalid_argument("MusicBrainz release label data exceeds bounds");
        std::vector<std::string> labels, catalog_numbers;
        const auto append_valid=[](std::vector<std::string>& into,
                                   const std::string& value) {
            if (value.empty()) return;
            if (value.size()>256 || !valid_utf8_metadata_text(value) ||
                std::any_of(value.begin(),value.end(),[](unsigned char c) {
                    return c<0x20 || c==0x7f;
                }))
                throw std::invalid_argument("MusicBrainz edition label text invalid");
            if (std::find(into.begin(),into.end(),value)==into.end())
                into.push_back(value);
        };
        for (const auto& entry:label_info->array) {
            if (entry.type!=Json::Type::Object)
                throw std::invalid_argument("Malformed MusicBrainz label information");
            append_valid(catalog_numbers,str(entry,"catalog-number"));
            const auto* label=entry.get("label");
            if (label && label->type==Json::Type::Object)
                append_valid(labels,str(*label,"name"));
        }
        if (!labels.empty())
            edition.fields.push_back({"LABEL",std::move(labels),"musicbrainz",
                edition.edition_id,EvidenceScope::Edition,DateMeaning::NotDate});
        if (!catalog_numbers.empty())
            edition.fields.push_back({"CATALOGNUMBER",std::move(catalog_numbers),
                "musicbrainz",edition.edition_id,EvidenceScope::Edition,
                DateMeaning::NotDate});
    }
    // A release barcode belongs to this exact edition. Admit digits only;
    // unverified punctuation, empty placeholders and wrong lengths are not
    // synthesized into physical BARCODE tags.
    const auto barcode=str(obj,"barcode");
    if (barcode.size()>=8 && barcode.size()<=14 &&
        std::all_of(barcode.begin(),barcode.end(),[](char c) {
            return c>='0' && c<='9';
        }))
        edition.fields.push_back({"BARCODE",{barcode},"musicbrainz",
            edition.edition_id,EvidenceScope::Edition,DateMeaning::NotDate});
    const auto* media=obj.get("media");
    if (!media || media->type!=Json::Type::Array)
        throw std::invalid_argument("MusicBrainz release missing track media");
    std::size_t disc=0;
    // A release-track MBID identifies ONE exact edition position. The
    // recording MBID may legitimately recur; never confuse the two.
    std::set<std::string> release_track_ids;
    for (const auto& medium:media->array) {
        if (medium.type!=Json::Type::Object) continue;
        ++disc;
        const auto* tracks=medium.get("tracks");
        if (!tracks || tracks->type!=Json::Type::Array)
            throw std::invalid_argument("MusicBrainz release has incomplete tracklist");
        for (const auto& raw:tracks->array) {
            if (edition.tracks.size()==256)
                throw std::invalid_argument("MusicBrainz release too many tracks");
            if (raw.type!=Json::Type::Object)
                throw std::invalid_argument("MusicBrainz malformed release track");
            EditionTrack row;
            const auto* rec=raw.get("recording");
            // The release track MBID identifies this edition position; the recording
            // MBID identifies audio and may legitimately recur across tracks.
            // Never substitute a recording ID for a missing release-track ID.
            row.source_track_id=str(raw,"id");
            if(!row.source_track_id.empty() &&
               (!valid_mbid(row.source_track_id) ||
                !release_track_ids.insert(row.source_track_id).second))
                throw std::invalid_argument(
                    "MusicBrainz release has ambiguous track MBID");
            const auto exact_track_title=str(raw,"title");
            const auto exact_track_artist=artist_credit(raw);
            row.recording.title=exact_track_title;
            if (row.recording.title.empty()&&rec)
                row.recording.title=str(*rec,"title");
            row.recording.primary_artist=exact_track_artist;
            // A present but malformed track credit is not an absent field.
            if (row.recording.primary_artist.empty()&&rec&&!raw.get("artist-credit"))
                row.recording.primary_artist=artist_credit(*rec);
            // Do not substitute the edition's ALBUM ARTIST for missing
            // track/recording ARTIST. A compilation may legitimately credit
            // "Various Artists" at release level while an individual track's
            // artist is unknown. Keep that track unverified so the
            // provider-independent release matcher rejects its association,
            // without discarding independently qualified sibling tracks.
            const auto duration=number_or(raw.get("length"),
                                           rec?number_or(rec->get("length")):-1);
            row.recording.duration_ms=(duration>=0&&duration<=10LL*60*60*1000)?
                duration:-1;
            const auto position=number_or(raw.get("position"));
            row.disc_number=static_cast<int>(disc);
            row.track_number=position>=1&&position<=999?
                static_cast<int>(position):-1;
            if (rec) {
                const auto* isrc=rec->get("isrcs");
                if (isrc&&isrc->type==Json::Type::Array&&
                    isrc->array.size()==1&&isrc->array.front().type==Json::Type::String&&
                    valid_search_isrc(isrc->array.front().text))
                    row.recording.isrc=isrc->array.front().text;
            }
            if (row.recording.title.empty())
                throw std::invalid_argument("MusicBrainz release track title missing");
            // Track TITLE/ARTIST become edition-scoped evidence only when the
            // official response supplies an exact release-track occurrence ID.
            // Missing IDs remain matchable discovery facts, not CUE proposals.
            if(!row.source_track_id.empty()) {
                if(!exact_track_title.empty())
                    row.fields.push_back({"TITLE",{exact_track_title},
                        "musicbrainz",row.source_track_id,EvidenceScope::Edition,
                        DateMeaning::NotDate});
                if(!exact_track_artist.empty())
                    row.fields.push_back({"ARTIST",{exact_track_artist},
                        "musicbrainz",row.source_track_id,EvidenceScope::Edition,
                        DateMeaning::NotDate});
            }
            // An empty ARTIST remains a deliberate unknown. A release artist
            // cannot be promoted to a recording identity or a tag proposal.
            edition.tracks.push_back(std::move(row));
        }
    }
    if (edition.tracks.empty())
        throw std::invalid_argument("MusicBrainz release tracklist empty");
    return edition;
}
} // namespace djmeta::online::musicbrainz
