#pragma once

#include "djmeta/table_layout.h"
#include "djmeta/review_grid_layout.h"
#include "djmeta/preview_window_geometry.h"
#include "djmeta/workspace_defaults.h"
#include "djmeta/named_route_profiles.h"
#include "djmeta/online_match.h"
#include <optional>

namespace djmeta_foobar {

// foobar-native profile configuration, not external JSON/registry.
// Profile-local foobar settings. Persist window restore geometry (position,
// normal size and maximize state), never music metadata or batch approvals;
// logical 96-DPI units.
std::optional<djmeta::PreviewWindowPlacement> load_batch_preview_window_placement();
void store_batch_preview_window_placement(djmeta::PreviewWindowPlacement value);
std::optional<djmeta::PreviewWindowSize> load_batch_preview_window_size();
void store_batch_preview_window_size(djmeta::PreviewWindowSize size);

// Profile-local, signed logical 96-DPI pane divider displacement. Only
// geometry is persisted; no source selection or approval state.
// Display preference only: never a per-track review decision or approval.
bool load_review_pending_only();
void store_review_pending_only(bool pending_only);

int load_review_split_offset();
void store_review_split_offset(int logical_offset);

// foobar-profile-local named templates; never a saved approval or writer right.
std::vector<djmeta::NamedRouteProfile> load_named_routes();
void store_named_routes(const std::vector<djmeta::NamedRouteProfile>& profiles);

// Only visual defaults for NEW studio windows; never search or write permission.
djmeta::WorkspaceDefaults load_workspace_defaults();
void store_workspace_defaults(const djmeta::WorkspaceDefaults& settings);

// Profile-local presentation tie-breaker for independently matched sources.
// Never initiates requests, overrides conflict evidence, or authorizes writes.
djmeta::online::ProviderPreferences load_online_provider_preferences();
void store_online_provider_preferences(const djmeta::online::ProviderPreferences& settings);

// Remember only the user's preferred date target choice (0..7). No selected
// provider values, per-track decisions or authorization is persisted.
int load_online_date_target_preference();
void store_online_date_target_preference(int choice);

djmeta::BatchTableLayout load_batch_table_layout();
void store_batch_table_layout(const djmeta::BatchTableLayout& layout);

// Separate foobar cfg variables; file-grid layouts remain backward compatible.
djmeta::ReviewGridLayout<4> default_track_grid_layout();
djmeta::ReviewGridLayout<5> default_detail_grid_layout();
djmeta::ReviewGridLayout<4> load_track_grid_layout();
djmeta::ReviewGridLayout<5> load_detail_grid_layout();
void store_track_grid_layout(const djmeta::ReviewGridLayout<4>& layout);
void store_detail_grid_layout(const djmeta::ReviewGridLayout<5>& layout);
#ifdef MMS_DIALOG_DISPATCH_QA
void run_native_review_grid_settings_original_qa();
#endif
// Browser layouts never borrow local rule-review widths or reset on track changes.
djmeta::ReviewGridLayout<4> load_candidate_track_grid_layout();
djmeta::ReviewGridLayout<5> load_candidate_detail_grid_layout();
void store_candidate_track_grid_layout(const djmeta::ReviewGridLayout<4>& layout);
void store_candidate_detail_grid_layout(const djmeta::ReviewGridLayout<5>& layout);
// Dedicated lower online detail-pane widths/order, independent of the main grid.
bool has_saved_online_detail_grid_layout();
djmeta::ReviewGridLayout<4> load_online_detail_grid_layout();
void store_online_detail_grid_layout(const djmeta::ReviewGridLayout<4>& layout);

// Precision CUE has an independent visual-only profile setting. All eight
// evidence columns remain available; no review/album/consent data is saved.
djmeta::ReviewGridLayout<8> default_precision_track_grid_layout();
djmeta::ReviewGridLayout<8> load_precision_track_grid_layout();
void store_precision_track_grid_layout(const djmeta::ReviewGridLayout<8>& layout);

} // namespace djmeta_foobar
