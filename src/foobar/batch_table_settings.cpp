#include "stdafx.h"

#include "batch_table_settings.h"

#include <SDK/cfg_var.h>
#include <charconv>

namespace djmeta_foobar {
namespace {

constexpr GUID kBatchPreviewWindowSizeGuid =
    {0x03bf8a72, 0xe38f, 0x4a86, {0x8f, 0xab, 0xda, 0x56, 0x13, 0xbc, 0x87, 0x39}};
cfg_string g_batch_preview_window_size(kBatchPreviewWindowSizeGuid, "");
constexpr GUID kBatchPreviewPlacementGuid =
    {0x64c0a912, 0xe4c1, 0x4b53, {0x9d, 0xb1, 0x29, 0xd5, 0x43, 0x3f, 0x57, 0x86}};
cfg_string g_batch_preview_placement(kBatchPreviewPlacementGuid, "");
constexpr GUID kNamedRouteGuid =
    {0x34b6c15e,0xe730,0x4c12,{0x96,0xb8,0x2c,0x84,0x61,0x77,0xd0,0x39}};
cfg_string g_named_routes(kNamedRouteGuid,"v1|0");
constexpr GUID kReviewPendingOnlyGuid =
    {0x50c84ab2,0xd315,0x457a,{0x8e,0x30,0x76,0xa9,0x1b,0x2d,0xf5,0x04}};
cfg_string g_review_pending_only(kReviewPendingOnlyGuid,"v1|0");
constexpr GUID kReviewSplitOffsetGuid =
    {0x9c7a2e15, 0x4b60, 0x4cf5, {0x8b, 0xc2, 0x91, 0x30, 0x5f, 0xde, 0x68, 0x41}};
cfg_string g_review_split_offset(kReviewSplitOffsetGuid, "v1|0");


constexpr GUID kOnlineDateTargetGuid =
    {0x60b91d2e,0x1564,0x41b0,{0xa5,0x63,0x72,0x99,0x06,0xd3,0xca,0x27}};
cfg_string g_online_date_target_preference(kOnlineDateTargetGuid,"0");

constexpr GUID kWorkspaceDefaultsGuid =
    {0x251a5bf0,0x691e,0x4ab9,{0x85,0x93,0x37,0xcb,0x50,0xb2,0x5a,0x08}};
cfg_string g_workspace_defaults(kWorkspaceDefaultsGuid, "v1|0|3|0|0");

constexpr GUID kOnlineProviderPriorityGuid =
    {0xc589a0c4, 0x9e6b, 0x4ca7, {0xb2, 0x14, 0x7a, 0x66, 0xa3, 0xfa, 0xa4, 0x18}};
cfg_string g_online_provider_priority(kOnlineProviderPriorityGuid,
    "v1|beatport,crates,discogs,deezer,musicbrainz");

constexpr GUID kBatchTableLayoutGuid =
    {0xbca40f8b, 0x927b, 0x4fe6, {0xa1, 0x75, 0x16, 0x09, 0x63, 0xd1, 0x47, 0x21}};

cfg_string g_batch_table_layout(
    kBatchTableLayoutGuid, "v1|0,1,2,3|220,130,360,180|15|0|0");

// Stable, independent foobar-native settings for review master and detail.
// Never reuse the existing file-grid GUID or change its stored schema.
constexpr GUID kTrackGridGuid =
    {0x912ddaa2, 0x8203, 0x4c92, {0x96, 0xc0, 0xd7, 0xac, 0x83, 0x92, 0x14, 0x11}};
constexpr GUID kDetailGridGuid =
    {0x493e92a1, 0x612e, 0x4bdf, {0xae, 0x50, 0x7e, 0x28, 0x18, 0x85, 0x4f, 0x42}};

cfg_string g_track_grid_layout(kTrackGridGuid,
    "v1|0,1,2,3|265,68,75,85|15|0|0");
cfg_string g_detail_grid_layout(kDetailGridGuid,
    "v1|0,1,2,3,4|150,185,185,88,105|31|0|0");
constexpr GUID kCandidateTrackGridGuid =
    {0x4b921c71,0x591c,0x488e,{0x84,0xf3,0xf5,0x21,0x26,0x11,0x5a,0x72}};
constexpr GUID kCandidateDetailGridGuid =
    {0x32631439,0xaad5,0x4d27,{0xa6,0x29,0x78,0xea,0xb9,0xc2,0xf0,0x13}};
cfg_string g_candidate_track_grid(kCandidateTrackGridGuid,
    "v1|0,1,2,3|280,75,90,85|15|0|0");
cfg_string g_candidate_detail_grid(kCandidateDetailGridGuid,
    "v1|0,1,2,3,4|260,165,130,95,160|31|0|0");
constexpr GUID kOnlineDetailGridGuid =
    {0x859caf22,0xb607,0x4ebe,{0xab,0x62,0xa1,0x2d,0x54,0x6f,0xd6,0x70}};
cfg_string g_online_detail_grid(kOnlineDetailGridGuid,"");
constexpr GUID kPrecisionTrackGridGuid =
    {0x756b4b1f,0x2b74,0x4af9,{0x8a,0xd7,0x49,0x25,0xe6,0x31,0xc8,0x02}};
cfg_string g_precision_track_grid(kPrecisionTrackGridGuid,"");

} // namespace

std::optional<djmeta::PreviewWindowPlacement> load_batch_preview_window_placement() {
    const auto raw=g_batch_preview_placement.get();
    return djmeta::parse_preview_window_placement(raw.c_str());
}
void store_batch_preview_window_placement(djmeta::PreviewWindowPlacement value) {
    const auto serialized=djmeta::serialize_preview_window_placement(value);
    if (serialized.empty())
        throw std::invalid_argument("Invalid preview window placement.");
    const auto before=g_batch_preview_placement.get();
    if (std::string_view(before.c_str())!=serialized)
        g_batch_preview_placement.set(serialized.c_str());
}

std::optional<djmeta::PreviewWindowSize> load_batch_preview_window_size() {
    const auto stored = g_batch_preview_window_size.get();
    return djmeta::parse_preview_window_size(stored.c_str());
}

void store_batch_preview_window_size(djmeta::PreviewWindowSize size) {
    const auto serialized = djmeta::serialize_preview_window_size(size);
    if (serialized.empty())
        throw std::invalid_argument("Invalid batch preview window size.");
    const auto before = g_batch_preview_window_size.get();
    if (std::string_view(before.c_str()) != serialized)
        g_batch_preview_window_size.set(serialized.c_str());
}

std::vector<djmeta::NamedRouteProfile> load_named_routes() {
    const auto saved=g_named_routes.get();
    const auto parsed=djmeta::parse_named_routes(saved.c_str());
    if(!parsed) throw std::invalid_argument(
        "Named routing profiles invalid; no profile was loaded.");
    return *parsed;
}
void store_named_routes(const std::vector<djmeta::NamedRouteProfile>& profiles) {
    const auto text=djmeta::serialize_named_routes(profiles);
    const auto before=g_named_routes.get();
    if(std::string_view(before.c_str())!=text)
        g_named_routes.set(text.c_str());
}

bool load_review_pending_only() {
    const auto value=g_review_pending_only.get();
    return std::string_view(value.c_str())=="v1|1";
}
void store_review_pending_only(bool pending_only) {
    const char* encoded=pending_only?"v1|1":"v1|0";
    const auto before=g_review_pending_only.get();
    if(std::string_view(before.c_str())!=encoded) g_review_pending_only.set(encoded);
}

int load_review_split_offset() {
    const auto raw = g_review_split_offset.get();
    const std::string_view value(raw.c_str());
    if (value.substr(0, 3) != "v1|") return 0;
    int parsed = 0;
    const auto digits = value.substr(3);
    const auto result = std::from_chars(digits.data(),
                                        digits.data() + digits.size(), parsed);
    return result.ec == std::errc{} &&
           result.ptr == digits.data() + digits.size() &&
           parsed >= -2000 && parsed <= 2000 ? parsed : 0;
}
void store_review_split_offset(int logical_offset) {
    if (logical_offset < -2000 || logical_offset > 2000)
        throw std::invalid_argument("Invalid review split offset.");
    const auto encoded = "v1|" + std::to_string(logical_offset);
    const auto before = g_review_split_offset.get();
    if (std::string_view(before.c_str()) != encoded)
        g_review_split_offset.set(encoded.c_str());
}

djmeta::WorkspaceDefaults load_workspace_defaults() {
    const auto saved = g_workspace_defaults.get();
    return djmeta::parse_workspace_defaults(saved.c_str());
}

void store_workspace_defaults(const djmeta::WorkspaceDefaults& settings) {
    const auto encoded = djmeta::serialize_workspace_defaults(settings);
    if (encoded.empty())
        throw std::invalid_argument("Invalid workspace defaults.");
    const auto before = g_workspace_defaults.get();
    if (std::string_view(before.c_str()) != encoded)
        g_workspace_defaults.set(encoded.c_str());
}

djmeta::online::ProviderPreferences load_online_provider_preferences() {
    const auto saved = g_online_provider_priority.get();
    return djmeta::online::parse_provider_preferences(saved.c_str());
}

void store_online_provider_preferences(
    const djmeta::online::ProviderPreferences& settings) {
    const auto encoded = djmeta::online::serialize_provider_preferences(settings);
    if (encoded.empty())
        throw std::invalid_argument("Invalid online provider priority.");
    const auto before = g_online_provider_priority.get();
    if (std::string_view(before.c_str()) != encoded)
        g_online_provider_priority.set(encoded.c_str());
}

int load_online_date_target_preference() {
    const auto raw=g_online_date_target_preference.get();
    const std::string_view stored(raw.c_str());
    // Fail closed on corrupted/legacy settings; never preselect a write.
    if(stored.size()!=1 || stored.front()<'0' || stored.front()>'7')
        return 0;
    return static_cast<int>(stored.front()-'0');
}
void store_online_date_target_preference(int choice) {
    if(choice<0 || choice>7)
        throw std::invalid_argument("Invalid online date target choice.");
    const std::string expected(1,static_cast<char>('0'+choice));
    const auto before=g_online_date_target_preference.get();
    if(std::string_view(before.c_str())!=expected)
        g_online_date_target_preference.set(expected.c_str());
}

djmeta::BatchTableLayout load_batch_table_layout() {
    const auto persisted = g_batch_table_layout.get();
    return djmeta::parse_batch_table_layout(persisted.c_str());
}

void store_batch_table_layout(const djmeta::BatchTableLayout& layout) {
    const auto encoded = djmeta::serialize_batch_table_layout(layout);
    if (encoded.empty())
        throw std::invalid_argument("Invalid preview table layout.");
    g_batch_table_layout.set(encoded.c_str());
}

djmeta::ReviewGridLayout<4> default_track_grid_layout() {
    return djmeta::default_review_grid_layout<4>({265, 68, 75, 85});
}
djmeta::ReviewGridLayout<5> default_detail_grid_layout() {
    return djmeta::default_review_grid_layout<5>({150, 185, 185, 88, 105});
}
djmeta::ReviewGridLayout<4> load_track_grid_layout() {
    // The original unmodified factory layout was far too narrow. Only
    // migrate that *exact* seed, never a customized existing profile.
    const auto stored=g_track_grid_layout.get();
    const std::string_view saved(stored.c_str());
    if(saved=="v1|0,1,2,3|150,48,48,48|15|0|0")
        return default_track_grid_layout();
    return djmeta::parse_review_grid_layout(saved, default_track_grid_layout());
}
djmeta::ReviewGridLayout<5> load_detail_grid_layout() {
    const auto stored=g_detail_grid_layout.get();
    const std::string_view saved(stored.c_str());
    if(saved=="v1|0,1,2,3,4|80,105,105,60,75|31|0|0")
        return default_detail_grid_layout();
    return djmeta::parse_review_grid_layout(saved, default_detail_grid_layout());
}
djmeta::ReviewGridLayout<4> load_candidate_track_grid_layout() {
    return djmeta::parse_review_grid_layout(
        std::string_view(g_candidate_track_grid.get().c_str()),
        djmeta::default_review_grid_layout<4>({280,75,90,85}));
}
djmeta::ReviewGridLayout<5> load_candidate_detail_grid_layout() {
    return djmeta::parse_review_grid_layout(
        std::string_view(g_candidate_detail_grid.get().c_str()),
        djmeta::default_review_grid_layout<5>({260,165,130,95,160}));
}

#ifdef MMS_DIALOG_DISPATCH_QA
// Runs only in the existing disposable original-foobar QA component.
// Exercise the actual SDK cfg_string and production loaders, not a mock.
// Restore exact raw bytes even on assertion failure; the read path itself
// must never write the migrated/default layout back to the profile.
void run_native_review_grid_settings_original_qa() {
    struct RestoreReviewGridSettings {
        pfc::string8 track=g_track_grid_layout.get();
        pfc::string8 detail=g_detail_grid_layout.get();
        ~RestoreReviewGridSettings() noexcept {
            g_track_grid_layout.set(track.c_str());
            g_detail_grid_layout.set(detail.c_str());
        }
    } restore;
    const auto verify=[](auto& cfg,auto load,const char* fixture,
                         const auto& expected,const char* label) {
        cfg.set(fixture);
        const auto expected_text=djmeta::serialize_review_grid_layout(expected);
        if(expected_text.empty())
            throw std::runtime_error("Invalid review-grid QA expectation.");
        for(int pass=0;pass<8;++pass) {
            const auto actual=load();
            if(djmeta::serialize_review_grid_layout(actual)!=expected_text)
                throw std::runtime_error(std::string("Native review-grid load mismatch: ")+label);
            const auto raw=cfg.get();
            if(std::string_view(raw.c_str())!=fixture)
                throw std::runtime_error(std::string("Native review-grid read changed profile: ")+label);
        }
    };
    const auto track_default=default_track_grid_layout();
    const auto detail_default=default_detail_grid_layout();
    verify(g_track_grid_layout,load_track_grid_layout,
        "v1|0,1,2,3|150,48,48,48|15|0|0",track_default,"legacy track factory");
    verify(g_detail_grid_layout,load_detail_grid_layout,
        "v1|0,1,2,3,4|80,105,105,60,75|31|0|0",detail_default,"legacy detail factory");
    verify(g_track_grid_layout,load_track_grid_layout,
        "v1|0,1,2,3|265,68,75,85|15|0|0",track_default,"current track factory");
    verify(g_detail_grid_layout,load_detail_grid_layout,
        "v1|0,1,2,3,4|150,185,185,88,105|31|0|0",detail_default,"current detail factory");
    auto track_custom=track_default;
    track_custom.order={2,0,3,1};
    track_custom.widths={410,92,130,220};
    track_custom.visible_mask=13u;
    track_custom.sort_column=2;
    track_custom.sort_descending=true;
    auto detail_custom=detail_default;
    detail_custom.order={4,1,0,3,2};
    detail_custom.widths={180,245,310,88,200};
    detail_custom.visible_mask=27u;
    detail_custom.sort_column=4;
    detail_custom.sort_descending=true;
    verify(g_track_grid_layout,load_track_grid_layout,
        "v1|2,0,3,1|410,92,130,220|13|2|1",track_custom,"custom track");
    verify(g_detail_grid_layout,load_detail_grid_layout,
        "v1|4,1,0,3,2|180,245,310,88,200|27|4|1",detail_custom,"custom detail");
    // A one-unit deviation from the old factory is still a user layout.
    auto track_near=djmeta::default_review_grid_layout<4>({151,48,48,48});
    auto detail_near=djmeta::default_review_grid_layout<5>({81,105,105,60,75});
    verify(g_track_grid_layout,load_track_grid_layout,
        "v1|0,1,2,3|151,48,48,48|15|0|0",track_near,"near-legacy track");
    verify(g_detail_grid_layout,load_detail_grid_layout,
        "v1|0,1,2,3,4|81,105,105,60,75|31|0|0",detail_near,"near-legacy detail");
    for(const char* bad: {"","v2|future","v1|broken",
                         "v1|0,0,2,3|150,48,48,48|15|0|0",
                         "v1|0,1,2,3|150,48,48,48|0|0|0"})
        verify(g_track_grid_layout,load_track_grid_layout,bad,track_default,"invalid track");
    for(const char* bad: {"","v2|future","v1|broken",
                         "v1|0,1,2,3,3|80,105,105,60,75|31|0|0",
                         "v1|0,1,2,3,4|80,105,105,60,75|31|5|0"})
        verify(g_detail_grid_layout,load_detail_grid_layout,bad,detail_default,"invalid detail");
}
#endif

void store_candidate_track_grid_layout(const djmeta::ReviewGridLayout<4>& layout) {
    const auto text=djmeta::serialize_review_grid_layout(layout);
    if(text.empty()) throw std::invalid_argument("Invalid browser track layout.");
    if(std::string_view(g_candidate_track_grid.get().c_str())!=text)
        g_candidate_track_grid.set(text.c_str());
}
void store_candidate_detail_grid_layout(const djmeta::ReviewGridLayout<5>& layout) {
    const auto text=djmeta::serialize_review_grid_layout(layout);
    if(text.empty()) throw std::invalid_argument("Invalid browser detail layout.");
    if(std::string_view(g_candidate_detail_grid.get().c_str())!=text)
        g_candidate_detail_grid.set(text.c_str());
}
void store_track_grid_layout(const djmeta::ReviewGridLayout<4>& layout) {
    const auto text = djmeta::serialize_review_grid_layout(layout);
    if (text.empty()) throw std::invalid_argument("Invalid track grid layout.");
    if(std::string_view(g_track_grid_layout.get().c_str())!=text)
        g_track_grid_layout.set(text.c_str());
}
void store_detail_grid_layout(const djmeta::ReviewGridLayout<5>& layout) {
    const auto text = djmeta::serialize_review_grid_layout(layout);
    if (text.empty()) throw std::invalid_argument("Invalid detail grid layout.");
    if(std::string_view(g_detail_grid_layout.get().c_str())!=text)
        g_detail_grid_layout.set(text.c_str());
}

} // namespace djmeta_foobar

namespace djmeta_foobar {
bool has_saved_online_detail_grid_layout() {
    const auto raw=g_online_detail_grid.get();
    return !std::string_view(raw.c_str()).empty();
}
djmeta::ReviewGridLayout<4> load_online_detail_grid_layout() {
    const auto raw=g_online_detail_grid.get();
    return djmeta::parse_review_grid_layout(
        std::string_view(raw.c_str()),
        djmeta::default_review_grid_layout<4>({155,130,175,90}));
}
void store_online_detail_grid_layout(const djmeta::ReviewGridLayout<4>& layout) {
    const auto encoded=djmeta::serialize_review_grid_layout(layout);
    if(encoded.empty())
        throw std::invalid_argument("Invalid online detail grid layout.");
    if(std::string_view(g_online_detail_grid.get().c_str())!=encoded)
        g_online_detail_grid.set(encoded.c_str());
}
} // namespace djmeta_foobar

namespace djmeta_foobar {
djmeta::ReviewGridLayout<8> default_precision_track_grid_layout() {
    return djmeta::default_review_grid_layout<8>({48,160,80,74,108,108,108,120});
}
djmeta::ReviewGridLayout<8> load_precision_track_grid_layout() {
    const auto raw=g_precision_track_grid.get();
    auto result=djmeta::parse_review_grid_layout(
        std::string_view(raw.c_str()),default_precision_track_grid_layout());
    // A corrupted or foreign hidden-column profile cannot suppress evidence.
    result.visible_mask=255u;
    return result;
}
void store_precision_track_grid_layout(const djmeta::ReviewGridLayout<8>& layout) {
    if(layout.visible_mask!=255u)
        throw std::invalid_argument("Precision CUE evidence columns must remain available.");
    const auto encoded=djmeta::serialize_review_grid_layout(layout);
    if(encoded.empty()) throw std::invalid_argument("Invalid Precision CUE track layout.");
    const auto before=g_precision_track_grid.get();
    if(std::string_view(before.c_str())!=encoded)
        g_precision_track_grid.set(encoded.c_str());
}
} // namespace djmeta_foobar
