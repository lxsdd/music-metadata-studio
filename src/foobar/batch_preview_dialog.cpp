#include "stdafx.h"
#include <cwchar>
#include <new>

#include <SDK/coreDarkMode.h>
#include <SDK/modeless_dialog.h>
#include <SDK/threaded_process.h>
#include <SDK/threadsLite.h>

#include "batch_preview_dialog.h"
#include "precision_cue_workspace.h"
#include "host_file_probe.h"
#include "cue_readonly_source.h"
#include "musicbrainz_http.h"
#include "discogs_http.h"
#include "beatport_public_http.h"
#include "readonly_network_request.h"
#include "batch_table_settings.h"
#include "legacy_routing_profiles.h"
#include "djmeta/named_route_profiles.h"
#include "native_preview_controls.h"
#include "native_route_postimage.h"
#include "field_evidence_receipt.h"
#include "normalization_review_receipt.h"
#include "original_tag_receipt.h"
#include "session_preview_history.h"
#include "review_grid_controls.h"
#include "metadata_adapter.h"
#include "resource.h"
#ifdef MMS_DIALOG_DISPATCH_QA
#include "menu_settings.h"
#endif
#include "workspace_help_dialog.h"
#include "routing_preview.h"
#include "rules_runtime.h"
#include "titleformat_planner.h"

#include "djmeta/batch_preview.h"
#include "djmeta/file_action_intent.h"
#include "djmeta/metadata_diff.h"
#include "djmeta/online_intake.h"
#include "djmeta/online_query_prefill.h"
#include "djmeta/cue_manual_preview.h"
#include "djmeta/musicbrainz_provider.h"
#include "djmeta/musicbrainz_search_review.h"
#include "djmeta/musicbrainz_physical_review.h"
#include "djmeta/musicbrainz_batch_review.h"
#include "djmeta/discogs_batch_review.h"
#include "djmeta/physical_album_batch_scope.h"
#include "djmeta/online_field_staging.h"
#include "djmeta/online_physical_postimage.h"
#include "djmeta/online_field_ui_selection.h"
#include "djmeta/discogs_provider.h"
#include "djmeta/cue_release_review.h"
#include "djmeta/cue_musicbrainz_release_gate.h"
#include "djmeta/cue_review_postimage.h"
#include "djmeta/embedded_cue_sdk_postimage.h"
#include "djmeta/cue_original_inventory.h"
#include "djmeta/beatport_manual_intake.h"
#include "djmeta/beatport_public_page.h"
#include "djmeta/beatport_public_html.h"
#include "djmeta/crates_browser_bridge.h"
#include "djmeta/crates_visible_intake.h"
#include "djmeta/crates_visible_release.h"
#include "djmeta/beatport_release_review.h"
#include "djmeta/discogs_release_review.h"
#include "djmeta/native_candidate_labels.h"
#include "djmeta/discogs_search_hints.h"
#include "djmeta/cue_online_bridge.h"
#include "djmeta/cue_reference_locator.h"
#include "djmeta/cue_physical_selection_audit.h"
#include "djmeta/cue_raw_route_impact.h"
#include "djmeta/cue_inspection_queue.h"
#include "djmeta/cue_file_navigation.h"
#include "djmeta/physical_selection.h"
#include "djmeta/physical_sdk_postimage.h"
#if defined(MMS_ENABLE_PHYSICAL_WRITES)
#include "../writer/physical_tag_writer.h"
#include "external_cue_write_controller.h"
#include "djmeta/physical_write_confirmation.h"
#endif
#include "djmeta/review_decisions.h"
#include "djmeta/review_confirmation.h"
#include "djmeta/correction_rule_draft.h"
#include "djmeta/workflow_preview_audit.h"
#include "djmeta/workflow_file_action_audit.h"
#include "djmeta/review_physical_postimage.h"
#include "djmeta/unified_review_batch_preflight.h"
#include "djmeta/review_display.h"
#include "djmeta/track_review.h"
#include "djmeta/title_version_review.h"
#include "djmeta/table_layout.h"
#include "djmeta/staging.h"
#include "djmeta/rules_snapshot.h"

#include <commctrl.h>
#include <shellapi.h>

#include <algorithm>
#include <array>
#include <filesystem>
#include <functional>
#ifdef MMS_DIALOG_DISPATCH_QA
#include <source_location>
#include <fstream>
#include <future>
#endif
#include <atomic>
#include <cstdint>
#include <stop_token>
#include <charconv>
#include <limits>
#include <memory>
#include <optional>
#include <map>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>
#include <tuple>
#include <vector>

namespace djmeta_foobar {
namespace {

struct PreviewEntry {
    metadb_handle_ptr handle;
    djmeta::MetadataDocument staged;
    djmeta::BatchPreviewInputRow input; // raw name is LOCAL-only; online naming stays in the advisory overlay
    std::string input_fingerprint;
    std::string route_expression; // per-row foobar titleformat for review recomputation
    djmeta::FileAction file_action=djmeta::FileAction::Move; // preview intent only
    bool file_action_explicitly_staged=false; // default Move is NOT user sidecar consent
    std::string observed_physical_key; // actual host-reported file ID, not a path guess
    std::string observed_source_guard; // read-only file version evidence
    std::string source_probe_detail;   // only shown as a preview diagnostic
    std::string raw_target_probe_detail; // never represents foobar's final FileOps destination
};

// Only the LAST read-only local review/route action is reversible. We keep
// sparse previous rows, never foobar writes, provider credentials or a
// persisted approval. Very large bulk actions discard undo to bound memory.
struct PreviewUndoFrame {
    enum class Kind { Review, Route };
    Kind kind=Kind::Review;
    std::map<std::size_t,PreviewEntry> previous_entries;
    std::map<std::size_t,std::vector<djmeta::ReviewDecision>> previous_decisions;
    RoutePreviewChoice previous_choice;
};
constexpr std::size_t kMaxPreviewUndoSources=4096;

// Pure data captured on the main foobar UI thread before starting a single
// official Discogs GET. The network worker never reads foobar SDK handles,
// local music files, CUE carriers, or native dialog HWND controls.
struct PendingDiscogsContext {
    enum class Kind { Search, Release, MasterYear };
    Kind kind=Kind::Search;
    std::size_t source_index=0;
    std::uint64_t context_version=0;
    bool cue_mode=false;
    std::string cue_before;
    djmeta::MetadataDocument originals;
    std::uint64_t release_id=0;
    NativeBrowserCandidateKey selected_release_key{}; // exact pending UI provenance
    std::uint64_t master_id=0; // versions are candidates only
    std::uint64_t master_page=1;
    std::uint64_t result_page=1;
    std::string result_first_path; // verified official page-one strategy
    std::string plan_identity;
    std::string strategy;
    std::size_t attempt_index=0;
    std::size_t total=1;
};

struct PendingMusicBrainzContext {
    enum class Kind { Search, Release };
    Kind operation=Kind::Search;
    std::size_t source_index=0;
    std::uint64_t context_version=0;
    djmeta::online::musicbrainz::SearchKind kind =
        djmeta::online::musicbrainz::SearchKind::Recording;
    bool cue_mode=false;
    std::string cue_before;
    std::string local_title;
    std::string local_artist;
    djmeta::MetadataDocument originals;
    std::string strategy;
    std::string plan_identity; // source+query+kind of this clicked stage
    std::size_t attempt_index=0;
    std::size_t total=1;
    std::string release_mbid;
    NativeBrowserCandidateKey selected_release_key{}; // exact pending UI provenance
    // Explicit browser URL identities, never arbitrary network URLs.
    std::string exact_recording_mbid;
    bool direct_release=false;
    // Search pagination is an explicit click, never an automatic scan.
    std::size_t page=1;
    std::string page_one_path;
};

struct PendingBeatportPageContext {
    std::size_t source_index=0;
    std::uint64_t context_version=0;
    std::string url;
    djmeta::MetadataDocument originals;
    std::int64_t duration_ms=-1;
};
// One finished SDK callback may be retained by the UI owner while its
// synchronous source check runs. The worker/global slot is not duplicated.
struct ExternalCueTargetJob;
struct DeferredCueTargetCompletion {
    std::shared_ptr<ExternalCueTargetJob> job;
    std::uint64_t generation;
    std::uint64_t context_version;
    bool host_aborted;
};
constexpr UINT kDeferredCueTargetDoneMessage=WM_APP+0x352;
struct PreviewState {
    HWND dialog = nullptr;
    HWND help_tooltips = nullptr; // Native tooltip HWND lives/dies with dialog.
    std::wstring auto_search_text;
    djmeta::online::musicbrainz::RecordingSearchPlan search_plan;
    std::string search_plan_identity;
    std::size_t search_attempt_index = 0;
    // Failed/cancelled HTTPS must not consume the next strategy.
    bool musicbrainz_has_published_attempt=false;
    std::size_t musicbrainz_published_attempt_index=0;
    bool last_musicbrainz_stage_empty=false;
    // Last successfully published official search page, source- and
    // strategy-bound. Retain one selected source's original evidence only.
    std::string musicbrainz_page_one_path;
    std::string musicbrainz_page_identity;
    std::string musicbrainz_page_strategy;
    std::size_t musicbrainz_result_page=0;
    std::size_t musicbrainz_page_attempt_total=0;
    bool musicbrainz_more_pages=false;
    bool musicbrainz_page_cue_mode=false;
    std::string musicbrainz_page_cue_before;
    djmeta::MetadataDocument musicbrainz_page_originals;
    std::wstring search_attempt_notice;
    std::size_t auto_search_track = (std::numeric_limits<std::size_t>::max)();
    bool modeless_registered = false;
    NativeQueryKeyboardState query_keyboard;
    NativeQueryKeyboardState rule_browser_keyboard;
    NativeQueryKeyboardState rule_draft_keyboard;
    std::uint64_t workspace_generation = 0;
    std::uint64_t workflow_revision = 0; // Rebuilt route/review or CUE evidence supersedes an audit.
    std::uint64_t file_scope_presentation_revision = 0;
    std::uint64_t workflow_hint_presentation_revision = 0;
    bool stale = false;
    bool retired = false; // HWND teardown is terminal even while a dispatch lease survives.
#if defined(MMS_ENABLE_PHYSICAL_WRITES)
    // Shared with the SDK completion; survives modeless window destruction.
    std::shared_ptr<std::atomic_bool> physical_write_pending =
        std::make_shared<std::atomic_bool>(false);
#endif
    bool checking_snapshot = false;
    bool provider_completion_deferred=false;
    bool provider_completion_active=false;
    bool cue_completion_posted=false;
    std::optional<DeferredCueTargetCompletion> deferred_cue_completion;
    int validation_tab=-1; // original native tab during a synchronous source check
    bool refreshing = false;
    // Display-only cache of the last full File-plan gate. Selection notifications
    // must not rerun the whole-batch audit; dispatch always recomputes it.
    bool file_preview_gate_ready = false;
    bool file_preview_visible_scope_valid = false;
    int initial_client_width = 0;
    int initial_client_height = 0;
    int active_dpi = 96;
    int initial_list_bottom = 0;
    int initial_window_width = 0;
    int initial_window_height = 0;
    int initial_window_left = 0;
    int initial_window_top = 0;
    // WM_SIZE tracks maximization before minimize/hide. GetWindowPlacement
    // does not retain WPF_RESTORETOMAXIMIZED reliably in its flags member.
    bool last_nonminimized_maximized=false;
    RECT last_normal_screen_bounds{};
    bool has_last_normal_screen_bounds=false;
    std::vector<NativePreviewResizeChild> resize_controls;
    int review_split_offset_96 = 0;
    int split_drag_start_x = 0;
    int split_drag_start_offset_96 = 0;
    bool split_dragging = false;
    std::vector<PreviewEntry> entries;
    djmeta::CueInspectionQueue cue_inspections; // session-only CUE audit
    std::size_t next_cue_cursor=0; // original captured source ordinal
    std::optional<PreviewUndoFrame> last_preview_undo;
    djmeta::BatchPreviewTable table;
    RoutePreviewChoice current_choice;
    std::optional<djmeta::NamedRouteProfile> selected_route_template;
    djmeta::RulesTextSnapshot captured_rules;
    std::wstring cell_buffer;
    fb2k::CCoreDarkModeHooks dark;
    bool precision_page_visible = false;
    std::vector<HWND> precision_hidden_controls;
    // Explicit, session-only review surface in the existing File plan tab.
    bool plan_review_visible=false;
    bool receipt_modal_active=false; // only the owned Help/Refresh prompt
    int receipt_modal_tab=-1; // captured native tab for nested selection veto
    bool rule_report_visible=false;
    struct DetachedRuleEditor {
        djmeta::Rule baseline;
        bool imported=false;
        std::uint64_t generation=0,revision=0,context=0;
        std::size_t source=0;
        std::optional<std::string> validated_replacement;
    };
    std::optional<DetachedRuleEditor> rule_editor;
    bool rule_editor_busy=false;
    struct RuleBrowser {
        NativeRuleInventoryFilter filter=NativeRuleInventoryFilter::All;
        std::wstring query;
        std::vector<std::string> ids;
        std::uint64_t generation=0,revision=0,context=0;
        bool applied=false;
    };
    std::optional<RuleBrowser> rule_browser;
    bool rule_browser_busy=false;
    HWND plan_review=nullptr;
    std::vector<HWND> plan_review_hidden_controls;
    HWND list = nullptr;
    HWND metadata_list = nullptr;
    HWND metadata_track_list = nullptr;
    HWND musicbrainz_details = nullptr;
    HWND musicbrainz_details_label = nullptr;
    HWND metadata_filter = nullptr;
    HWND metadata_track_filter = nullptr;
    std::string track_name_query;
    HWND metadata_scope = nullptr;
    HWND tabs = nullptr;
    HWND history_list = nullptr;
    SessionPreviewHistory preview_history;
    PreviewHistoryFilter history_filter=PreviewHistoryFilter::All;
    PreviewHistorySourceQuery history_source_query;
    std::vector<std::size_t> history_view_order;
    std::vector<std::size_t> history_visible_sequences;
    bool show_metadata = true;
    bool show_candidate = false; // third tab, never a write path
    bool cue_inspection_mode = false; // exact CUE source view, no online proposal
    struct CueReturnIdentity {
        std::size_t source_index=0;
        std::string physical_key;
        std::string source_guard;
        bool operator==(const CueReturnIdentity&) const = default;
    };
    std::optional<CueReturnIdentity> cue_return; // transient, reset on batch refresh
    bool cue_candidate_comparison_mode = false; // evidence-only CUE field diff
    // Qualified exact-edition CUE fields can be previewed ONLY in memory
    // from a selected detail row; never physical, never a writer.
    std::optional<djmeta::online::CuePostimageReviewSnapshot> cue_postimage_snapshot;
    std::size_t cue_postimage_source=(std::numeric_limits<std::size_t>::max)();
    bool cue_postimage_discogs=false;
    // Exact CUE byte postimage and selected row IDs for continuous, modeless
    // read-only review. Neither value authorizes an SDK or filesystem write.
    std::optional<djmeta::CueValuePostimage> cue_value_preview;
    std::vector<std::size_t> cue_value_preview_indices;
    bool musicbrainz_live_view = false; // only set from successful official HTTPS
    bool musicbrainz_release_loaded = false;
    djmeta::online::musicbrainz::SearchKind musicbrainz_kind =
        djmeta::online::musicbrainz::SearchKind::Recording;
    std::vector<djmeta::online::musicbrainz::SearchCandidate> musicbrainz_results;
    std::shared_ptr<ReadOnlyNetworkJob> musicbrainz_request;
    std::optional<PendingMusicBrainzContext> musicbrainz_context;
    std::shared_ptr<ReadOnlyNetworkJob> discogs_request;
    std::optional<PendingDiscogsContext> discogs_context;
    std::shared_ptr<ReadOnlyNetworkJob> beatport_public_request;
    std::optional<PendingBeatportPageContext> beatport_public_context;
    bool online_close_requested=false;
    bool online_user_cancel_requested=false; // UI-only, never a write authorization
    ReadOnlyContextVersion online_context_version;
    std::shared_ptr<std::stop_source> cue_target_job; // UI-only cancellation/identity
    // Profile preferences are captured once, alongside the initial provider.
    // Priorities are advisory; exclusions only remove preview eligibility.
    // Neither changes the current approvals or authorizes writes.
    djmeta::online::ProviderPreferences provider_preferences;
    bool discogs_provider_selected = false; // visible runtime-only source selector
    bool beatport_offline_selected = false; // no approved Beatport API transport
    bool discogs_live_view = false; // last response, never inferred from combo
    bool discogs_search_was_cue = false;
    std::vector<djmeta::online::discogs::SearchHit> discogs_results;
    std::uint64_t discogs_master_id=0,discogs_master_page=0,
                  discogs_master_pages=0;
    std::uint64_t discogs_result_page=0,discogs_result_pages=0;
    std::string discogs_result_first_path;
    std::string discogs_result_identity;
    std::string discogs_result_strategy;
    std::size_t discogs_result_attempt_index=0,discogs_result_attempt_total=0;
    std::optional<djmeta::online::ReleaseEdition> discogs_direct_edition;
    // The only online field selections eligible for a detached preview:
    // exact, API-verified Discogs EDITION and a qualified PHYSICAL file.
    // Never enables a generic writer or virtual-CUE carrier.
    std::optional<djmeta::online::ReleaseEdition> online_physical_edition;
    std::optional<djmeta::online::OnlineFieldReviewSnapshot> online_field_snapshot;
    std::optional<djmeta::online::OnlineFieldStagedPreview> online_field_preview;
    // Host Title-Formatting evaluated twice against detached original and
    // selected online tags. Advisory raw paths only, never FileOps authority.
    bool online_raw_route_valid=false;
    std::string online_raw_route_before, online_raw_route_after;
    std::optional<JointRawTargetObservation> online_raw_target_observation;
    std::vector<std::size_t> online_included_fields;
    std::map<std::size_t,std::string> online_date_targets;
    std::size_t online_edition_source=(std::numeric_limits<std::size_t>::max)();
    std::vector<std::vector<djmeta::online::FieldReviewRow>> musicbrainz_detail_groups;
    std::string musicbrainz_original_title;
    std::string musicbrainz_original_artist;
    bool show_whitespace = false;
    std::size_t candidate_source_index = (std::numeric_limits<std::size_t>::max)();
    std::vector<djmeta::online::FieldReviewRow> candidate_rows;
    std::vector<std::size_t> candidate_view_order; // independent of normalization rows
    int candidate_sort_column = -1; // API relevance until explicit column click
    bool candidate_sort_descending = false;
    djmeta::ReviewGridLayout<4> track_grid;
    djmeta::ReviewGridLayout<5> detail_grid;
    djmeta::ReviewGridLayout<4> candidate_track_grid;
    djmeta::ReviewGridLayout<5> candidate_detail_grid;
    djmeta::ReviewGridLayout<4> online_detail_grid;
    bool online_detail_has_saved=false;
    bool online_detail_columns_applied=false;
    bool candidate_online_track_columns_active=false;
    bool updating_track_selection = false;
    bool updating_musicbrainz_selection = false;
    bool musicbrainz_browse_columns_active = false;
    bool native_grid_candidate_mode = false; // still tracks layout on File locations
    bool existing_tags_view = false; // raw captured physical tags, never proposals
    std::vector<std::pair<std::wstring,std::wstring>> existing_tag_rows;
    djmeta::MetadataDocument existing_tag_document;
    std::vector<std::size_t> existing_tag_view_order;
    std::string original_tag_query;
    std::size_t existing_tag_source=static_cast<std::size_t>(-1);
    std::size_t selected_track_index = 0;
    std::size_t focused_track_index = (std::numeric_limits<std::size_t>::max)();
    djmeta::MetadataFocus metadata_focus = djmeta::MetadataFocus::Music;
    bool review_pending_only = false; // Native profile display choice, never approval.
    djmeta::TrackDiscovery track_discovery = djmeta::TrackDiscovery::All;
    std::vector<djmeta::TrackReviewSummary> track_summaries;
    std::vector<std::size_t> track_view_order;
    // Basename order is immutable until Refresh, even when review counts change.
    // Cache ascending and descending separately to keep stable equal-name ties.
    std::vector<std::size_t> cached_name_order_ascending;
    std::vector<std::size_t> cached_name_order_descending;
    std::vector<djmeta::MetadataDiffRow> focused_metadata_rows;
    std::vector<djmeta::AnalysisResult> analyses;
    std::vector<std::vector<djmeta::ReviewDecision>> review_decisions;
    std::size_t next_issue_cursor=0; // underlying source order
    std::vector<djmeta::MetadataDiffRow> metadata_rows;
    djmeta::TrackDiffIndex metadata_row_index; // built once per snapshot
    std::vector<std::size_t> metadata_view_order;
    // Headers are display-only; they have no proposal identity.
    std::vector<int> metadata_view_group;
    std::array<bool,3> review_group_expanded{false,false,false};
    std::array<std::size_t,3> review_group_counts{};
    std::vector<std::string> source_labels;
    std::vector<std::string> cached_track_sort_labels;
    std::vector<std::wstring> cached_track_names;
    djmeta::BatchTableLayout layout = djmeta::default_batch_table_layout();
    // Visible ListView item index -> underlying input row identity.
    std::vector<std::size_t> view_order;
    djmeta::BatchLocationQueue location_queue=djmeta::BatchLocationQueue::All;
};

// Owned only by foobar's main UI thread. g_pending_state protects the rare
// CreateDialogParamW failure before WM_INITDIALOG takes ownership.
HWND g_workspace = nullptr;
std::uint64_t g_workspace_generation = 0;
std::shared_ptr<PreviewState> g_pending_state;
// The HWND owns one reference. Active UI dispatches take a scoped lease;
// forced nested destruction retires the HWND immediately, not their data.
std::shared_ptr<PreviewState> g_workspace_owner;
#ifdef MMS_DIALOG_DISPATCH_QA
bool g_qa_destroy_during_source_check=false;
bool g_qa_rebuild_during_undo_check=false;
bool g_qa_rebuild_during_online_field_check=false;
bool g_qa_destroy_during_online_check=false;
std::function<void(PreviewState&)> g_qa_provider_completion_hook;
bool g_qa_destroy_during_cue_completion=false;
bool g_qa_cue_retirement_observed=false;
#endif
// One native CUE target worker across workspace generations; retired windows
// request stop, but cannot open a second worker before the old one completes.
std::shared_ptr<std::stop_source> g_cue_target_job;

bool online_context_current(const PreviewState& state,std::uint64_t version) noexcept {
    return !state.retired && !state.stale && !state.refreshing &&
        state.online_context_version.matches(version) &&
        (!state.provider_completion_active ||
         (!state.discogs_request && !state.musicbrainz_request && !state.beatport_public_request));
}
void require_online_context_current(const PreviewState& state,std::uint64_t version) {
    if(!online_context_current(state,version))
        throw std::runtime_error("Online or CUE source context changed; discard the old result.");
}

// Retire the captured review before any model or page transition. Never
// cache this receipt as a plan/approval, or carry it over a Refresh.
void hide_plan_review(PreviewState& state) {
    if(!state.plan_review_visible) return;
    state.plan_review_visible=false;
    const bool was_rule_report=state.rule_report_visible;
    state.rule_report_visible=false;
    state.rule_editor.reset();
    state.rule_browser.reset();
    state.rule_browser_keyboard={};
    state.rule_draft_keyboard={};
    if(IsWindow(state.dialog)) {
        for(const int browser_id:{IDC_RULE_BROWSER_FILTER_LABEL,IDC_RULE_BROWSER_FILTER,
                IDC_RULE_BROWSER_QUERY_LABEL,IDC_RULE_BROWSER_QUERY,IDC_RULE_BROWSER_SEARCH,
                IDC_RULE_BROWSER_LIST,IDC_RULE_BROWSER_DETAIL})
            ShowWindow(GetDlgItem(state.dialog,browser_id),SW_HIDE);
        ListView_DeleteAllItems(GetDlgItem(state.dialog,IDC_RULE_BROWSER_LIST));
        SetDlgItemTextW(state.dialog,IDC_RULE_BROWSER_QUERY,L"");
        SetDlgItemTextW(state.dialog,IDC_RULE_BROWSER_DETAIL,L"");
        for(const int editor_id:{IDC_RULE_DRAFT_REPLACEMENT_LABEL,IDC_RULE_DRAFT_REPLACEMENT,
                IDC_RULE_DRAFT_PREVIEW,IDC_RULE_DRAFT_RESET,IDC_RULE_DRAFT_COPY})
            ShowWindow(GetDlgItem(state.dialog,editor_id),SW_HIDE);
        SetDlgItemTextW(state.dialog,IDC_RULE_DRAFT_REPLACEMENT,L"");
    }
    auto controls=std::move(state.plan_review_hidden_controls);
    state.plan_review_hidden_controls.clear();
    if(IsWindow(state.plan_review)) {
        ShowWindow(state.plan_review,SW_HIDE);
        SetWindowTextW(state.plan_review,L"");
    }
    for(const HWND control:controls)
        if(IsWindow(control)) ShowWindow(control,SW_SHOW);
    if(IsWindow(state.dialog)) {
        SetDlgItemTextW(state.dialog,IDC_BATCH_AUDIT,L"Audit batch");
        if(was_rule_report)
            ShowWindow(GetDlgItem(state.dialog,IDC_BATCH_AUDIT),SW_HIDE);
    }
}

// Edited search context cancels pending results without ever joining on UI.
void invalidate_online_request(PreviewState& state) {
    hide_plan_review(state);
    state.online_context_version.invalidate();
    if(state.cue_target_job) state.cue_target_job->request_stop();
    state.cue_postimage_snapshot.reset();
    state.cue_value_preview.reset();
    state.cue_value_preview_indices.clear();
    state.online_raw_route_valid=false;
    state.online_raw_route_before.clear();
    state.online_raw_route_after.clear();
    state.online_raw_target_observation.reset();
    state.cue_postimage_source=(std::numeric_limits<std::size_t>::max)();
    // Any provider/track/query change discards prior edition evidence.

    if(state.discogs_request)
        request_readonly_network_stop(*state.discogs_request);
    if(state.musicbrainz_request)
        request_readonly_network_stop(*state.musicbrainz_request);
    if(state.beatport_public_request)
        request_readonly_network_stop(*state.beatport_public_request);
}

// External CUE files may appear as top-level physical handles in foobar. They
// are not audio-file tag targets. Never trust subsong == 0 alone here.
bool is_external_cue_locator(std::string_view path) {
    if (path.size() < 4) return false;
    auto tail = path.substr(path.size() - 4);
    const char last[] = {'.', 'c', 'u', 'e'};
    for (std::size_t i = 0; i < 4; ++i) {
        const char c = tail[i] >= 'A' && tail[i] <= 'Z'
            ? static_cast<char>(tail[i] - 'A' + 'a') : tail[i];
        if (c != last[i]) return false;
    }
    return true;
}

std::wstring from_utf8(std::string_view text) {
    if (text.empty()) return {};
    if (text.size() > static_cast<std::size_t>((std::numeric_limits<int>::max)()))
        throw std::invalid_argument("Preview text is too long.");
    const int length = static_cast<int>(text.size());
    const int count = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS,
                                          text.data(), length, nullptr, 0);
    if (count <= 0) return L"[Invalid UTF-8]";
    std::wstring out(static_cast<std::size_t>(count), L'\0');
    if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS,
                            text.data(), length, out.data(), count) != count)
        return L"[Invalid UTF-8]";
    return out;
}

std::string to_utf8(std::wstring_view text) {
    if (text.empty()) return {};
    if (text.size() > static_cast<std::size_t>((std::numeric_limits<int>::max)()))
        throw std::invalid_argument("Preview input is too long.");
    const int size = static_cast<int>(text.size());
    const int bytes = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS,
        text.data(), size, nullptr, 0, nullptr, nullptr);
    if (bytes <= 0) throw std::invalid_argument("Invalid Unicode in preview input.");
    std::string out(static_cast<std::size_t>(bytes), '\0');
    if (WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS,
        text.data(), size, out.data(), bytes, nullptr, nullptr) != bytes)
        throw std::runtime_error("Unicode conversion failed.");
    return out;
}

#ifdef MMS_DIALOG_DISPATCH_QA
bool g_qa_fail_manual_clipboard_capture=false;
#endif

std::string read_manual_clipboard_text(HWND dialog, SIZE_T max_bytes=131074) {
    if (!native_open_clipboard_bounded(dialog))
        throw std::runtime_error("Cannot open clipboard; retry the explicit action.");
    struct CloseClipboardGuard {
        ~CloseClipboardGuard() { CloseClipboard(); }
    } closer;
    HANDLE value = GetClipboardData(CF_UNICODETEXT);
    if (!value)
        throw std::invalid_argument(
            "Copy a plain-text candidate first. Clipboard has no Unicode text.");
    const SIZE_T bytes = GlobalSize(value);
    if (!bytes || bytes > max_bytes || bytes % sizeof(wchar_t) != 0)
        throw std::invalid_argument("Clipboard candidate exceeds size limit.");
    std::wstring captured;
    {
        const wchar_t* text = static_cast<const wchar_t*>(GlobalLock(value));
        if (!text) throw std::runtime_error("Cannot read clipboard text.");
        struct UnlockClipboardText {
            HANDLE value;
            ~UnlockClipboardText() { GlobalUnlock(value); }
        } unlock{value};
        const std::size_t max_chars = bytes / sizeof(wchar_t);
        std::size_t length = 0;
        while (length < max_chars && text[length] != L'\0') ++length;
        if (length == max_chars)
            throw std::invalid_argument("Clipboard text is not null-terminated.");
#ifdef MMS_DIALOG_DISPATCH_QA
        // Deterministic failure at the actual owning-copy boundary, only in
        // the disposable original-host QA build. Never fail production reads.
        if(g_qa_fail_manual_clipboard_capture) throw std::bad_alloc{};
#endif
        captured.assign(text, length);
    } // Release borrowed storage before Unicode conversion or any exception.
    return to_utf8(captured);
}

std::wstring read_control(HWND window, int id) {
    const HWND child = GetDlgItem(window, id);
    if (!child) throw std::runtime_error("Missing batch editor field.");
    const int count = GetWindowTextLengthW(child);
    if (count < 0 || count > 16384)
        throw std::invalid_argument("Preview field exceeds 16,384 characters.");
    std::wstring out(static_cast<std::size_t>(count) + 1, L'\0');
    const int read = GetWindowTextW(child, out.data(), count + 1);
    out.resize(static_cast<std::size_t>(read));
    return out;
}

bool valid_user_text(std::wstring_view text) {
    if (text.empty()) return false;
    for (wchar_t ch : text) if (ch < 0x20 || ch == 0x7f) return false;
    return true;
}

djmeta::FileAction read_file_action(HWND dialog) {
    switch(SendDlgItemMessageW(dialog,IDC_BATCH_FILE_ACTION,CB_GETCURSEL,0,0)) {
    case 0: return djmeta::FileAction::Move;
    case 1: return djmeta::FileAction::Copy;
    case 2: return djmeta::FileAction::Rename;
    case 3: return djmeta::FileAction::None;
    default: throw std::invalid_argument("Select a file action for the preview.");
    }
}

RoutePreviewChoice read_choice(HWND window) {
    const std::wstring name = read_control(window, IDC_BATCH_PROFILE_PICKER);
    const std::wstring root = read_control(window, IDC_BATCH_DESTINATION);
    const std::wstring script = read_control(window, IDC_BATCH_PATTERN);
    if (!valid_user_text(name) || !valid_user_text(root) ||
        !valid_user_text(script))
        throw std::invalid_argument(
            "Profile, destination and naming expression are required and "
            "must not contain control characters.");
    return {to_utf8(name), to_utf8(root), to_utf8(script)};
}

void load_profile(HWND window,int index) {
    auto* state=reinterpret_cast<PreviewState*>(GetWindowLongPtrW(window,GWLP_USERDATA));
    if(state) state->selected_route_template.reset();
    EnableWindow(GetDlgItem(window,IDC_BATCH_PROFILE_RENAME),FALSE);
    if(index<0) return;
    if(static_cast<std::size_t>(index)<legacy_move_route_count) {
        const auto& p=legacy_move_routes[index];
        SetDlgItemTextW(window,IDC_BATCH_DESTINATION,from_utf8(p.destination_root).c_str());
        SetDlgItemTextW(window,IDC_BATCH_PATTERN,from_utf8(p.foobar_titleformat).c_str());
        return;
    }
    const auto saved=load_named_routes();
    // Another settings surface may have reordered or removed templates
    // since this native picker was built. Never reinterpret its old row.
    const auto name=to_utf8(read_control(window,IDC_BATCH_PROFILE_PICKER));
    const auto found=std::find_if(saved.begin(),saved.end(),[&](const auto& p) {
        return p.name==name;
    });
    if(found==saved.end()) throw std::invalid_argument("Saved route selection changed; select a current template again.");
    if(state) state->selected_route_template=*found;
    EnableWindow(GetDlgItem(window,IDC_BATCH_PROFILE_RENAME),state?TRUE:FALSE);
    SetDlgItemTextW(window,IDC_BATCH_DESTINATION,from_utf8(found->destination_root).c_str());
    SetDlgItemTextW(window,IDC_BATCH_PATTERN,from_utf8(found->titleformat_expression).c_str());
}

void rebuild_route_picker(HWND window,std::wstring_view name) {
    const auto saved=load_named_routes();
    if(auto* state=reinterpret_cast<PreviewState*>(GetWindowLongPtrW(window,GWLP_USERDATA)))
        state->selected_route_template.reset();
    EnableWindow(GetDlgItem(window,IDC_BATCH_PROFILE_RENAME),FALSE);
    const auto combo=GetDlgItem(window,IDC_BATCH_PROFILE_PICKER);
    SendMessageW(combo,CB_RESETCONTENT,0,0);
    for(const auto& p:legacy_move_routes) {
        const auto wide=from_utf8(p.name);
        SendMessageW(combo,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(wide.c_str()));
    }
    for(const auto& p:saved) {
        const auto wide=from_utf8(p.name);
        SendMessageW(combo,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(wide.c_str()));
    }
    SetWindowTextW(combo,std::wstring(name).c_str());
}

void save_route_template(HWND window) {
    const auto choice=read_choice(window);
    const djmeta::NamedRouteProfile requested{
        choice.display_name,choice.destination_root,choice.titleformat_expression};
    if(!djmeta::named_route_valid(requested))
        throw std::invalid_argument(
            "A named route requires a unique non-preset name, valid destination "
            "and native Title Formatting expression.");
    auto saved=load_named_routes();
    const auto found=std::find_if(saved.begin(),saved.end(),[&](const auto& p) {
        return djmeta::route_name_equal(p.name,requested.name);
    });
    if(found!=saved.end() && *found==requested) {
        SetDlgItemTextW(window,IDC_BATCH_HINT,
            L"Profile already saved. No changes or file operations.");
        return;
    }
    const bool overwrite=found!=saved.end();
    if(overwrite) {
        if(MessageBoxW(window,
            L"Replace the saved named route with these settings? This affects "
            L"future RAW previews only; no files are changed.",
            L"Replace named route",MB_YESNO|MB_ICONWARNING|MB_DEFBUTTON2)!=IDYES) return;
        const auto current=read_choice(window);
        if(current.display_name!=choice.display_name ||
           current.destination_root!=choice.destination_root ||
           current.titleformat_expression!=choice.titleformat_expression ||
           load_named_routes()!=saved)
            throw std::invalid_argument("Named route changed during confirmation.");
    }
    if(!djmeta::upsert_named_route(saved,requested,overwrite)) return;
    store_named_routes(saved);
    rebuild_route_picker(window,from_utf8(requested.name));
    SetDlgItemTextW(window,IDC_BATCH_HINT,
        L"Named route saved to this foobar profile. Preview again for current "
        L"RAW targets; final FileOps/CUE approval remains unavailable.");
}

void rename_route_template(HWND window,PreviewState& state) {
    if(!state.selected_route_template)
        throw std::invalid_argument("Select a saved custom route, then edit its name before Rename.");
    const auto name=to_utf8(read_control(window,IDC_BATCH_PROFILE_PICKER));
    const auto before=load_named_routes();
    const auto renamed=djmeta::plan_named_route_rename(before,*state.selected_route_template,name);
    if(renamed==before) {
        SetDlgItemTextW(window,IDC_BATCH_HINT,L"Profile name unchanged. No settings or batch changes.");
        return;
    }
    store_named_routes(renamed);
    rebuild_route_picker(window,from_utf8(name));
    SetDlgItemTextW(window,IDC_BATCH_HINT,
        L"Named route renamed. Saved destination and expression preserved; current batch unchanged. Preview again to use the renamed template.");
}

void delete_route_template(HWND window) {
    const auto name=to_utf8(read_control(window,IDC_BATCH_PROFILE_PICKER));
    auto saved=load_named_routes();
    if(std::none_of(saved.begin(),saved.end(),[&](const auto& p) {
        return djmeta::route_name_equal(p.name,name);
    })) throw std::invalid_argument(
        "Select a saved custom route. Built-in presets cannot be deleted.");
    if(MessageBoxW(window,
        L"Delete this saved route from your foobar profile? "
        L"Current previews and files remain unchanged.",
        L"Delete named route",MB_YESNO|MB_ICONWARNING|MB_DEFBUTTON2)!=IDYES) return;
    if(load_named_routes()!=saved ||
       to_utf8(read_control(window,IDC_BATCH_PROFILE_PICKER))!=name)
        throw std::invalid_argument("Named route changed during confirmation.");
    if(!djmeta::erase_named_route(saved,name))
        throw std::invalid_argument("Saved route disappeared.");
    store_named_routes(saved);
    rebuild_route_picker(window,from_utf8(name));
    SetDlgItemTextW(window,IDC_BATCH_HINT,
        L"Saved route deleted. Current RAW preview and all source files unchanged.");
}


void copy_named_route_templates(HWND window) {
    const auto saved=load_named_routes();
    if(saved.empty()) {
        SetDlgItemTextW(window,IDC_BATCH_HINT,
            L"No custom profiles to copy. Built-in presets are never exported.");
        return;
    }
    const auto transfer=djmeta::export_named_routes_transfer(saved);
    native_copy_audit_text_to_clipboard(window,from_utf8(transfer));
    SetDlgItemTextW(window,IDC_BATCH_HINT,
        L"Copied custom route templates to Windows clipboard (including "
        L"destination roots). No source, CUE, tags or files changed.");
}

void paste_named_route_templates(HWND window) {
    const SIZE_T max_bytes=2*(131072+
        djmeta::named_route_transfer_prefix.size()+1);
    const auto clipboard=read_manual_clipboard_text(window,max_bytes);
    const auto incoming=djmeta::parse_named_routes_transfer(clipboard);
    if(!incoming || incoming->empty())
        throw std::invalid_argument(
            "Clipboard has no valid MMS-NAMED-ROUTES/1 custom templates.");
    const auto before=load_named_routes();
    const auto selected=read_control(window,IDC_BATCH_PROFILE_PICKER);
    const auto plan=djmeta::plan_named_routes_import(before,*incoming);
    if(!plan.changed()) {
        SetDlgItemTextW(window,IDC_BATCH_HINT,
            L"All imported templates already match; no settings changed.");
        return;
    }
    std::wstring question=
        L"Import "+std::to_wstring(plan.added)+L" new and replace "+
        std::to_wstring(plan.replaced)+L" existing named route(s)?\n\n"
        L"Replacements affect future previews only. Clipboard templates "
        L"may contain local destination paths. Built-in presets and "
        L"current RAW plans remain unchanged. No files are moved or written.";
    if(MessageBoxW(window,question.c_str(),L"Import named routes",
        MB_YESNO|MB_ICONWARNING|MB_DEFBUTTON2)!=IDYES) return;
    if(load_named_routes()!=before ||
       read_control(window,IDC_BATCH_PROFILE_PICKER)!=selected)
        throw std::invalid_argument(
            "Named route settings changed during import confirmation.");
    store_named_routes(plan.merged);
    rebuild_route_picker(window,selected);
    SetDlgItemTextW(window,IDC_BATCH_HINT,
        L"Imported templates to this foobar profile. Select a template "
        L"and Preview again; FileOps/CUE approval remains unavailable.");
}

void verify_rules_snapshot(const djmeta::RulesTextSnapshot& captured) {
    // One shared-rule file read per whole-batch checkpoint, never one
    // read per track in the 54k-item host library.
    const auto current = load_rules_text();
    djmeta::require_rules_snapshot(captured, current.json, current.source_label);
}

void verify_snapshot(const PreviewEntry& entry) {
    // Own the minimal witness across the host callback. A nested Refresh
    // can replace the entry vector even while the workspace itself lives.
    const auto handle=entry.handle;
    const auto fingerprint=entry.input_fingerprint;
    const auto info = handle->get_info_ref();
    const auto latest = metadata_from_file_info(info->info());
    if (djmeta::fingerprint(latest) != fingerprint)
        throw std::runtime_error(
            "Metadata changed since this preview was created. "
            "Close and reopen Prepare Tracks.");
}

void reset_raw_target_observation(PreviewEntry& entry) {
    entry.input.raw_target_presence = djmeta::RawTargetPresence::NotInspected;
    entry.input.raw_target_physical_key.clear();
    entry.input.raw_target_guard.clear();
    entry.input.raw_target_host_canonical.clear();
    entry.raw_target_probe_detail.clear();
    // This flag is reserved for the actual host-resolved, post-sanitization
    // destination. A raw file probe must never set it.
    entry.input.filesystem_target_checked = false;
}

// A live overview of the entire captured selection, not just the focused
// proposal or the currently sorted FileOps row. No SDK writer is reachable.
std::vector<std::size_t> captured_cue_carriers(const PreviewState& state) {
    std::vector<std::size_t> rows;
    for(std::size_t i=0;i<state.entries.size();++i)
        if(is_external_cue_locator(state.entries[i].input.source_path))
            rows.push_back(i);
    return rows;
}

// Resolve ONLY explicitly marked, currently visible mastergrid rows. The
// projection is immutable source-index based; neither focus nor a hidden row
// silently expands the Precision CUE scope.
std::vector<std::size_t> marked_precision_cue_sources(
    const PreviewState& state, bool require_find = true) {
    if(state.stale || state.refreshing || !state.metadata_track_list ||
       (require_find && !state.show_candidate))
        throw std::invalid_argument("Precision CUE requires a current Find selection.");
    std::vector<std::size_t> result;
    std::set<std::size_t> unique_sources;
    std::set<std::string> unique_physical_keys;
    int row=-1;
    while((row=ListView_GetNextItem(
               state.metadata_track_list,row,LVNI_SELECTED))>=0) {
        const auto view=static_cast<std::size_t>(row);
        if(view>=state.track_view_order.size())
            throw std::invalid_argument("Precision CUE selection mapping expired.");
        const auto source=state.track_view_order[view];
        if(source>=state.entries.size() || !unique_sources.insert(source).second)
            throw std::invalid_argument("Precision CUE source identity is ambiguous.");
        const auto& entry=state.entries[source];
        const auto& path=entry.input.source_path;
        const bool mp3=path.size()>=4 &&
            path[path.size()-4]=='.' &&
            (path[path.size()-3]=='m'||path[path.size()-3]=='M') &&
            (path[path.size()-2]=='p'||path[path.size()-2]=='P') &&
            path[path.size()-1]=='3';
        if(!entry.handle || !entry.input.physical_source_qualified ||
           entry.handle->get_subsong_index()!=0 ||
           is_external_cue_locator(path) || !mp3 ||
           entry.observed_physical_key.empty() ||
           entry.observed_source_guard.empty() ||
           !unique_physical_keys.insert(entry.observed_physical_key).second)
            throw std::invalid_argument(
                "Precision CUE selection contains an unqualified, duplicate or virtual MP3.");
        result.push_back(source);
        if(result.size()>8)
            throw std::invalid_argument("Precision CUE accepts at most eight marked MP3s.");
    }
    if(result.empty())
        throw std::invalid_argument("Mark 1-8 physical MP3s in the visible source grid.");
    return result;
}

// The validation routine deliberately ignores a nested request while an
// SDK source probe is active. Its callers must not interpret that early
// return as a successful fresh check.
constexpr wchar_t kSourceValidationPending[]=L"BLOCKED: Source validation still running; retry.";

NativeUnifiedPreviewDecision current_unified_preview_decision(
    const PreviewState& state,std::size_t selected_count);

// Display admission uses the same fresh, in-memory joint plan/rules audit
// as dispatch, after the bounded visible mark check. No physical I/O probe.
NativeUnifiedPreviewDecision marked_precision_cue_decision(const PreviewState& state) {
    if(state.checking_snapshot) return {false,kSourceValidationPending};
    try {
        const auto sources=marked_precision_cue_sources(state);
        return current_unified_preview_decision(state,sources.size());
    } catch(const std::exception& error) {
        return {false,L"BLOCKED: "+from_utf8(error.what())};
    } catch(...) {
        return {false,L"BLOCKED: Precision CUE selection unavailable; refresh."};
    }
}

bool marked_precision_cue_ready(const PreviewState& state) {
    return marked_precision_cue_decision(state).preview_allowed;
}

// Publish only after a complete native selection projection, never during
// its intermediate owner-data notifications. Dispatch still checks afresh.
NativeUnifiedPreviewDecision publish_marked_precision_cue_gate(PreviewState& state) {
    const auto gate=marked_precision_cue_decision(state);
    if(state.dialog)
        EnableWindow(GetDlgItem(state.dialog,IDC_METADATA_GENERATE_CUE),
            gate.preview_allowed ? TRUE : FALSE);
    return gate;
}
// Resolve the exact native selection, not merely an old visible ordinal.
std::optional<std::size_t> selected_file_navigation_source(const PreviewState& state) {
    if(!state.list || state.show_metadata || state.stale || state.refreshing ||
       ListView_GetSelectedCount(state.list)!=1) return std::nullopt;
    const int selected=ListView_GetNextItem(state.list,-1,LVNI_SELECTED);
    if(selected<0 || static_cast<std::size_t>(selected)>=state.view_order.size())
        return std::nullopt;
    const auto source=state.view_order[static_cast<std::size_t>(selected)];
    const auto exact=native_verified_physical_source_row(
        state.list,state.view_order,source,state.entries.size());
    if(!exact || *exact!=selected) return std::nullopt;
    return source;
}

// Resolve a single highlighted physical File locations row against current
// CUE FILE receipts. Sorted/filtered ListView positions are never source IDs.
// This is display/navigation only and never authorizes an operation.
std::vector<djmeta::CueRelatedCarrier> related_cues_for_selected_file(
    const PreviewState& state) {
    if(state.cue_inspections.plan.size()!=state.entries.size()) return {};
    const auto source=selected_file_navigation_source(state);
    if(!source) return {};
    const auto& entry=state.entries[*source];
    if(!entry.input.physical_source_qualified ||
       entry.handle->get_subsong_index()!=0 ||
       is_external_cue_locator(entry.input.source_path))
        return {};
    return djmeta::related_inspected_cue_carriers(
        state.cue_inspections,captured_cue_carriers(state),*source);
}

// Presentation can publish blocked states as well as ready ones.
// A newer presentation of the same surface supersedes even an identical
// workflow revision (for example a nested mark-only notification).
struct NativeWorkflowPresentationFence {
    std::shared_ptr<PreviewState> lease;
    const PreviewState& state;
    const HWND dialog;
    const std::uint64_t generation,workflow,sequence;
    const std::uint64_t& live_sequence;
    const decltype(std::declval<PreviewState>().online_context_version.current()) context;
    const std::size_t source;
    const bool stale,refreshing,checking,metadata,candidate,existing;
    NativeWorkflowPresentationFence(PreviewState& owner,std::uint64_t& counter)
        : lease(g_workspace_owner),state(owner),dialog(owner.dialog),
          generation(owner.workspace_generation),workflow(owner.workflow_revision),
          sequence(++counter),live_sequence(counter),context(owner.online_context_version.current()),
          source(owner.selected_track_index),stale(owner.stale),refreshing(owner.refreshing),
          checking(owner.checking_snapshot),metadata(owner.show_metadata),
          candidate(owner.show_candidate),existing(owner.existing_tags_view) {}
    bool current() const noexcept {
        return lease.get()==&state && g_workspace_owner==lease && !state.retired &&
            IsWindow(dialog) && g_workspace==dialog && g_workspace_generation==generation &&
            GetWindowLongPtrW(dialog,GWLP_USERDATA)==reinterpret_cast<LONG_PTR>(&state) &&
            state.workflow_revision==workflow && live_sequence==sequence &&
            state.online_context_version.matches(context) && state.selected_track_index==source &&
            state.stale==stale && state.refreshing==refreshing && state.checking_snapshot==checking &&
            state.show_metadata==metadata && state.show_candidate==candidate &&
            state.existing_tags_view==existing;
    }
};

void update_file_preview_scope_controls(PreviewState& state) {
    if(!state.dialog || !state.tabs || !state.list) return;
    const NativeWorkflowPresentationFence fence(state,state.file_scope_presentation_revision);
    if(!fence.current()) return;
    const auto tab=TabCtrl_GetCurSel(state.tabs);
    if(!fence.current()) return;
    const bool all=state.file_preview_gate_ready && !state.show_metadata &&
        !state.checking_snapshot &&
        native_route_preview_snapshot_ready(state.stale,state.refreshing,tab) &&
        !state.entries.empty() && state.entries.size()<=100000;
    const int displayed=ListView_GetItemCount(state.list);
    if(!fence.current()) return;
    const bool visible=all && state.file_preview_visible_scope_valid &&
        displayed>0 && static_cast<std::size_t>(displayed)==state.view_order.size();
    const auto marked=static_cast<std::size_t>(ListView_GetSelectedCount(state.list));
    if(!fence.current()) return;
    EnableWindow(GetDlgItem(fence.dialog,IDC_BATCH_APPLY_SELECTED),
        visible && marked>0 && marked<=state.view_order.size() ? TRUE : FALSE);
    if(!fence.current()) return;
    EnableWindow(GetDlgItem(fence.dialog,IDC_BATCH_APPLY_VISIBLE),visible ? TRUE : FALSE);
    if(!fence.current()) return;
    EnableWindow(GetDlgItem(fence.dialog,IDC_BATCH_APPLY_ALL),all ? TRUE : FALSE);
    if(!fence.current() || tab!=2 || state.show_metadata) return;
    // Keep the audit hint intact. Project only the counts used by the
    // buttons, without walking the batch on every owner-data notification.
    wchar_t guide[160]{};
    const wchar_t* message=L"3. File plan: preview unavailable. Check the status below.";
    if(all) {
        if(visible && marked<=state.view_order.size()) {
            swprintf_s(guide,160,
                L"3. File plan: %zu selected, %zu visible, %zu hidden. All includes hidden tracks.",
                marked,state.view_order.size(),state.entries.size()-state.view_order.size());
            message=guide;
        } else if(displayed==0 && state.view_order.empty()) {
            swprintf_s(guide,160,
                L"3. File plan: no matches. Change the filter or preview all %zu tracks.",
                state.entries.size());
            message=guide;
        } else {
            message=L"3. File plan: check the filtered list. Only the full batch can be previewed.";
        }
    }
    if(fence.current()) SetDlgItemTextW(fence.dialog,IDC_BATCH_GUIDE,message);
}

void publish_file_preview_gate(PreviewState& state,bool allowed) {
    state.file_preview_gate_ready=allowed;
    state.file_preview_visible_scope_valid=false;
    if(allowed && !state.view_order.empty()) {
        try {
            (void)native_route_preview_source_ids(NativeRoutePreviewScope::Visible,
                state.entries.size(),state.view_order,{});
            state.file_preview_visible_scope_valid=true;
        } catch(...) {
            // An invalid visible projection must not enable selected/visible
            // actions. All still denotes the independently captured batch.
        }
    }
    update_file_preview_scope_controls(state);
}

// One compact blocked-state presentation for both parent pages.
std::wstring joint_preview_blocked_hint(const NativeUnifiedPreviewDecision& gate) {
    return gate.reason+L" No writes.";
}

void update_workflow_audit_hint(PreviewState& state) {
    if(!state.dialog || state.show_metadata) return;
    const NativeWorkflowPresentationFence fence(state,state.workflow_hint_presentation_revision);
    if(!fence.current()) return;
    const auto gate=current_unified_preview_decision(
        state,state.entries.size());
    if(!fence.current()) return;
    publish_file_preview_gate(state,gate.preview_allowed);
    if(!fence.current()) return;
    if(!gate.preview_allowed) {
        const auto blocked=joint_preview_blocked_hint(gate);
        SetDlgItemTextW(state.dialog,IDC_BATCH_HINT,
            native_workspace_display_hint(state.stale,blocked.c_str()));
        return;
    }
    const auto audit=djmeta::audit_workflow_preview(
        state.table,state.analyses,state.review_decisions);
    // Keep the 18-DLU footer short. Audit batch / Copy audit retain the
    // complete per-track and per-action ledger, including filtered rows.
    std::wstring hint=L"File plan: "+std::to_wstring(state.view_order.size())+
        L"/"+std::to_wstring(state.table.rows.size())+L" visible; "+
        std::to_wstring(audit.tracks_with_pending)+L" tracks pending; "+
        std::to_wstring(audit.raw_collision_tracks)+L" collisions. ";
    const auto cue_ids=captured_cue_carriers(state);
    if(!cue_ids.empty()) {
        if(state.cue_inspections.plan.size()!=state.entries.size()) {
            hint+=L"CUE queue unavailable. ";
        } else {
            const auto counts=state.cue_inspections.counts(cue_ids);
            hint+=L"CUE attention "+std::to_wstring(
                counts.missing+counts.stale+counts.blocked)+L"/"+
                std::to_wstring(cue_ids.size())+L". ";
        }
    }
    hint+=gate.reason+L" Audit batch: all tracks. No writes.";
    SetDlgItemTextW(state.dialog,IDC_BATCH_HINT,
        native_workspace_display_hint(state.stale,hint.c_str()));
}

std::vector<djmeta::BatchPreviewInputRow> current_batch_route_inputs(
    const PreviewState& state) {
    std::vector<djmeta::BatchPreviewInputRow> inputs;
    inputs.reserve(state.entries.size());
    // File Locations must disclose the accepted local + selected exact
    // Discogs fields in the SAME raw collision table, not silently show only
    // the local normalizer naming candidate. The complete edition remains
    // an advisory route overlay: no host-resolved target or CUE approval.
    for (std::size_t index=0;index<state.entries.size();++index) {
        inputs.push_back(native_joint_route_queue_input(
            state.entries[index].input,
            state.online_field_snapshot.has_value(),
            state.online_edition_source,index,
            state.online_included_fields.size(),
            state.online_raw_route_valid,state.online_raw_route_after,
            state.entries[index].observed_physical_key,
            state.entries[index].observed_source_guard,
            state.online_raw_target_observation));
    }
    return inputs;
}

std::vector<djmeta::CueQueuePlanRow> current_cue_plan_rows(
    const PreviewState& state,
    const std::vector<djmeta::BatchPreviewInputRow>& inputs) {
    if(inputs.size()!=state.entries.size() ||
       inputs.size()!=state.table.rows.size())
        throw std::invalid_argument("CUE_QUEUE_PLAN_SHAPE_STALE");
    std::vector<djmeta::CueQueuePlanRow> rows;
    rows.reserve(inputs.size());
    for(std::size_t i=0;i<inputs.size();++i) {
        const auto& source=state.entries[i];
        const auto& input=inputs[i];
        rows.push_back({source.observed_physical_key,
            source.observed_source_guard,input.destination_root,
            input.raw_relative_path,source.file_action,
            source.file_action_explicitly_staged,
            input.physical_source_qualified,
            input.semantic_proposals_pending,
            state.table.rows[i].has_raw_target_collision});
    }
    return rows;
}

bool is_cue_location_queue(djmeta::BatchLocationQueue filter) {
    return filter==djmeta::BatchLocationQueue::CueAll ||
           filter==djmeta::BatchLocationQueue::CueAttention ||
           filter==djmeta::BatchLocationQueue::CueRawOnly ||
           filter==djmeta::BatchLocationQueue::CueOriginalKept;
}

// The full route update and a fresh CUE receipt share exactly one native
// view projection. Receipt publication does not recalculate the raw table
// or observe a new plan epoch: only the visible subset has changed.
void refresh_file_location_projection(PreviewState& state,
    const std::vector<djmeta::BatchPreviewInputRow>& inputs) {
    // Preserve underlying identities, NOT virtual screen positions, when
    // a sort or user override causes displayed rows to change order.
    std::set<std::size_t> selected_entries;
    if (state.list) {
        int view_row = -1;
        while ((view_row = ListView_GetNextItem(state.list, view_row, LVNI_SELECTED)) >= 0) {
            const auto index = static_cast<std::size_t>(view_row);
            if (index < state.view_order.size())
                selected_entries.insert(state.view_order[index]);
        }
    }

    const auto sorted=djmeta::sort_batch_table_view(
        inputs, state.table, state.layout.sort_column, state.layout.sort_descending);
    if(is_cue_location_queue(state.location_queue)) {
        state.view_order=djmeta::filter_cue_queue_view(
            state.cue_inspections,captured_cue_carriers(state),
            sorted,state.location_queue);
    } else if(state.location_queue==djmeta::BatchLocationQueue::FileActionBlocked ||
       state.location_queue==djmeta::BatchLocationQueue::FileActionRawOnly ||
       state.location_queue==djmeta::BatchLocationQueue::FileActionSkipped) {
        // A stage queue is based on the SAME complete-batch review and route
        // evidence as Audit/Copy issues, not on visible rows or UI labels.
        const auto review=djmeta::audit_workflow_preview(
            state.table,state.analyses,state.review_decisions);
        std::vector<djmeta::FileAction> actions;
        actions.reserve(state.entries.size());
        for(const auto& entry:state.entries) actions.push_back(entry.file_action);
        const auto ledger=djmeta::audit_workflow_file_actions(
            state.table,inputs,actions,review);
        state.view_order=djmeta::filter_workflow_file_action_view(
            ledger,sorted,state.location_queue);
    } else {
        state.view_order=djmeta::filter_batch_location_view(
            state.table,sorted,state.location_queue);
    }

    if (state.list) {
        native_set_location_ownerdata_count(state.list,state.view_order.size());
        // Owner-data selections are VIEW positions; never let hidden rows
        // inherit a stale selection after a filter or sort.
        ListView_SetItemState(state.list, -1, 0, LVIS_SELECTED);
        if (!selected_entries.empty()) {
            for (std::size_t i = 0; i < state.view_order.size(); ++i)
                if (selected_entries.count(state.view_order[i]))
                    ListView_SetItemState(state.list, static_cast<int>(i),
                        LVIS_SELECTED, LVIS_SELECTED);
        }
        InvalidateRect(state.list, nullptr, FALSE);
    }
}

void update_table(PreviewState& state) {
    ++state.workflow_revision;
    hide_plan_review(state);
    // Invalidate the display cache before owner-data notifications remap rows.
    state.file_preview_gate_ready=false;
    state.file_preview_visible_scope_valid=false;
    update_file_preview_scope_controls(state);
    const auto inputs=current_batch_route_inputs(state);
    state.table = djmeta::describe_batch_preview(inputs);
    const auto previous_cue_epoch=state.cue_inspections.epoch;
    state.cue_inspections.observe(current_cue_plan_rows(state,inputs));
    if(state.cue_target_job && state.cue_inspections.epoch!=previous_cue_epoch)
        state.cue_target_job->request_stop();
    refresh_file_location_projection(state,inputs);
    update_workflow_audit_hint(state);
}

void refresh_published_cue_location_projection(PreviewState& state) {
    if(!is_cue_location_queue(state.location_queue)) return;
    state.file_preview_gate_ready=false;
    state.file_preview_visible_scope_valid=false;
    update_file_preview_scope_controls(state);
    refresh_file_location_projection(state,current_batch_route_inputs(state));
}

const char* issue_status_text(std::string_view issue) {
    if (issue == "PHYSICAL_SOURCE_UNQUALIFIED") return "Physical source: REVIEW";
    if (issue == "TARGET_EXPRESSION_EMPTY") return "Empty target: REVIEW";
    if (issue == "UNSAFE_RAW_DESTINATION_ROOT") return "Destination root: unsafe";
    if (issue == "UNSAFE_RAW_RELATIVE_TARGET") return "Raw target: unsafe";
    if (issue == "DUPLICATE_RAW_TARGET") return "Duplicate raw target";
    if (issue == "RAW_TARGET_CASE_OR_SEPARATOR_COLLISION")
        return "Possible Windows target collision";
    if (issue == "RAW_TARGET_ALIASES_SOURCE") return "Raw target: source alias";
    if (issue == "RAW_TARGET_IS_BATCH_SOURCE") return "Raw target: batch source";
    if (issue == "RAW_TARGET_SHARED_PHYSICAL_ID") return "Raw targets: same file";
    if (issue == "RAW_TARGET_SHARED_HOST_CANONICAL")
        return "Raw targets: same host path";
    if (issue == "RAW_TARGET_HOST_CANONICAL_UNQUALIFIED")
        return "Raw host target: unqualified";
    if (issue == "RAW_TARGET_EXISTS") return "Raw candidate exists";
    if (issue == "RAW_TARGET_OBSERVATION_CONTRADICTORY")
        return "Raw target: inconsistent observation";
    if (issue == "RAW_TARGET_PROBE_UNQUALIFIED") return "Raw target: unqualified";
    if (issue == "UNAPPROVED_METADATA_PROPOSALS") return "Metadata: REVIEW";
    if (issue == "CUE_DEPENDENCIES_UNCHECKED") return "Final CUE links: not checked";
    if (issue == "FILESYSTEM_TARGET_UNCHECKED") return "Final target: not checked";
    return "Other safety finding";
}

djmeta::WorkflowFileActionAudit current_file_action_audit(
    const PreviewState& state,const djmeta::WorkflowPreviewAudit& review) {
    const auto inputs=current_batch_route_inputs(state);
    const auto recomputed=djmeta::describe_batch_preview(inputs);
    if(recomputed.rows.size()!=state.table.rows.size() ||
       recomputed.raw_collision_items!=state.table.raw_collision_items ||
       recomputed.unqualified_rows!=state.table.unqualified_rows)
        throw std::invalid_argument("File action audit: route snapshot stale.");
    for(std::size_t i=0;i<recomputed.rows.size();++i) {
        if(recomputed.rows[i].issues!=state.table.rows[i].issues ||
           recomputed.rows[i].raw_destination!=state.table.rows[i].raw_destination ||
           recomputed.rows[i].raw_target_presence!=state.table.rows[i].raw_target_presence ||
           recomputed.rows[i].has_raw_target_collision!=state.table.rows[i].has_raw_target_collision)
            throw std::invalid_argument("File action audit: route evidence changed.");
    }
    std::vector<djmeta::FileAction> actions;
    actions.reserve(state.entries.size());
    for(const auto& entry:state.entries) actions.push_back(entry.file_action);
    return djmeta::audit_workflow_file_actions(
        state.table,inputs,actions,review);
}

NativeUnifiedPreviewDecision current_unified_preview_decision(
    const PreviewState& state,std::size_t selected_count) {
    if(state.checking_snapshot) return {false,kSourceValidationPending};
    return native_checked_joint_preview_decision(
        !state.stale && !state.refreshing,selected_count,
        [&] { verify_rules_snapshot(state.captured_rules); },
        [&] {
            const auto review=djmeta::audit_workflow_preview(
                state.table,state.analyses,state.review_decisions);
            (void)current_file_action_audit(state,review);
        });
}

std::wstring cue_inspection_summary(const PreviewState& state) {
    if(state.cue_inspections.plan.size()!=state.entries.size())
        return L"CUE inspection queue not initialized.";
    const auto s=state.cue_inspections.counts(captured_cue_carriers(state));
    return L"CUE carriers: "+std::to_wstring(s.total)+
        L"; not inspected "+std::to_wstring(s.missing)+
        L", stale "+std::to_wstring(s.stale)+
        L", blocked "+std::to_wstring(s.blocked)+
        L", RAW-only "+std::to_wstring(s.raw_only)+
        L", original kept "+std::to_wstring(s.kept)+
        L". Literal FILE previews (previous inspection; RAW ONLY): "+
        std::to_wstring(s.literal_changed)+L" changed, "+
        std::to_wstring(s.literal_noop)+L" exact no-op, "+
        std::to_wstring(s.literal_reference_blocked)+L" blocked/not previewed. Literal target graphs (previous inspection; RAW ONLY): "+
        std::to_wstring(s.literal_targets_missing)+L" all missing, "+
        std::to_wstring(s.literal_targets_blocked)+L" findings, "+
        std::to_wstring(s.literal_targets_unchecked)+L" unchecked. No final FILE links qualified.";
}

// Independently bind the exact local staging and its cached raw name to
// the approved physical postimage. Use the same host title formatter as
// the original File locations producer; this does not sanitize a final path.
void verify_local_route_postimage(
    const PreviewEntry& entry,const file_info& original_info,
    const djmeta::PhysicalTagPostimage& reviewed,TitleformatBatchEvaluator& formatter) {
    if(!reviewed.eligible || reviewed.planned!=entry.staged)
        throw std::invalid_argument("Local metadata staging differs from reviewed postimage.");
    if(formatter.evaluate(entry.handle->get_location(),original_info,
           reviewed.planned,entry.route_expression)!=entry.input.raw_relative_path)
        throw std::invalid_argument("Local raw filename differs from reviewed postimage; preview again.");
}

// A detached SDK projection is a second, independent representation of the
// approved tag values. Never alter a live file_info or call an SDK writer.
void verify_audit_sdk_postimage(
    const file_info& original_info,const djmeta::PhysicalTagSourceSnapshot& captured,
    const HostFileObservation& latest,const djmeta::PhysicalTagPostimage& reviewed) {
    file_info_impl detached;
    const auto approvals=djmeta::physical_sdk_changed_field_approvals(
        captured.original,reviewed.planned);
    const auto result=djmeta::project_explicit_physical_sdk_postimage(
        original_info,detached,captured,latest.host_physical_key,
        latest.source_guard,approvals,reviewed,
        [](const file_info& source) { return metadata_from_file_info(source); });
    if(result.status!=(reviewed.changed?djmeta::PhysicalSdkPostimageStatus::Detached:
                                        djmeta::PhysicalSdkPostimageStatus::ExactNoop) ||
       (reviewed.changed && !file_info::g_is_info_equal(original_info,detached)))
        throw std::invalid_argument("Detached SDK postimage differs from reviewed tags or technical information.");
}

// All read-only audit consumers must observe one native workflow revision.
// A CUE/SDK callback can synchronously rebuild the parent or retire its HWND.
struct NativeWorkflowAuditFence {
    std::shared_ptr<PreviewState> lease;
    const PreviewState* owner;
    HWND dialog;
    std::uint64_t generation, revision;
    decltype(std::declval<PreviewState>().online_context_version.current()) context;
    explicit NativeWorkflowAuditFence(const PreviewState& state)
        : lease(g_workspace_owner), owner(&state), dialog(state.dialog),
          generation(state.workspace_generation), revision(state.workflow_revision),
          context(state.online_context_version.current()) {}
    bool current() const noexcept {
        return lease.get()==owner && g_workspace_owner==lease && !owner->retired &&
            !owner->stale && !owner->refreshing && !owner->checking_snapshot &&
            IsWindow(dialog) && g_workspace==dialog && g_workspace_generation==generation &&
            GetWindowLongPtrW(dialog,GWLP_USERDATA)==reinterpret_cast<LONG_PTR>(owner) &&
            owner->workflow_revision==revision && owner->online_context_version.matches(context);
    }
    void require_current() const {
        if(!current()) throw std::invalid_argument("Workflow audit changed during validation; retry.");
    }
};

std::wstring workflow_audit_summary(
    const PreviewState& state,
    std::optional<djmeta::WorkflowOnlineSourceCounts>* verified_online=nullptr) {
    if(verified_online) verified_online->reset();
    const NativeWorkflowAuditFence fence(state);
    fence.require_current();
    std::optional<djmeta::WorkflowOnlineSourceCounts> online_receipt;
    verify_rules_snapshot(state.captured_rules);
    const auto audit=djmeta::audit_workflow_preview(
        state.table,state.analyses,state.review_decisions);
    std::wstring report=L"Captured tracks: "+std::to_wstring(audit.tracks)+
        L"\nLocal normalizer: "+std::to_wstring(audit.normalizer_changed_tracks)+
        L" changed / "+std::to_wstring(audit.normalizer_unchanged_tracks)+
        L" with no staged changes (may still be pending)\nPending tracks: "+
        std::to_wstring(audit.tracks_with_pending)+
        L"; changed and pending: "+
        std::to_wstring(audit.tracks_with_changed_and_pending)+
        L"\nNo proposals: "+std::to_wstring(audit.tracks_without_proposals)+
        L"; resolved no-op/rejected-only: "+
        std::to_wstring(audit.tracks_with_only_noops_or_rejections)+
        L"\nExplicit changed values: "+
        std::to_wstring(audit.explicit_changed_values)+
        L"\nExplicit no-ops: "+std::to_wstring(audit.explicit_noop_values)+
        L"; rejected: "+std::to_wstring(audit.rejected_values)+
        L"\nStill pending: SAFE "+std::to_wstring(audit.pending_safe_values)+
        L", semantic "+std::to_wstring(audit.pending_semantic_values)+
        L" in "+std::to_wstring(audit.tracks_with_pending_semantic)+
        L" tracks\nRaw target collision rows: "+
        std::to_wstring(audit.raw_collision_tracks)+
        L"\nUnqualified FileOps rows: "+
        std::to_wstring(audit.file_plan_blocked_tracks);
    const auto file_actions=current_file_action_audit(state,audit);
    report+=L"\nFile action intentions (not executable): Move "+
        std::to_wstring(file_actions.moves)+L", Copy "+
        std::to_wstring(file_actions.copies)+L", Rename "+
        std::to_wstring(file_actions.renames)+
        L", No file action "+std::to_wstring(file_actions.skips)+
        L"\nFile action ledger: "+std::to_wstring(file_actions.blocked)+
        L" blocked, "+std::to_wstring(file_actions.raw_only)+
        L" RAW ONLY candidates (not final FileOps paths).";
    std::size_t shown=0;
    for(std::size_t i=0;i<file_actions.rows.size() && shown<5;++i) {
        const auto& row=file_actions.rows[i];
        if(!row.blocked) continue;
        if(shown++==0) report+=L"\nFirst blocked file actions:";
        report+=L"\n#"+std::to_wstring(i+1)+L" "+
            from_utf8(djmeta::file_action_label(row.action))+
            L": "+from_utf8(row.reason);
    }
    // Validate EVERY eligible local-only physical row in the actual native
    // Batch audit, not only the currently selected Discogs detail source.
    // All probes are read-only; this audit never freezes a plan or writes tags.
    if(state.entries.size()!=state.analyses.size() ||
       state.entries.size()!=state.review_decisions.size())
        throw std::invalid_argument("Batch audit: review source arrays changed.");
    std::size_t verified_local_sources=0;
    std::size_t verified_local_changes=0;
    std::size_t deferred_nonphysical_sources=0;
    std::size_t verified_local_raw_names=0;
    std::size_t verified_joint_raw_names=0;
    std::size_t sdk_exact_noops=0;
    TitleformatBatchEvaluator audit_formatter;
    for(std::size_t track=0;track<state.entries.size();++track) {
        const auto entry=state.entries[track];
        if(!entry.input.physical_source_qualified ||
           entry.handle->get_subsong_index()!=0 ||
           is_external_cue_locator(entry.input.source_path)) {
            ++deferred_nonphysical_sources;
            continue; // Unqualified/CUE source cannot become a physical postimage.
        }
        if(track==state.online_edition_source &&
           !state.online_included_fields.empty())
            continue; // The mixed local + online branch below validates it.
        verify_snapshot(entry);
        fence.require_current();
        const auto latest=probe_host_file_readonly(entry.input.source_path);
        fence.require_current();
        if(latest.state!=HostFileState::ExistingFile ||
           latest.host_physical_key!=entry.observed_physical_key ||
           latest.source_guard!=entry.observed_source_guard)
            throw std::runtime_error(
                "Batch audit: physical source changed; refresh whole batch.");
        const auto info=entry.handle->get_info_ref();
        fence.require_current();
        const auto current=metadata_from_file_info(info->info());
        djmeta::UnifiedReviewBatchReprobe local;
        local.normalizer.live.captured={
            true,false,entry.observed_physical_key,
            entry.observed_source_guard,current};
        local.normalizer.live.fresh_tags=current;
        local.normalizer.live.live_physical_key=latest.host_physical_key;
        local.normalizer.live.live_source_guard=latest.source_guard;
        local.normalizer.captured_analysis=state.analyses[track];
        local.normalizer.active_ruleset_revision=
            state.analyses[track].ruleset_revision;
        local.normalizer.decisions=state.review_decisions[track];
        const auto post=djmeta::preview_unified_review_physical_tags(local);
        if(!post.physical.eligible)
            throw std::invalid_argument(
                "Batch audit: local physical source postimage unqualified: "+
                post.rejection);
        verify_local_route_postimage(entry,info->info(),post.physical,audit_formatter);
        fence.require_current();
        verify_audit_sdk_postimage(info->info(),local.normalizer.live.captured,latest,post.physical);
        fence.require_current();
        ++verified_local_raw_names;
        if(!post.physical.changed) ++sdk_exact_noops;
        ++verified_local_sources;
        verified_local_changes+=post.physical.explicitly_changed;
    }
    report+=L"\nLocal physical postimages revalidated: "+
        std::to_wstring(verified_local_sources)+
        L"; explicit field differences: "+
        std::to_wstring(verified_local_changes)+
        L"; nonphysical/unqualified sources (no physical proposal): "+
        std::to_wstring(deferred_nonphysical_sources)+
        L". Still read-only; full batch source/target/CUE acceptance separate.";
    if(!state.online_included_fields.empty()) {
        // Audit the selected physical source independently of which tab is
        // visible. A summary of online-only edits is NOT the postimage when
        // the normalizer already has accepted decisions for this source.
        const auto track=state.online_edition_source;
        if(!state.online_field_snapshot || track>=state.entries.size() ||
           track>=state.analyses.size() ||
           track>=state.review_decisions.size())
            throw std::invalid_argument(
                "Batch audit: selected online source evidence is missing.");
        const auto entry=state.entries[track];
        verify_snapshot(entry);
        if(!entry.input.physical_source_qualified ||
           entry.handle->get_subsong_index()!=0 ||
           is_external_cue_locator(entry.input.source_path))
            throw std::invalid_argument(
                "Batch audit: selected online source is not a physical audio file.");
        const auto latest=probe_host_file_readonly(entry.input.source_path);
        if(latest.state!=HostFileState::ExistingFile ||
           latest.host_physical_key!=entry.observed_physical_key ||
           latest.source_guard!=entry.observed_source_guard)
            throw std::runtime_error(
                "Batch audit: selected online physical source changed; refresh.");
        const auto info=entry.handle->get_info_ref();
        fence.require_current();
        const auto current=metadata_from_file_info(info->info());
        djmeta::UnifiedReviewBatchReprobe unified;
        unified.normalizer.live.captured={
            true,false,entry.observed_physical_key,
            entry.observed_source_guard,current};
        unified.normalizer.live.fresh_tags=current;
        unified.normalizer.live.live_physical_key=latest.host_physical_key;
        unified.normalizer.live.live_source_guard=latest.source_guard;
        unified.normalizer.captured_analysis=state.analyses[track];
        unified.normalizer.active_ruleset_revision=
            state.analyses[track].ruleset_revision;
        unified.normalizer.decisions=state.review_decisions[track];
        unified.online_capture=*state.online_field_snapshot;
        unified.selected_online_indices=state.online_included_fields;
        unified.explicit_date_targets=state.online_date_targets;
        djmeta::online::require_online_field_policy(*state.online_field_snapshot,
            state.online_included_fields,state.online_date_targets,state.provider_preferences);
        const auto combined=djmeta::preview_unified_review_physical_tags(unified);
        if(!combined.physical.eligible)
            throw std::invalid_argument(
                "Batch audit: local + Discogs field selection unqualified: "+
                combined.rejection);
        // Keep the local-only row and the provider overlay independent. A
        // valid joint tag projection cannot legitimize a stale local name.
        const auto local= djmeta::preview_explicit_normalizer_physical_tags(
            unified.normalizer.live.captured,current,latest.host_physical_key,
            latest.source_guard,state.analyses[track],
            state.analyses[track].ruleset_revision,state.review_decisions[track]);
        verify_local_route_postimage(entry,info->info(),local,audit_formatter);
        fence.require_current();
        verify_audit_sdk_postimage(info->info(),unified.normalizer.live.captured,
            latest,combined.physical);
        fence.require_current();
        ++verified_local_raw_names;
        if(!combined.physical.changed) ++sdk_exact_noops;
        if(state.online_raw_route_valid) {
            const auto before=audit_formatter.evaluate(entry.handle->get_location(),
                info->info(),current,entry.route_expression);
            const auto after=audit_formatter.evaluate(entry.handle->get_location(),
                info->info(),combined.physical.planned,entry.route_expression);
            fence.require_current();
            if(before!=state.online_raw_route_before ||
               after!=state.online_raw_route_after ||
               before.size()>2048 || after.size()>2048 ||
               !djmeta::raw_destination_root_lexically_safe(entry.input.destination_root) ||
               !djmeta::raw_relative_path_lexically_safe(before) ||
               !djmeta::raw_relative_path_lexically_safe(after))
                throw std::invalid_argument("Joint raw filename differs from reviewed postimage; preview again.");
            ++verified_joint_raw_names;
        }
        if(verified_online)
            online_receipt=djmeta::WorkflowOnlineSourceCounts{
                track,combined.physical.explicitly_changed,
                combined.normalizer_changed_fields,
                combined.online_changed_fields,
                combined.mutually_agreed_fields,
                state.online_included_fields.size(),latest.source_guard};
        report+=L"\nVerified Discogs source #"+std::to_wstring(track+1)+
            L": explicit local field differences "+
            std::to_wstring(combined.normalizer_changed_fields)+
            L", selected online field differences "+
            std::to_wstring(combined.online_changed_fields)+
            L", mutually identical "+
            std::to_wstring(combined.mutually_agreed_fields)+
            L", combined physical field differences "+
            std::to_wstring(combined.physical.explicitly_changed)+
            L". This ONE source has a verified detached postimage; "
            L"the full FileOps/CUE batch remains unqualified."+
            std::wstring(state.online_raw_route_valid
                ? L" Advisory raw filename available."
                : L" Raw filename must be recalculated or is unqualified.");
    } else if(state.online_field_preview) {
        report+=L"\nDiscogs field selection: none. "
                L"Only explicitly accepted local normalization is staged.";
    }
    report+=L"\nRaw name postimages independently rederived: local "+
        std::to_wstring(verified_local_raw_names)+L", joint online "+
        std::to_wstring(verified_joint_raw_names)+
        L". Detached SDK tag checks include "+std::to_wstring(sdk_exact_noops)+
        L" exact no-op sources. Raw names remain advisory, not final FileOps targets.";
    report+=L"\n"+cue_inspection_summary(state);
    std::wstring precision_structured;
    std::vector<StudioCueSourceAuditRow> precision_sources;
    const auto precision_summary=studio_precision_cue_audit_summary(state.dialog,&precision_structured,&precision_sources);
    fence.require_current();
    report+=L"\n"+precision_summary;
    if(!precision_structured.empty()) report+=L"\n"+precision_structured;
    // The full-batch source order is invariant under the list's sort/filter.
    // Review evidence is advisory and never changes FileOps readiness.
    std::optional<std::size_t> previous_source;
    for(const auto& row:precision_sources) {
        if(row.source_index>=state.entries.size() ||
           (previous_source && row.source_index<=*previous_source) || !row.tracks ||
           row.reference_not_provided+row.reference_exact+row.reference_within_one+
               row.reference_review+row.reference_unqualified!=row.tracks)
            throw std::invalid_argument("Precision CUE source ledger changed; preview again.");
        previous_source=row.source_index;
        report+=L"\nPrecision CUE source #"+std::to_wstring(row.source_index+1)+
            L" / disc "+std::to_wstring(row.disc_number)+L": "+
            std::to_wstring(row.tracks)+L" tracks; "+
            (row.review_required?L"REVIEW required":L"read-only evidence")+
            L"; reference not provided "+std::to_wstring(row.reference_not_provided)+
            L", exact frame "+std::to_wstring(row.reference_exact)+
            L", within one frame "+std::to_wstring(row.reference_within_one)+
            L", review "+std::to_wstring(row.reference_review)+
            L", unqualified "+std::to_wstring(row.reference_unqualified)+
            L"; structure review "+std::to_wstring(row.structure_review)+
            L", text review "+std::to_wstring(row.text_review)+
            L". No audio or write qualification.";
    }
    if(state.cue_value_preview)
        report+=L"\nCUE: independent read-only postimage; not a batch write.";
    std::size_t listed=0;
    for(std::size_t i=0;i<state.table.rows.size() && listed<8;++i) {
        const auto& row=state.table.rows[i];
        if(row.issues.empty()) continue;
        const std::string* reason=&row.issues.front();
        for(const auto& issue:row.issues)
            if(issue!="CUE_DEPENDENCIES_UNCHECKED" &&
               issue!="FILESYSTEM_TARGET_UNCHECKED") {
                reason=&issue;break;
            }
        if(listed++==0) report+=L"\n\nFirst unqualified rows (source order):";
        report+=L"\n#"+std::to_wstring(i+1)+L": "+
            from_utf8(issue_status_text(*reason));
    }
    report+=L"\n\nREAD-ONLY AUDIT. SAFE is not implicit approval. "
            L"Raw paths are not sanitized foobar FileOps destinations. "
            L"Source/target/CUE preflight and one final batch confirmation "
            L"are still required. No tags, CUE, audio or files were changed.";
    fence.require_current();
    if(verified_online) *verified_online=std::move(online_receipt);
    return report;
}

// Compare the actual pinned SDK's two filename replacement policies on
// the last component only. This is a local display, not a path renderer.
// Never sanitize a root or a directory, infer extensions, inspect a
// hypothetical destination or feed these strings back into the plan.
struct SdkFilenameVariants {
    bool valid_input=false;
    std::string raw_leaf, parent, classic, modern;
};

SdkFilenameVariants sdk_filename_variants(std::string_view raw) {
    if(raw.empty() || raw.size()>2048 || raw.front()=='/' || raw.front()=='\\' ||
       (raw.size()>=2 && raw[1]==':'))
        return {};
    const auto split=raw.find_last_of("/\\");
    const auto leaf=std::string(raw.substr(split==std::string_view::npos?0:split+1));
    if(leaf.empty() || leaf.size()>512 ||
       (split!=std::string_view::npos &&
        !djmeta::raw_relative_path_lexically_safe(raw.substr(0,split))))
        return {};
    // Allow ordinary illegal leaf punctuation for the SDK comparison,
    // never repair controls, unsafe parents, invalid UTF-8 or device names.
    auto masked=leaf;
    for(auto& ch:masked)
        if(std::string_view("<>:\"|?*").find(ch)!=std::string_view::npos) ch='_';
    if(!djmeta::raw_relative_path_lexically_safe(masked)) return {};
    const auto classic=pfc::io::path::validateFileName(
        pfc::string(leaf.c_str()),false,true,pfc::io::path::charReplaceDefault);
    const auto modern=pfc::io::path::validateFileName(
        pfc::string(leaf.c_str()),false,true,pfc::io::path::charReplaceModern);
    return {true,leaf,
        split==std::string_view::npos?std::string{}:std::string(raw.substr(0,split+1)),
        classic.c_str(),modern.c_str()};
}

bool sdk_variant_leaf_safe(const std::string& value) {
    return djmeta::raw_relative_path_lexically_safe(value) &&
           value.find_first_of("/\\")==std::string::npos;
}

std::wstring sdk_filename_variant_review(std::string_view raw) {
    const auto variants=sdk_filename_variants(raw);
    if(!variants.valid_input) return L"Unavailable: unsafe or oversized raw name.";
    const auto display=[](const std::string& value) {
        return sdk_variant_leaf_safe(value)
            ? from_utf8(value):std::wstring(L"(blocked by lexical guard)");
    };
    return L"Raw filename: "+from_utf8(variants.raw_leaf)+
        L"\n  SDK classic: "+display(variants.classic)+
        L"\n  SDK modern: "+display(variants.modern)+
        (variants.classic==variants.modern?L"\n  Replacement results agree.":
                                           L"\n  Replacement results differ.");
}

std::wstring native_sdk_filename_review(const PreviewState& state) {
    const auto inputs=current_batch_route_inputs(state);
    std::wstring text=L"\n\nSDK filename comparison - ADVISORY ONLY\n"
        L"Actual SDK helpers, preserveExt=true. No extension appended; no directory "
        L"sanitization, final File Operations policy, destination probe or CUE link approval. "
        L"First 8 explicitly staged file actions in source order; local display only.";
    std::size_t active=0, shown=0;
    for(std::size_t i=0;i<inputs.size();++i) {
        const auto& row=state.entries[i];
        if(!row.file_action_explicitly_staged || row.file_action==djmeta::FileAction::None)
            continue;
        ++active;
        if(shown>=8) continue;
        ++shown;
        text+=L"\n#"+std::to_wstring(i+1)+L" "+
            from_utf8(djmeta::file_action_label(row.file_action))+L": "+
            sdk_filename_variant_review(inputs[i].raw_relative_path);
    }
    if(!active) text+=L"\nNo explicitly staged file actions.";
    if(active>shown) text+=L"\nAdditional staged rows not displayed: "+std::to_wstring(active-shown);
    return text;
}

// An explicit local Audit can inspect the literal destinations of these
// two SDK variants. Capture owned inputs before I/O, deduplicate identical
// path/root pairs and recheck the complete sample before displaying it.
// This evidence NEVER enters the real FilePlan, queue or clipboard.
struct SdkTargetSampleRow {
    std::size_t index=0;
    std::string root,raw,source,source_key,source_guard;
    djmeta::FileAction action=djmeta::FileAction::None;
    bool physical=false;
    bool operator==(const SdkTargetSampleRow&) const=default;
};
struct SdkTargetSample {
    std::vector<SdkTargetSampleRow> rows;
    std::set<std::string> batch_source_keys;
    std::size_t active=0;
    bool operator==(const SdkTargetSample&) const=default;
};

SdkTargetSample capture_sdk_target_sample(const PreviewState& state) {
    const auto inputs=current_batch_route_inputs(state);
    SdkTargetSample sample;
    for(std::size_t i=0;i<inputs.size();++i) {
        const auto& row=state.entries[i];
        if(!row.observed_physical_key.empty())
            sample.batch_source_keys.insert(row.observed_physical_key);
        if(!row.file_action_explicitly_staged || row.file_action==djmeta::FileAction::None)
            continue;
        ++sample.active;
        // Capture every staged row for the lexical batch collision audit.
        // Only the first eight will undergo host filesystem observation.
        const auto& input=inputs[i];
        sample.rows.push_back({i,input.destination_root,input.raw_relative_path,
            input.source_path,row.observed_physical_key,row.observed_source_guard,
            row.file_action,input.physical_source_qualified});
    }
    return sample;
}

std::string sdk_literal_target_path(const SdkTargetSampleRow& row,
                                    const SdkFilenameVariants& variants,
                                    const std::string& leaf) {
    if(!row.physical || row.source_key.empty() || row.source_guard.empty() ||
       !variants.valid_input || !sdk_variant_leaf_safe(leaf) ||
       !djmeta::raw_destination_root_lexically_safe(row.root))
        return {};
    const auto relative=variants.parent+leaf;
    if(!djmeta::raw_relative_path_lexically_safe(relative)) return {};
    auto full=row.root;
    if(full.back()!='/' && full.back()!='\\') full+='\\';
    full+=relative;
    if(full.size()>2048) return {};
    std::replace(full.begin(),full.end(),'/','\\');
    return full;
}

// Compare hypothetical SDK paths across the entire captured staged batch.
// No filesystem or CUE evidence is inferred from this lexical grouping.
struct SdkLexicalPathLess {
    bool operator()(const std::wstring& left,const std::wstring& right) const {
        const auto order=CompareStringOrdinal(left.c_str(),-1,right.c_str(),-1,TRUE);
        if(order==0) throw std::runtime_error("SDK lexical path comparison failed.");
        return order==CSTR_LESS_THAN;
    }
};
struct SdkLexicalPolicySummary {
    std::size_t candidates=0,collision_rows=0,collision_groups=0;
    std::vector<std::pair<std::size_t,std::size_t>> examples;
};
std::array<SdkLexicalPolicySummary,2> inspect_sdk_batch_lexical_collisions(
    const SdkTargetSample& sample) {
    struct Group {
        std::size_t first=0,second=0,count=0;
    };
    std::array<std::map<std::wstring,Group,SdkLexicalPathLess>,2> groups;
    std::array<SdkLexicalPolicySummary,2> result;
    for(const auto& row:sample.rows) {
        const auto variants=sdk_filename_variants(row.raw);
        const std::array<std::string,2> names{variants.classic,variants.modern};
        for(std::size_t p=0;p<names.size();++p) {
            const auto candidate=sdk_literal_target_path(row,variants,names[p]);
            if(candidate.empty()) continue;
            const auto key=std::filesystem::path(from_utf8(candidate)).lexically_normal().native();
            auto& group=groups[p][key];
            if(group.count==0) group.first=row.index;
            if(group.count==1) group.second=row.index;
            ++group.count;
            ++result[p].candidates;
        }
    }
    for(std::size_t p=0;p<groups.size();++p) {
        auto& summary=result[p];
        for(const auto& [key,group]:groups[p]) {
            if(group.count<2) continue;
            ++summary.collision_groups;
            summary.collision_rows+=group.count;
            if(summary.examples.size()<8)
                summary.examples.emplace_back(group.first,group.second);
        }
    }
    return result;
}
std::wstring sdk_batch_lexical_collision_review(const SdkTargetSample& sample) {
    const auto summaries=inspect_sdk_batch_lexical_collisions(sample);
    std::wstring text=L"\n\nSDK full staged-batch lexical collision review - ADVISORY ONLY\n"
        L"Case-insensitive literal path groups under each separate SDK policy; "
        L"not final FileOps, filesystem alias detection, permission or execution evidence.";
    for(std::size_t p=0;p<summaries.size();++p) {
        const auto& summary=summaries[p];
        text+=p==0?L"\nSDK classic lexical: ":L"\nSDK modern lexical: ";
        text+=std::to_wstring(summary.candidates)+L"/"+std::to_wstring(sample.active)+
            L" lexical candidates; "+std::to_wstring(sample.active-summary.candidates)+
            L" unqualified; "+std::to_wstring(summary.collision_rows)+
            L" collision rows in "+std::to_wstring(summary.collision_groups)+L" groups.";
        if(summary.collision_groups)
            text+=L" BLOCKED: hypothetical SDK lexical collision.";
        for(const auto& [first,second]:summary.examples)
            text+=L"\n  Source rows #"+std::to_wstring(first+1)+L" and #"+
                std::to_wstring(second+1);
        if(summary.collision_groups>summary.examples.size())
            text+=L"\n  Additional collision groups not displayed: "+
                std::to_wstring(summary.collision_groups-summary.examples.size());
    }
    return text;
}

// Shared by the SDK variant sample and the complete literal CUE graph.
// A qualified parent chain is a prerequisite to even inspecting the file,
// not merely a post-hoc condition on publishing its observed identity.
struct LiteralDestinationObservation {
    std::string candidate;
    HostDestinationParentChain parents;
    HostFileObservation file;
    bool qualified() const {
        return parents.qualified && !parents.native_target.empty() &&
            !file.canonical_path.empty() &&
            (file.state==HostFileState::Missing ||
             file.state==HostFileState::ExistingFile);
    }
};
LiteralDestinationObservation observe_literal_destination_readonly(
    const std::string& path,const std::string& root,abort_callback* cancel=nullptr) {
    LiteralDestinationObservation result;
    result.candidate=path;
    result.parents=probe_raw_destination_parent_chain_readonly(path,root,cancel);
    if(result.parents.qualified) result.file=probe_host_file_readonly(path,cancel);
    return result;
}

// Conservative collision detection, not a proof of path equivalence or
// permission. Same canonical locator, same Windows spelling (including
// case-only aliases) or same existing physical file are all blockers.
bool literal_destinations_may_alias(const LiteralDestinationObservation& a,
                                    const LiteralDestinationObservation& b) {
    if(!a.qualified() || !b.qualified()) return false;
    if(a.file.canonical_path==b.file.canonical_path) return true;
    if(a.file.state==HostFileState::ExistingFile &&
       b.file.state==HostFileState::ExistingFile &&
       !a.file.host_physical_key.empty() &&
       a.file.host_physical_key==b.file.host_physical_key) return true;
    const auto left=std::filesystem::path(a.parents.native_target).lexically_normal().native();
    const auto right=std::filesystem::path(b.parents.native_target).lexically_normal().native();
    return CompareStringOrdinal(left.c_str(),-1,right.c_str(),-1,TRUE)==CSTR_EQUAL;
}
struct LiteralDestinationEvidence {
    LiteralDestinationObservation before,after;
    bool stable() const {
        return before.qualified() && after.qualified() &&
            stable_raw_destination_parent_chain(before.parents,after.parents) &&
            stable_raw_target_observation(before.file,after.file);
    }
};

// Fixed, path-free diagnostics only; never grant or relax target evidence.
std::wstring_view sdk_literal_instability_reason(const LiteralDestinationEvidence& evidence) {
    if(!evidence.before.qualified() || !evidence.after.qualified())
        return L"SDK_EVIDENCE_UNQUALIFIED";
    const bool parents=stable_raw_destination_parent_chain(evidence.before.parents,evidence.after.parents);
    const bool file=stable_raw_target_observation(evidence.before.file,evidence.after.file);
    if(!parents && !file) return L"SDK_EVIDENCE_PARENT_AND_FILE_CHANGED";
    if(!parents) return L"SDK_EVIDENCE_PARENT_CHANGED";
    if(!file) return L"SDK_EVIDENCE_FILE_CHANGED";
    return L"SDK_EVIDENCE_STABLE";
}

// Inspection-local shared first/second pass for SDK samples and CUE graphs.
// A refused first observation is never reopened; a later inspection may retry.
class LiteralDestinationPass {
public:
    explicit LiteralDestinationPass(std::stop_token cancel={},abort_callback* sdk_abort=nullptr)
        : cancel_(cancel),sdk_abort_(sdk_abort) {}
    void check_cancelled() const {
        if(cancel_.stop_requested())
            throw std::runtime_error("Destination inspection cancelled.");
        if(sdk_abort_) sdk_abort_->check();
    }
    const LiteralDestinationObservation& observe(std::string path,const std::string& root) {
        check_cancelled();
        if(finished_ || finishing_) throw std::logic_error("Destination inspection already finished.");
        std::replace(path.begin(),path.end(),'/','\\');
        const auto key=std::make_pair(path,root);
        const auto found=observations_.find(key);
        if(found!=observations_.end()) return found->second.before;
        auto observed=observe_literal_destination_readonly(path,root,sdk_abort_);
        check_cancelled();
        return observations_.emplace(key,LiteralDestinationEvidence{
            std::move(observed),{}}).first->second.before;
    }
    std::size_t distinct_count() const noexcept { return observations_.size(); }
    std::size_t rechecked_count() const noexcept { return rechecked_; }
    bool finish() {
        check_cancelled();
        if(finished_ || finishing_) throw std::logic_error("Destination inspection already finished.");
        finishing_=true;
        bool stable=true;
        for(auto& [key,evidence]:observations_) {
            check_cancelled();
            const auto& earlier=evidence.before;
            // Unqualified observations can never produce a positive graph.
            // There is no need to re-open a rejected root or path.
            if(!earlier.qualified()) continue;
            evidence.after=observe_literal_destination_readonly(key.first,key.second,sdk_abort_);
            check_cancelled();
            const auto& now=evidence.after;
            ++rechecked_;
            if(!now.qualified() ||
               !stable_raw_target_observation(earlier.file,now.file) ||
               !stable_raw_destination_parent_chain(earlier.parents,now.parents))
                stable=false;
        }
        check_cancelled();
        finished_=true;
        return stable;
    }
    const LiteralDestinationEvidence& evidence(std::pair<std::string,std::string> key) const {
        check_cancelled();
        if(!finished_) throw std::logic_error("Destination inspection not finished.");
        std::replace(key.first.begin(),key.first.end(),'/','\\');
        return observations_.at(key);
    }
private:
    std::map<std::pair<std::string,std::string>,LiteralDestinationEvidence> observations_;
    std::size_t rechecked_=0;
    std::stop_token cancel_;
    abort_callback* sdk_abort_=nullptr;
    bool finishing_=false;
    bool finished_=false;
};

std::wstring native_sdk_target_review(const SdkTargetSample& sample) {
    using Key=std::pair<std::string,std::string>; // full literal path, selected root
    struct RowTargets {
        std::size_t index=0;
        std::array<std::optional<Key>,2> targets;
    };
    std::vector<RowTargets> rows;
    LiteralDestinationPass observations;
    for(const auto& row:sample.rows) {
        if(rows.size()>=8) break;
        RowTargets result;
        result.index=row.index;
        const auto variants=sdk_filename_variants(row.raw);
        const std::array<std::string,2> names{variants.classic,variants.modern};
        for(std::size_t policy=0;policy<names.size();++policy) {
            const auto path=sdk_literal_target_path(row,variants,names[policy]);
            if(path.empty()) continue;
            const Key key{path,row.root};
            result.targets[policy]=key;
            (void)observations.observe(key.first,key.second);
        }
        rows.push_back(std::move(result));
    }
    // Second independent target/parent pass; no cached presence is final.
    (void)observations.finish();
    // Do not publish even advisory evidence for a replaced physical source.
    for(std::size_t i=0;i<rows.size();++i) {
        if(!rows[i].targets[0] && !rows[i].targets[1]) continue;
        const auto& source=sample.rows[i];
        const auto current=probe_host_file_readonly(source.source);
        if(current.state!=HostFileState::ExistingFile ||
           current.host_physical_key!=source.source_key ||
           current.source_guard!=source.source_guard)
            throw std::runtime_error("SDK target sample source changed; refresh preview.");
    }
    const auto same_target=[](const LiteralDestinationEvidence& left,
                              const LiteralDestinationEvidence& right) {
        if(!left.stable() || !right.stable()) return false;
        return literal_destinations_may_alias(left.after,right.after);
    };
    std::wstring text=L"\n\nSDK literal destination observations - NOT FINAL FILEOPS\n"
        L"Two read-only host observations per qualified distinct sampled path/root, "
        L"first eight explicitly staged rows only. No extension inferred, "
        L"no directory created, no permission, full-batch physical collision or CUE link approval.";
    text+=L"\nSample rows: "+std::to_wstring(rows.size())+
        L"/"+std::to_wstring(sample.active)+L"; distinct literal candidates: "+
        std::to_wstring(observations.distinct_count())+L".";
    for(std::size_t i=0;i<rows.size();++i) {
        const auto& row=rows[i];
        text+=L"\n#"+std::to_wstring(row.index+1);
        for(std::size_t policy=0;policy<row.targets.size();++policy) {
            text+=policy==0?L"\n  SDK classic target: ":L"\n  SDK modern target: ";
            if(!row.targets[policy]) {
                text+=L"NOT OBSERVED: unqualified source, route or length.";
                continue;
            }
            const auto& key=*row.targets[policy];
            const auto& observed=observations.evidence(key);
            text+=from_utf8(key.first)+L" - ";
            if(!observed.before.parents.qualified) {
                text+=L"BLOCKED: root/parent chain unqualified.";
                if(!observed.before.parents.rejection.empty())
                    text+=L" "+from_utf8(observed.before.parents.rejection);
                continue;
            }
            // The common lifecycle deliberately does not re-open a refused
            // first observation. An absent second snapshot is not a parent
            // failure if the initial parent was qualified but the leaf was not.
            if(!observed.before.qualified()) {
                text+=L"BLOCKED: target file unqualified.";
                continue;
            }
            if(!observed.after.parents.qualified) {
                text+=L"BLOCKED: root/parent chain changed or unqualified.";
                if(!observed.after.parents.rejection.empty())
                    text+=L" "+from_utf8(observed.after.parents.rejection);
                continue;
            }
            if(!observed.stable()) {
                text+=L"BLOCKED: target observation changed or unqualified.";
                text+=L" ";
                text+=sdk_literal_instability_reason(observed);
                continue;
            }
            if(observed.after.file.state==HostFileState::Missing)
                text+=L"MISSING LITERAL TARGET";
            else if(sample.batch_source_keys.count(observed.after.file.host_physical_key))
                text+=L"BLOCKED: SOURCE ALIAS";
            else
                text+=L"EXISTING LITERAL FILE; separate review required";
            // Compare only within the SAME policy across distinct sampled
            // rows. The two policy variants for one row are alternatives,
            // not two planned file operations.
            for(std::size_t j=0;j<rows.size();++j)
                if(i!=j && rows[j].targets[policy] &&
                   same_target(observed,observations.evidence(*rows[j].targets[policy]))) {
                    text+=L"; BLOCKED: sampled target collision";
                    break;
                }
        }
    }
    return sdk_batch_lexical_collision_review(sample)+text;
}

void show_workflow_audit(HWND dialog,PreviewState& state,bool refresh_visible=false) {
    if(state.plan_review_visible && !refresh_visible) {
        hide_plan_review(state);
        SetFocus(state.list);
        return;
    }
    if(refresh_visible && (!state.plan_review_visible || state.rule_report_visible))
        throw std::invalid_argument("Plan review is no longer visible.");
    if(dialog!=state.dialog || !IsWindow(state.plan_review) || state.stale ||
       state.refreshing || !state.tabs || TabCtrl_GetCurSel(state.tabs)!=2 ||
       state.show_metadata || state.precision_page_visible)
        throw std::invalid_argument("Plan review requires the current File plan page.");
    // The existing full native audit is the sole source of truth. Construct
    // and validate the report completely before replacing any visible UI.
    const auto owner=reinterpret_cast<LONG_PTR>(&state);
    const auto generation=state.workspace_generation;
    const NativeWorkflowAuditFence fence(state);
    const auto report=workflow_audit_summary(state);
    // The CUE child can revalidate its parent during the shared audit.
    // Do not publish a report for a retired or newly stale workspace.
    if(!IsWindow(dialog) || g_workspace!=dialog || g_workspace_generation!=generation ||
       GetWindowLongPtrW(dialog,GWLP_USERDATA)!=owner) return;
    if(state.stale || state.refreshing || TabCtrl_GetCurSel(state.tabs)!=2)
        throw std::invalid_argument("Plan review expired during source revalidation.");
    std::wstring text=L"PLAN REVIEW - READ-ONLY SNAPSHOT\r\n"
        L"Review the combined metadata, file-location and Precision CUE evidence. "
        L"No execution or overwrite is authorized. Back to files returns to your unchanged selection. "
        L"Copy audit and Copy issues independently recheck the complete batch.\r\n\r\n";
    // Only the local modeless Plan Review gets filename examples. Keep
    // copy/audit receipts path-free and leave the underlying plan untouched.
    const auto sdk_names=native_sdk_filename_review(state);
    const auto sdk_sample=capture_sdk_target_sample(state);
    const auto sdk_targets=native_sdk_target_review(sdk_sample);
    // Filesystem callbacks may retire the workspace or change its routing.
    // The sample is owned; only resume access to the live state after
    // the same identity/lifetime checks used by the shared audit.
    if(!IsWindow(dialog) || g_workspace!=dialog || g_workspace_generation!=generation ||
       GetWindowLongPtrW(dialog,GWLP_USERDATA)!=owner) return;
    if(state.stale || state.refreshing || TabCtrl_GetCurSel(state.tabs)!=2 ||
       capture_sdk_target_sample(state)!=sdk_sample)
        throw std::invalid_argument("SDK target sample expired; preview again.");
    verify_rules_snapshot(state.captured_rules);
    for(const auto& entry:state.entries) verify_snapshot(entry);
    fence.require_current();
    const auto local_report=report+sdk_names+sdk_targets;
    for(std::size_t i=0;i<local_report.size();++i) {
        if(local_report[i]==L'\n' && (i==0 || local_report[i-1]!=L'\r')) text+=L'\r';
        text+=local_report[i];
    }
    if(text.size()>65536)
        throw std::invalid_argument("Plan review exceeds its display bound; use Copy audit.");
    if(refresh_visible) {
        if(!state.plan_review_visible || state.rule_report_visible)
            throw std::invalid_argument("Plan review changed during validation.");
        // Recompute the same original full audit and SDK target observations.
        // Identical text keeps the user's selection and scroll position.
        if(read_control(dialog,IDC_BATCH_PLAN_REVIEW)!=text) {
            fence.require_current();
            if(!SetWindowTextW(state.plan_review,text.c_str()) ||
               GetWindowTextLengthW(state.plan_review)!=static_cast<int>(text.size()))
                throw std::runtime_error("Cannot refresh native plan review.");
        }
        fence.require_current();
        return;
    }
    std::vector<HWND> hidden;
    for(HWND child=GetWindow(dialog,GW_CHILD);child;
        child=GetWindow(child,GW_HWNDNEXT)) {
        if(child==state.plan_review || child==state.tabs) continue;
        const int id=GetDlgCtrlID(child);
        if(id==IDC_BATCH_AUDIT || id==IDC_BATCH_COPY_AUDIT ||
           id==IDC_BATCH_COPY_ISSUES || id==IDC_BATCH_REFRESH ||
           id==IDC_BATCH_HELP || id==IDCANCEL) continue;
        if(GetWindowLongPtrW(child,GWL_STYLE)&WS_VISIBLE) hidden.push_back(child);
    }
    if(!SetWindowTextW(state.plan_review,text.c_str()))
        throw std::runtime_error("Cannot display native plan review.");
    if(!fence.current()) return;
    native_workspace_pop_tooltips(state.help_tooltips,
        {state.metadata_track_list,state.metadata_list,state.musicbrainz_details,state.list});
    state.plan_review_hidden_controls=std::move(hidden);
    state.plan_review_visible=true;
    for(const HWND child:state.plan_review_hidden_controls) ShowWindow(child,SW_HIDE);
    SetDlgItemTextW(dialog,IDC_BATCH_AUDIT,L"Back to files");
    ShowWindow(state.plan_review,SW_SHOW);
    SendMessageW(state.plan_review,EM_SETSEL,0,0);
    SendMessageW(state.plan_review,EM_SCROLLCARET,0,0);
    SetFocus(state.plan_review);
}

std::string status_text(const djmeta::BatchPreviewRow& row) {
    if (row.issues.empty()) return "Qualified inputs (not approved)";
    // Global preview limitations belong in the footer and full tooltip, not
    // repeatedly in every narrow status cell. Preserve the first row-specific
    // warning even when only global issues precede or follow it.
    for (const auto& issue : row.issues) {
        if (issue == "CUE_DEPENDENCIES_UNCHECKED" ||
            issue == "FILESYSTEM_TARGET_UNCHECKED")
            continue;
        return issue_status_text(issue);
    }
    if (row.raw_target_presence == djmeta::RawTargetPresence::Missing)
        return "Raw candidate absent";
    return "";
}

// Strip foobar's file:// locator only for presentation, never for identity.
std::string display_file_path(const std::string& path) {
    if (path.compare(0, 8, "file:///") == 0)
        return path.substr(8);
    if (path.compare(0, 7, "file://") == 0)
        return path.substr(7);
    return path;
}

std::wstring cell_text(PreviewState& state, std::size_t row, int column) {
    if (row >= state.entries.size() || row >= state.table.rows.size()) return {};
    const auto& entry = state.entries[row];
    const auto& summary = state.table.rows[row];
    switch (column) {
    case 0: return from_utf8(display_file_path(entry.input.source_path));
    case 1: return from_utf8(entry.input.profile);
    case 2: {
        if(native_recheck_preserved_online_selection(
               state.online_field_snapshot.has_value(),
               state.online_edition_source,row,
               state.online_included_fields.size()) &&
           !state.online_raw_route_valid)
            return L"(joint route needs recalculation)";
        std::string display = summary.raw_destination;
        for (char& ch : display) if (ch == '/') ch = '\\';
        return from_utf8(display);
    }
    case 3: {
        if(state.location_queue==djmeta::BatchLocationQueue::CueAll ||
           state.location_queue==djmeta::BatchLocationQueue::CueAttention ||
           state.location_queue==djmeta::BatchLocationQueue::CueRawOnly ||
           state.location_queue==djmeta::BatchLocationQueue::CueOriginalKept) {
            // CUE filter rows remain physical carrier identities; disclose
            // the matching independent session stage instead of a generic
            // raw target state. The final FILE postimage remains unqualified.
            const auto stage=state.cue_inspections.stage(row);
            const auto finding=state.cue_inspections.literal_finding(row);
            return L"CUE: "+from_utf8(djmeta::cue_queue_label(stage))+
                (finding.empty()?std::wstring{}:L" - "+from_utf8(finding))+
                L" (final links unchecked)";
        }
        const auto intent=djmeta::inspect_file_action_intent(
            entry.file_action,entry.input,summary);
        if(intent.file_skip) return L"No file action (staged)";
        const std::wstring prefix=
            from_utf8(djmeta::file_action_label(entry.file_action))+L": ";
        if(intent.blocked) return prefix+from_utf8(intent.reason);
        if(native_recheck_preserved_online_selection(
               state.online_field_snapshot.has_value(),
               state.online_edition_source,row,
               state.online_included_fields.size())) {
            if(!state.online_raw_route_valid)
                return L"Joint raw route: unqualified";
            const auto issue=status_text(summary);
            if(!issue.empty() && issue!="Qualified inputs (not approved)")
                return prefix+from_utf8(issue);
            return prefix+(state.online_raw_target_observation &&
                summary.raw_target_presence!=djmeta::RawTargetPresence::NotInspected
                ? L"Joint raw inspected; not final"
                : L"Joint raw preview; not probed");
        }
        return prefix+from_utf8(status_text(summary));
    }
    default: return {};
    }
}

std::string readable_track_name(const std::string& path) {
    const std::string displayed = display_file_path(path);
    const auto split = displayed.find_last_of("/\\");
    return split == std::string::npos ? displayed : displayed.substr(split+1);
}

// No MusicBrainz request may contain a local path, file hash or audio bytes.
// These values come solely from explicitly selected metadata or the text the
// user typed in the short native search field. Duplicates are ambiguous.
std::string unique_metadata_value(const djmeta::MetadataDocument& doc,
                                  std::string_view wanted) {
    std::string result;
    std::size_t matches=0;
    for (const auto& field:doc.fields)
        if (djmeta::online::ascii_upper_field(field.name)==wanted) {
            matches += field.values.size();
            if (field.values.size()==1) result=field.values[0];
        }
    if (matches>1)
        throw std::invalid_argument("Ambiguous local title or artist field.");
    return result;
}

// Search text is suggested from the SELECTED track's existing metadata.
 // Never start a network request during selection, tab switching or refresh.
void prefill_musicbrainz_query(PreviewState& state, bool force = false) {
    if (!state.dialog || state.selected_track_index >= state.entries.size()) return;
    if(state.beatport_offline_selected) {
        // A title is NOT a Beatport URL. A newly selected physical source
        // must not inherit the previous track's still-valid public URL.
        // Repaint/selection of the same track preserves a manually typed URL.
        if(state.auto_search_track!=state.selected_track_index)
            SetDlgItemTextW(state.dialog,IDC_METADATA_MB_QUERY,L"");
        state.auto_search_track=state.selected_track_index;
        state.auto_search_text.clear();
        return; // no network, no auto-generated or guessed Beatport URL
    }
    const auto& entry = state.entries[state.selected_track_index];
    std::string title;
    // A CUE needs an explicitly inspected album inventory before online
    // search; its raw file handle is not a usable track TITLE source.
    if (!is_external_cue_locator(entry.input.source_path)) {
        try {
            const auto info = entry.handle->get_info_ref();
            const auto original = metadata_from_file_info(info->info());
            title = unique_metadata_value(original, "TITLE");
            if (title.empty()) title = unique_metadata_value(original, "ALBUM");
        } catch (const std::exception&) {
            // Ambiguous/malformed metadata has no automatic query. Do not
            // leave the previous track's automatic query in the edit box.
        }
    }
    const auto suggested = from_utf8(title);
    const auto current = read_control(state.dialog, IDC_METADATA_MB_QUERY);
    if (!djmeta::should_replace_auto_online_query(
            current, state.auto_search_text, force))
        return; // A deliberate manual query survives ordinary repaint.
    state.auto_search_text = suggested;
    state.auto_search_track = state.selected_track_index;
    if (current != suggested)
        SetDlgItemTextW(state.dialog,IDC_METADATA_MB_QUERY,suggested.c_str());
}

std::string unique_cue_album_value(const djmeta::CueMetadataInventory& cue,
                                   std::string_view name) {
    std::string value;
    std::size_t count=0;
    for (const auto& field:cue.globals)
        if (field.name==name) {
            value=field.value;
            ++count;
        }
    if (count>1)
        throw std::invalid_argument("Ambiguous CUE album title or artist.");
    return value;
}

// One MusicBrainz candidate == one visible master row. Field-level
// differences are retained only in the secondary, selected-candidate pane.
struct MusicBrainzBrowseRows {
    std::vector<djmeta::online::FieldReviewRow> summary;
    std::vector<std::vector<djmeta::online::FieldReviewRow>> detail;
};
MusicBrainzBrowseRows musicbrainz_search_rows(
    const djmeta::online::musicbrainz::SearchResult& found,
    const std::string& local_title, const std::string& local_artist,
    const djmeta::MetadataDocument& original_tags) {
    using namespace djmeta::online;
    MusicBrainzBrowseRows result;
    for (const auto& hit : found.candidates) {
        FieldReviewRow summary;
        summary.field=hit.title;
        summary.original_values={hit.artist};
        if (!hit.release_date.empty()) summary.candidate.values={hit.release_date};
        summary.candidate.field=musicbrainz::recording_identity_label(
            local_title,local_artist,hit.title,hit.artist);
        if(hit.repeated_identity_conflict)
            summary.candidate.field+=" [conflicting search evidence]";
        summary.candidate.provider="musicbrainz";
        summary.candidate.source_id=hit.mbid;
        summary.candidate.scope=hit.kind==musicbrainz::SearchKind::Release
            ? EvidenceScope::Edition:EvidenceScope::Recording;
        summary.reason="musicbrainz_live_candidate_rank_"+std::to_string(hit.search_score);
        summary.state=FieldReviewState::NeedsReview;
        result.summary.push_back(std::move(summary));
        std::vector<FieldReviewRow> detail;
        const auto add=[&](const std::string& field,
                           const std::string& original,
                           const std::string& proposed) {
            if (proposed.empty()) return;
            FieldReviewRow row;
            row.field=field;
            if (!original.empty()) row.original_values={original};
            row.candidate.field=field;
            row.candidate.provider="musicbrainz";
            row.candidate.source_id=hit.mbid;
            row.candidate.scope=hit.kind==musicbrainz::SearchKind::Release
                ? EvidenceScope::Edition:EvidenceScope::Recording;
            row.candidate.values={proposed};
            row.state=(!original.empty() &&
                       comparable(original)==comparable(proposed))
                ? FieldReviewState::Unchanged : FieldReviewState::NeedsReview;
            row.reason="musicbrainz_live_candidate_detail";
            detail.push_back(std::move(row));
        };
        // Search title/artist describe DIFFERENT physical tag scopes:
        // recording TITLE + ARTIST, versus edition ALBUM + ALBUM ARTIST.
        // Compare with the complete local snapshot, never with the track
        // title as a surrogate album and never flatten multivalue originals.
        const auto mapped=review_musicbrainz_search_hit_fields(
            original_tags,hit.mbid,
            hit.kind==musicbrainz::SearchKind::Release,
            hit.title,hit.artist);
        detail.insert(detail.end(),mapped.begin(),mapped.end());
        if(hit.kind==musicbrainz::SearchKind::Recording) {
            if (!hit.recording_isrcs.empty()) {
                FieldReviewRow identifiers;
                identifiers.field="RECORDING ISRC (read-only)";
                identifiers.candidate={
                    identifiers.field,hit.recording_isrcs,"musicbrainz",
                    hit.mbid,EvidenceScope::Recording,DateMeaning::NotDate};
                identifiers.state=FieldReviewState::NeedsReview;
                identifiers.reason="musicbrainz_live_search_isrc_identity_only";
                detail.push_back(std::move(identifiers));
            }
            add("IDENTITY (read-only)", "",
                musicbrainz::recording_identity_label(
                    local_title,local_artist,hit.title,hit.artist));
            add("MUSICBRAINZ RANK (not certainty)", "",
                std::to_string(hit.search_score));
        }
        if (hit.kind==musicbrainz::SearchKind::Release)
            if (auto date=musicbrainz_search_edition_date(
                    hit.mbid,hit.release_date))
                detail.push_back(std::move(*date));
        add("DISCOVERY STRATEGY (read-only)","",hit.discovery_strategy);
        if(hit.repeated_identity_conflict)
            add("REPEATED IDENTITY CONFLICT (read-only)","",
                "Same exact MusicBrainz ID had inconsistent search snippets. "
                "Inspect the official edition before considering any field.");
        // Display the full original physical inventory independently from
        // search-hit fields. Keep all values and source identities separate;
        // above native capacity show an explicit overflow count, not silence.
        append_local_physical_inventory(detail,original_tags);
        result.detail.push_back(std::move(detail));
    }
    return result;
}

// Discogs search snippets combine titles and artists; they are not album
// tag proposals. Only explicitly loaded release details may supply fields.
MusicBrainzBrowseRows discogs_search_rows(
    const djmeta::online::discogs::SearchResults& found,
    const djmeta::MetadataDocument& originals) {
    using namespace djmeta::online;
    MusicBrainzBrowseRows out;
    for(const auto& hit:found.hits) {
        const bool master=hit.kind==discogs::EntityKind::Master;
        const std::string id=(master?"master:":"release:")+
            std::to_string(hit.id);
        FieldReviewRow summary;
        summary.field=hit.title;
        if(!hit.artist.empty()) summary.original_values={hit.artist};
        if(!hit.year.empty()) summary.candidate.values={hit.year};
        summary.candidate.field="SEARCH RESULT (not a tag proposal)";
        summary.candidate.provider="discogs";
        summary.candidate.source_id=id;
        summary.candidate.scope=EvidenceScope::Edition;
        summary.reason=master?"discogs_live_master_not_exact_edition":
            "discogs_live_candidate_search_relevance_only";
        summary.state=master?FieldReviewState::Blocked:FieldReviewState::NeedsReview;
        out.summary.push_back(std::move(summary));
        std::vector<FieldReviewRow> details;
        const auto add=[&](std::string field,std::vector<std::string> values) {
            if(values.empty()) return;
            FieldReviewRow row;
            row.field=field;
            row.candidate={field,std::move(values),"discogs",id,
                EvidenceScope::Edition,DateMeaning::NotDate};
            row.reason="discogs_live_search_unverified_field";
            row.state=master?FieldReviewState::Blocked:FieldReviewState::NeedsReview;
            details.push_back(std::move(row));
        };
        add("SEARCH TITLE (not verified album)",{hit.title});
        if(!hit.artist.empty()) add("SEARCH ARTIST",{hit.artist});
        if(!hit.year.empty()) add("YEAR",{hit.year});
        if(!hit.country.empty()) add("COUNTRY",{hit.country});
        add("GENRE",hit.genres);
        add("STYLE",hit.styles);
        if(!hit.label.empty()) add("EDITION LABEL",{hit.label});
        if(!hit.catalog_number.empty())
            add("EDITION CATALOG NUMBER",{hit.catalog_number});
        if(!hit.format.empty()) add("EDITION FORMAT",{hit.format});
        add("CANONICAL URL (read-only)",{hit.canonical_url});
        if(master) add("EDITION REQUIRED",{"Select a concrete Discogs release"});
        // Search previews are evidence, not confirmed edition fields. Show
        // bounded original physical inventory with explicit overflow notice.
        append_local_physical_inventory(details,originals);
        out.detail.push_back(std::move(details));
    }
    return out;
}

// Only a selected, verified MusicBrainz release MBID is allowed to feed this
// advisory tracklist comparison. The Hungarian assignment never writes CUE.
std::vector<djmeta::online::FieldReviewRow> musicbrainz_cue_release_rows(
    const djmeta::CueMetadataInventory& cue,
    const djmeta::online::ReleaseEdition& edition) {
    using namespace djmeta::online;
    if (cue.status != djmeta::CueSyntaxStatus::Parsed)
        throw std::invalid_argument("Unqualified CUE cannot be matched to a release.");
    std::vector<FieldReviewRow> output;
    const auto review_to_row=[&](const CueCandidateFieldReview& input,
                                 const std::string& prefix) {
        FieldReviewRow row;
        row.field=prefix+(input.cue_field.empty()
            ? input.candidate.field : input.cue_field);
        row.candidate=input.candidate;
        row.original_values=input.original_values;
        row.state=input.state;
        row.reason="musicbrainz_live_release_"+input.reason+
            (input.original_inherited?"_inherited":"");
        return row;
    };
    for (const auto& field:edition.fields) {
        const auto reviewed=review_cue_candidate_fields(cue,std::nullopt,{field});
        for(const auto& item:reviewed)
            output.push_back(review_to_row(item,"Album / "));
    }
    const auto local=prepare_cue_release_lookup(cue);
    ReleaseAlignment alignment;
    if (local.eligible)
        alignment=align_release(local.tracks,edition);
    const bool media_code_conflict=cue_media_barcode_conflict(cue,edition);
    const bool whole_edition_qualified=
        qualified_musicbrainz_cue_album_alignment(cue,edition,alignment);
    if(!whole_edition_qualified)
        for(auto& row:output)
            if(row.state==FieldReviewState::NeedsReview){
                row.state=FieldReviewState::Blocked;
                row.reason=(media_code_conflict
                    ? "musicbrainz_cue_media_barcode_conflict_"
                    : "musicbrainz_cue_edition_full_alignment_required_")+
                           row.reason;
            }
    // Each remote track is displayed even if local identity is missing:
    // never invent a position-to-CUE assignment from the tracklist alone.
    for (std::size_t i=0;i<edition.tracks.size();++i) {
        if (output.size()>9998)
            throw std::invalid_argument("MusicBrainz preview row limit exceeded.");
        const auto& remote=edition.tracks[i];
        // A plausible alignment is insufficient if the occurrence fields
        // are absent, foreign or do not belong to this exact track MBID.
        const bool verified_occurrence=
            musicbrainz::valid_mbid(remote.source_track_id) &&
            qualified_cue_edition_track_provenance(edition,i) &&
            std::all_of(remote.fields.begin(),remote.fields.end(),
                [&](const FieldEvidence& evidence) {
                    return evidence.source_id==remote.source_track_id;
                });
        std::optional<std::size_t> local_ordinal;
        for (const auto& link:alignment.tracks) {
            if (link.edition_track_index==i &&
                link.decision==MatchDecision::Suggested &&
                link.conflicts.empty() && verified_occurrence) {
                local_ordinal=link.source_index;
                break;
            }
        }
        for (const std::string name:{"TITLE","ARTIST"}) {
            const auto evidence_it=std::find_if(
                remote.fields.begin(),remote.fields.end(),
                [&](const FieldEvidence& evidence) {
                    return evidence.field==name;
                });
            const bool verified_value=verified_occurrence &&
                std::count_if(remote.fields.begin(),remote.fields.end(),
                    [&](const FieldEvidence& evidence) {
                        return evidence.field==name;
                    })==1 && evidence_it!=remote.fields.end() &&
                evidence_it->values.size()==1 &&
                !evidence_it->values.front().empty();
            const std::string value=verified_value
                ? evidence_it->values.front()
                : (name=="TITLE" ? remote.recording.title
                                 : remote.recording.primary_artist);
            // This is the exact release's track occurrence, NOT a recording
            // MBID. Never impersonate a missing occurrence ID by substituting
            // the enclosing release MBID or recording-level provenance.
            FieldEvidence field{name,{value},"musicbrainz",
                remote.source_track_id,
                EvidenceScope::Edition,DateMeaning::NotDate};
            FieldReviewRow row;
            row.field="Disc "+std::to_string(remote.disc_number)+
                " / Track "+std::to_string(remote.track_number)+
                " / "+name;
            row.candidate=field;
            if (local_ordinal && verified_value) {
                const auto review=review_cue_candidate_fields(
                    cue,*local_ordinal,{field},true);
                row.original_values=review.front().original_values;
                row.state=review.front().state;
                row.reason="musicbrainz_live_release_track_match_review_"+
                           review.front().reason;
            } else {
                row.state=FieldReviewState::Blocked;
                row.reason=verified_occurrence && !verified_value
                    ? "musicbrainz_live_release_track_field_unverified"
                    : "musicbrainz_live_release_unmatched_no_safe_track_identity";
            }
            output.push_back(std::move(row));
        }
    }
    // The same exact-edition conflict gate protects the native display lane;
    // no changed album or track field may look reviewable against a different
    // disc barcode merely because the tracklist happens to align.
    if(media_code_conflict)
        for(auto& row:output)
            if(row.state==FieldReviewState::NeedsReview) {
                row.state=FieldReviewState::Blocked;
                row.reason="musicbrainz_cue_media_barcode_conflict_"+row.reason;
            }
    // The complete local CUE remains its own source lane after loading the
    // official edition. Search/provider fields never replace original
    // CATALOG, unknown REM occurrences or structural FILE references.
    const auto original=cue_original_inventory_rows(cue,"CUE Original / ");
    if(original.size()>10000 || output.size()>10000-original.size())
        throw std::invalid_argument(
            "MusicBrainz CUE comparison exceeds 10,000 display rows.");
    output.insert(output.end(),original.begin(),original.end());
    return output;
}

// The core matcher is the only authority that can attach a Discogs track
// credit to a local CUE ordinal. Ambiguity is displayed without a proposal.
std::vector<djmeta::online::FieldReviewRow> discogs_cue_release_rows(
    const djmeta::CueMetadataInventory& cue,
    const djmeta::online::ReleaseEdition& edition) {
    using namespace djmeta::online;
    const auto match=review_cue_release_edition(cue,edition);
    // Invalid CUE syntax or forged remote provenance still fails closed.
    // A parsed carrier with incomplete track identity may show only
    // BLOCKED album facts plus per-CUE-track diagnostics, never candidates.
    if(!match.eligible && match.album_fields.empty())
        throw std::invalid_argument("Discogs CUE edition alignment is unqualified.");
    std::vector<FieldReviewRow> rows;
    const auto append=[&](std::string prefix,const CueCandidateFieldReview& field) {
        FieldReviewRow row;
        row.field=std::move(prefix)+(field.cue_field.empty()
            ? field.candidate.field:field.cue_field);
        row.original_values=field.original_values;
        row.candidate=field.candidate;
        row.state=field.state;
        row.reason="discogs_live_release_"+field.reason;
        rows.push_back(std::move(row));
    };
    for(const auto& field:match.album_fields)
        append("Album / ",field);
    if(!match.eligible) {
        FieldReviewRow row;
        row.field="CUE Source / MATCH";
        row.candidate.field="MATCH_DIAGNOSTIC";
        row.candidate.provider="discogs";
        row.candidate.source_id=edition.edition_id;
        row.candidate.scope=EvidenceScope::Edition;
        row.state=FieldReviewState::Blocked;
        row.reason="discogs_live_release_cue_track_inventory_unqualified";
        row.candidate.values=match.reasons;
        if(row.candidate.values.empty())
            row.candidate.values={"No verified track identities; album facts only"};
        rows.push_back(std::move(row));
    }
    for(const auto& item:match.tracks) {
        if(rows.size()>2000)
            throw std::invalid_argument("Discogs CUE preview exceeds row limit.");
        const std::string prefix="CUE Track "+
            std::to_string(item.cue_ordinal+1)+" / ";
        if(item.fields.empty()) {
            FieldReviewRow row;
            row.field=prefix+"MATCH";
            row.candidate.field="MATCH";
            row.candidate.provider="discogs";
            row.candidate.source_id=edition.edition_id;
            row.state=FieldReviewState::Blocked;
            row.reason="discogs_live_release_unverified_track_assignment";
            row.candidate.values=item.reasons;
            if(row.candidate.values.empty())
                row.candidate.values={"No uniquely verified edition track"};
            rows.push_back(std::move(row));
            // Native read-only field details: uncertain assignments are
            // displayed exclusively as blocked evidence with original values.
            for(const auto& field:item.unverified_fields)
                append(prefix,field);
        } else for(const auto& field:item.fields)
            append(prefix,field);
    }
    // The complete actual CUE carrier belongs to a SEPARATE local lane.
    // Missing provider fields must not hide original tags, unknown REM,
    // duplicate occurrences or structural FILE references.
    const auto original=cue_original_inventory_rows(cue,"CUE Original / ");
    if (original.size() > 10000 || rows.size() > 10000 - original.size())
        throw std::invalid_argument("Discogs CUE comparison exceeds row limit.");
    rows.insert(rows.end(),original.begin(),original.end());
    return rows;
}

MusicBrainzBrowseRows group_musicbrainz_release_rows(
    const std::vector<djmeta::online::FieldReviewRow>& flat) {
    using namespace djmeta::online;
    MusicBrainzBrowseRows out;
    for (const auto& row:flat) {
        // Album and each Disc/Track are one summary item, irrespective
        // of how many individual fields that item exposes. The existing
        // separate detail rows remain intact after user selection.
        const auto at=row.field.rfind(" / ");
        const std::string name=at==std::string::npos
            ? row.field:row.field.substr(0,at);
        if (out.summary.empty() || out.summary.back().field!=name) {
            FieldReviewRow summary;
            summary.field=name;
            summary.candidate.provider=row.candidate.provider;
            summary.candidate.source_id=row.candidate.source_id;
            const bool physical=is_local_physical_original(row);
            const bool local_cue=is_local_cue_inventory(row);
            summary.candidate.field=physical ? "LOCAL PHYSICAL SOURCE"
                : local_cue ? "LOCAL CUE SOURCE" : "RELEASE TRACK";
            summary.state=row.state;
            summary.reason=physical ? "local_physical_group" :
                local_cue ? "local_cue_group" :
                row.reason.starts_with("album_batch_scope_")
                    ? "local_selection_scope_group" :
                row.field.starts_with("Pasted ")
                    ? "manual_pasted_candidate_group"
                    : row.candidate.provider=="discogs"
                    ? "discogs_live_release_group"
                    : row.candidate.provider=="beatport" &&
                      row.reason.starts_with("beatport_public_webpage_")
                    ? "beatport_public_webpage_group"
                    : "musicbrainz_live_release_group";
            out.summary.push_back(std::move(summary));
            out.detail.emplace_back();
        }
        auto& summary=out.summary.back();
        if (row.field.ends_with(" / TITLE") ||
            row.field.ends_with(" / ALBUM") ||
            row.field=="Discogs Master / DATE" ||
            (summary.candidate.values.empty() &&
             row.field.ends_with(" / PERFORMER"))) {
            summary.original_values=row.original_values;
            summary.candidate.values=row.candidate.values;
        }
        if (row.state==FieldReviewState::Blocked)
            summary.state=FieldReviewState::Blocked;
        else if (row.state==FieldReviewState::NeedsReview &&
                 summary.state!=FieldReviewState::Blocked)
            summary.state=FieldReviewState::NeedsReview;
        out.detail.back().push_back(row);
    }
    return out;
}

// A pasted structured candidate is a comparison group, not an authenticated
// online search hit. Keep this distinction in browser headers and hints.
inline bool pasted_comparison_group_view(const PreviewState& state) {
    return state.musicbrainz_live_view && !state.candidate_rows.empty() &&
           state.candidate_rows.front().reason=="manual_pasted_candidate_group";
}

constexpr UINT kManualCompareAddCommand=41412u;

bool manual_source_comparison_can_add(const PreviewState& state) {
    using namespace djmeta::online;
    if(!state.dialog || !state.show_candidate || state.stale || state.refreshing ||
       state.checking_snapshot || state.retired || state.plan_review_visible ||
       !pasted_comparison_group_view(state) ||
       state.cue_inspection_mode || state.cue_candidate_comparison_mode ||
       state.discogs_live_view || state.musicbrainz_release_loaded ||
       state.discogs_request || state.musicbrainz_request || state.beatport_public_request ||
       state.cue_target_job || !state.online_included_fields.empty() ||
       state.selected_track_index>=state.entries.size() ||
       state.selected_track_index!=state.candidate_source_index ||
       !state.entries[state.selected_track_index].input.physical_source_qualified ||
       state.candidate_rows.size()!=2 || state.musicbrainz_detail_groups.size()!=2 ||
       state.candidate_rows[1].reason!="local_physical_group") return false;
    const auto selected=native_online_selected_candidate_index(
        state.metadata_list,state.candidate_view_order,state.candidate_rows.size());
    if(!selected || *selected!=0) return false;
    const auto& prior=state.musicbrainz_detail_groups[0];
    if(prior.empty() || prior.size()>96*(kProviderNames.size()-1)) return false;
    std::set<std::string> providers;
    for(const auto& row:prior) {
        if(!known_preference_provider(row.candidate.provider)) return false;
        providers.insert(row.candidate.provider);
    }
    return providers.size()<kProviderNames.size();
}

bool manual_source_comparison_group(const PreviewState& state,std::size_t group) {
    return pasted_comparison_group_view(state) && group==0 &&
        state.candidate_rows[0].candidate.field=="MULTI_SOURCE_COMPARISON" &&
        !state.cue_inspection_mode && !state.cue_candidate_comparison_mode;
}

std::wstring track_master_cell(PreviewState& state, std::size_t row, int col) {
    if (row >= state.track_view_order.size()) return {};
    const auto index = state.track_view_order[row];
    if (index >= state.track_summaries.size()) return {};
    const auto& track = state.track_summaries[index];
    if (state.show_candidate && col != 0) {
        if (state.candidate_source_index != index) return L"—";
        const auto& rows = state.candidate_rows;
        if (col == 1) return std::to_wstring(rows.size());
        if (state.musicbrainz_live_view) {
            if (col == 3) return L""; // no meaningless third online summary
            return std::to_wstring(static_cast<std::size_t>(std::count_if(
                rows.begin(),rows.end(),[](const auto& item) {
                    return item.state==djmeta::online::FieldReviewState::Blocked;
                })));
        }
        if (state.cue_inspection_mode) return L"0";
        const auto kind = col == 2 ? djmeta::online::FieldReviewState::NeedsReview
                                   : djmeta::online::FieldReviewState::Blocked;
        return std::to_wstring(static_cast<std::size_t>(std::count_if(
            rows.begin(), rows.end(), [kind](const auto& row) {
                return row.state == kind;
            })));
    }
    switch(col) {
        case 0: return track.source_index < state.source_labels.size()
            ? from_utf8(readable_track_name(state.source_labels[track.source_index]))
            : std::wstring{};
        case 1: return std::to_wstring(track.music_changes);
        case 2: return std::to_wstring(track.extended_changes);
        case 3: return std::to_wstring(track.review_required);
        default: return {};
    }
}

const djmeta::ReviewDecision* decision_for_row(
    const PreviewState& state, const djmeta::MetadataDiffRow& item) {
    if (item.source_index >= state.review_decisions.size()) return nullptr;
    const auto& per_track = state.review_decisions[item.source_index];
    return item.proposal_index < per_track.size()
        ? &per_track[item.proposal_index] : nullptr;
}

std::wstring review_decision_caption(
    const PreviewState& state, const djmeta::MetadataDiffRow& item) {
    const auto* decision = decision_for_row(state, item);
    if (!decision) return L"Unavailable";
    switch (decision->action) {
        case djmeta::ReviewAction::Pending:
            return item.safety == djmeta::SafetyClass::Safe ? L"SAFE preview" : L"Pending";
        case djmeta::ReviewAction::Accept: return L"Accepted";
        case djmeta::ReviewAction::Reject: return L"Original";
        case djmeta::ReviewAction::ManualValue: return L"Manual";
    }
    return L"Unavailable";
}

void update_pending_review_summaries(
    PreviewState& state, const std::set<std::size_t>& affected_tracks) {
    if(state.track_summaries.size()!=state.entries.size() ||
       state.analyses.size()!=state.entries.size() ||
       state.review_decisions.size()!=state.entries.size())
        throw std::invalid_argument("Track review summary snapshot is stale.");
    for(const auto track:affected_tracks) {
        if(track>=state.entries.size())
            throw std::invalid_argument("Changed track is outside captured review.");
        const auto progress=djmeta::summarize_track_review_progress(
            state.analyses[track],state.review_decisions[track]);
        auto& summary=state.track_summaries[track];
        summary.review_required=progress.pending_review;
        summary.pending_proposals=progress.pending_proposals;
        summary.staged_changes=progress.staged_changes;
    }
}

void refresh_review_summaries(PreviewState& state) {
    state.track_summaries = djmeta::summarize_track_changes(
        state.entries.size(), state.metadata_rows);
    if(state.analyses.size()!=state.entries.size() ||
       state.review_decisions.size()!=state.entries.size())
        throw std::invalid_argument("Track review summary snapshot is stale.");
    for(std::size_t track=0;track<state.entries.size();++track) {
        const auto progress=djmeta::summarize_track_review_progress(
            state.analyses[track],state.review_decisions[track]);
        auto& summary=state.track_summaries[track];
        summary.review_required=progress.pending_review;
        summary.pending_proposals=progress.pending_proposals;
        summary.staged_changes=progress.staged_changes;
    }
}

std::wstring show_field_values(const std::vector<std::string>& values) {
    if (values.empty()) return L"(missing)";
    std::wstring result;
    for (const auto& value : values) {
        if (!result.empty()) result += L" | ";
        try {
            result += from_utf8(value);
        } catch (const std::exception&) {
            result += L"(invalid UTF-8 in existing tag)";
        }
    }
    return result;
}

std::wstring candidate_cell_text(const djmeta::online::FieldReviewRow& item,
                                 int column) {
    // Keep every native visible source/status token in one testable contract.
    // The virtual SysListView32 requests these cells via LVN_GETDISPINFOW.
    switch (column) {
    case 0: return from_utf8(item.field);
    case 1: return show_field_values(item.original_values);
    case 2: return djmeta::online::native_candidate_cue_inventory(item)
        ? L"" : show_field_values(item.candidate.values);
    case 3: return from_utf8(djmeta::online::native_candidate_source_label(item));
    case 4: return from_utf8(djmeta::online::native_candidate_status_label(item));
    default: return {};
    }
}

const wchar_t* local_review_group_name(int group) noexcept {
    switch(group) {
    case 0: return L"Needs review";
    case 1: return L"Confident proposals";
    default: return L"Safe proposals";
    }
}

std::optional<std::size_t> original_tag_field_at(const PreviewState& state,std::size_t visible) {
    if(!state.existing_tags_view || state.show_candidate ||
       state.existing_tag_source!=state.selected_track_index ||
       visible>=state.existing_tag_view_order.size()) return std::nullopt;
    const auto field=state.existing_tag_view_order[visible];
    if(field>=state.existing_tag_rows.size() || field>=state.existing_tag_document.fields.size())
        return std::nullopt;
    return field;
}

std::wstring metadata_cell_text(PreviewState& state,
                                std::size_t row, int column) {
    if (state.show_candidate) {
        if (state.candidate_source_index != state.selected_track_index ||
            row >= state.candidate_view_order.size()) return {};
        const auto candidate_index = state.candidate_view_order[row];
        if (candidate_index >= state.candidate_rows.size()) return {};
        return candidate_cell_text(state.candidate_rows[candidate_index], column);
    }
    if (state.existing_tags_view) {
        const auto field=original_tag_field_at(state,row);
        if(!field) return {};
        if (column==0) return state.existing_tag_rows[*field].first;
        if (column==1) return state.existing_tag_rows[*field].second;
        if (column==3) return L"Original file";
        if (column==4) return L"Read-only";
        return {};
    }
    if (row >= state.metadata_view_order.size() ||
        row >= state.metadata_view_group.size()) return {};
    const int group=state.metadata_view_group[row];
    if(group>=0) {
        if(group>=3) return {};
        if(column==0) return std::wstring(state.review_group_expanded[group]
            ? L"\u25bc " : L"\u25b6 ")+local_review_group_name(group);
        if(column==1) return std::to_wstring(state.review_group_counts[group])+
            L" difference(s)";
        if(column==4) return L"Double-click / Enter to expand";
        return {};
    }
    const auto index = state.metadata_view_order[row];
    if (index >= state.focused_metadata_rows.size()) return {};
    const auto& item = state.focused_metadata_rows[index];
    switch (column) {
        case 0: return from_utf8(item.field);
        case 1: return preview_whitespace_text(from_utf8(item.original),
                                               state.show_whitespace);
        case 2: {
            const auto* decision = decision_for_row(state, item);
            return preview_whitespace_text(from_utf8(
                djmeta::review_visible_value(item.original, item.proposed,
                                             decision)), state.show_whitespace);
        }
        case 3: return from_utf8(djmeta::to_string(item.safety));
        case 4: return review_decision_caption(state, item);
        default: return {};
    }
}

void layout_musicbrainz_detail_pane(PreviewState& state) {
    if (!state.dialog || !state.metadata_list ||
        !state.musicbrainz_details || !state.musicbrainz_details_label ||
        state.resize_controls.empty()) return;
    const NativePreviewResizeChild *left=nullptr, *right=nullptr;
    for (const auto& child:state.resize_controls) {
        if (child.window==state.metadata_track_list) left=&child;
        if (child.window==state.metadata_list) right=&child;
    }
    if (!left || !right) return;
    RECT client{};
    GetClientRect(state.dialog,&client);
    const auto split=review_split_geometry(left->original,right->original,
        client.right-state.initial_client_width,
        client.bottom-state.initial_client_height,
        MulDiv(state.review_split_offset_96,state.active_dpi,96),
        MulDiv(160,state.active_dpi,96),
        MulDiv(180,state.active_dpi,96));
    const auto frame=split.detail;
    const int width=frame.right-frame.left;
    const int height=frame.bottom-frame.top;
    const bool active=state.show_candidate && state.musicbrainz_live_view &&
        state.candidate_source_index==state.selected_track_index;
    // Commit any user-adjusted widths even when this track switch hides the
    // online details table. Never defer capture until a hidden HWND is shown.
    if (state.online_detail_columns_applied)
        capture_review_grid_controls(state.musicbrainz_details,
            state.online_detail_grid,state.active_dpi);
    if (!active) {
        SetWindowPos(state.metadata_list,nullptr,frame.left,frame.top,
            (std::max)(8,width),(std::max)(8,height),
            SWP_NOZORDER|SWP_NOACTIVATE);
        ShowWindow(state.musicbrainz_details,SW_HIDE);
        ShowWindow(state.musicbrainz_details_label,SW_HIDE);
        return;
    }
    // Reserve a real caption line and vertical breathing room between the
    // browser and the nested table. The old +2/+17 geometry was overlapping
    // native ListView borders/fonts (visible at 100%-200% scaling).
    const auto regions=musicbrainz_pane_bounds(frame,state.active_dpi);
    const auto place=[&](HDWP& hdwp,HWND window,const RECT& bounds) {
        hdwp=DeferWindowPos(hdwp,window,nullptr,
            bounds.left,bounds.top,
            (std::max<int>)(8,bounds.right-bounds.left),
            (std::max<int>)(8,bounds.bottom-bounds.top),
            SWP_NOZORDER|SWP_NOACTIVATE|SWP_NOCOPYBITS);
        return hdwp!=nullptr;
    };
    HDWP defer=BeginDeferWindowPos(3);
    if (!defer) return;
    if (!place(defer,state.metadata_list,regions.hits)) return;
    if (!place(defer,state.musicbrainz_details_label,regions.caption)) return;
    if (!place(defer,state.musicbrainz_details,regions.details)) return;
    EndDeferWindowPos(defer);
    ShowWindow(state.musicbrainz_details_label,SW_SHOW);
    ShowWindow(state.musicbrainz_details,SW_SHOW);
    if (!state.online_detail_columns_applied && !state.online_detail_has_saved) {
        // Auto-size once for a new profile, not on each selection/resize.
        const int widths[]={28,23,32,17};
        const int available=(std::max)(160,static_cast<int>(regions.details.right-regions.details.left)-8);
        for (int i=0;i<4;++i)
            ListView_SetColumnWidth(state.musicbrainz_details,i,
                (std::max)(48,available*widths[i]/100));
        capture_review_grid_controls(state.musicbrainz_details,
            state.online_detail_grid,state.active_dpi);
    } else {
        apply_review_grid_controls(state.musicbrainz_details,
            state.online_detail_grid,state.active_dpi);
    }
    state.online_detail_columns_applied=true;
}

// Separate the exact-edition physical lane from MusicBrainz CUE browsing,
// unverified clipboard results and Discogs search snippets. The field choices
// exist only in this in-memory HWND and have no writer access.
bool qualified_online_field_preview(const PreviewState& state) {
    if (!state.dialog || !state.show_candidate ||
        !state.discogs_provider_selected || !state.discogs_live_view ||
        !state.musicbrainz_live_view || !state.musicbrainz_release_loaded ||
        state.stale || state.refreshing ||
        state.discogs_request || state.musicbrainz_request ||
        !state.online_physical_edition || !state.online_field_snapshot ||
        state.selected_track_index!=state.candidate_source_index ||
        state.selected_track_index!=state.online_edition_source ||
        state.selected_track_index>=state.entries.size())
        return false;
    const auto& entry=state.entries[state.selected_track_index];
    return entry.input.physical_source_qualified &&
           entry.handle->get_subsong_index()==0 &&
           !is_external_cue_locator(entry.input.source_path) &&
           state.online_physical_edition->provider=="discogs" &&
           !state.online_physical_edition->edition_id.empty();
}

#if defined(MMS_ENABLE_PHYSICAL_WRITES)
// A CUE write is a separate external-file transaction, never an SDK tag
// write. It is exposed only after explicit in-grid selected-byte review.
bool qualified_cue_write_preview(const PreviewState& state) {
    if (!state.dialog || !state.show_candidate ||
        !state.musicbrainz_release_loaded || state.stale || state.refreshing ||
        state.discogs_request || state.musicbrainz_request ||
        state.beatport_public_request || state.physical_write_pending->load() ||
        state.selected_track_index != state.candidate_source_index ||
        state.selected_track_index != state.cue_postimage_source ||
        state.selected_track_index >= state.entries.size() ||
        state.cue_postimage_discogs != state.discogs_live_view ||
        !state.cue_postimage_snapshot ||
        !state.cue_postimage_snapshot->eligible ||
        !state.cue_postimage_snapshot->verified_edition ||
        state.cue_postimage_snapshot->carrier != djmeta::CueCarrierKind::ExternalText ||
        !state.cue_value_preview || !state.cue_value_preview->eligible ||
        !state.cue_value_preview->changed ||
        state.cue_value_preview_indices.empty())
        return false;
    return is_external_cue_locator(
        state.entries[state.selected_track_index].input.source_path);
}

std::wstring printable_cue_consent_value(const std::string& raw) {
    const auto wide = from_utf8(raw);
    std::wstring out;
    for (const auto c : wide) {
        if (c == L'\r') out += L"\\r";
        else if (c == L'\n') out += L"\\n";
        else if (c == L'\t') out += L"\\t";
        else if (c < 32 || c == 127)
            throw std::invalid_argument(
                "CUE confirmation contains undisplayable control characters.");
        else out += c;
        if (out.size() > 6000)
            throw std::invalid_argument(
                "CUE confirmation is too long. Select fewer fields.");
    }
    return out;
}

std::wstring exact_cue_write_confirmation(
    const djmeta::online::CuePostimageReviewSnapshot& source,
    const ExternalCueHostReview& review) {
    std::wstring out =
        L"Write ONLY the selected external CUE metadata values?\n\nFile: " +
        printable_cue_consent_value(review.source_path) +
        L"\n\nThe original CUE is atomically replaced only after fresh "
        L"source, FILE-reference and edition checks. No audio tags or "
        L"FILE paths are changed.\n";
    std::size_t changes = 0;
    for (const auto index : review.selected_indices) {
        if (index >= source.rows.size())
            throw std::invalid_argument("CUE selection expired.");
        const auto& row = source.rows[index].reviewed;
        if (row.state == djmeta::online::FieldReviewState::Unchanged)
            continue;
        if (row.state != djmeta::online::FieldReviewState::NeedsReview ||
            row.original_values.size() != 1 ||
            row.candidate.values.size() != 1)
            throw std::invalid_argument("CUE change is not exactly reviewable.");
        out += L"\n";
        if (row.target == djmeta::online::CueReviewTarget::TrackLocal)
            out += L"Track " + std::to_wstring(row.track_ordinal + 1) + L" / ";
        else
            out += L"Album / ";
        out += printable_cue_consent_value(row.cue_field) + L":\n  OLD: " +
            printable_cue_consent_value(row.original_values.front()) +
            L"\n  NEW: " +
            printable_cue_consent_value(row.candidate.values.front()) + L"\n";
        ++changes;
        if (out.size() > 6000)
            throw std::invalid_argument(
                "Exact CUE confirmation exceeds display limit. Select fewer fields.");
    }
    if (changes == 0 || !review.postimage.changed)
        throw std::invalid_argument("No changed CUE values require writing.");
    out += L"\nChanges: " + std::to_wstring(changes) +
        L". Unchanged fields cause NO write.\n\nProceed?";
    if (out.size() > 6000)
        throw std::invalid_argument(
            "Exact CUE confirmation exceeds display limit. Select fewer fields.");
    return out;
}
#endif

void update_online_field_preview_controls(PreviewState& state) {
    if(!state.dialog) return;
    const bool ready=qualified_online_field_preview(state);
    for(int id:{IDC_ONLINE_INCLUDE_FIELDS,IDC_ONLINE_IGNORE_FIELDS,
                IDC_ONLINE_RESET_FIELDS,IDC_ONLINE_DATE_TARGET_LABEL,
                IDC_ONLINE_DATE_TARGET}) {
        ShowWindow(GetDlgItem(state.dialog,id),ready?SW_SHOW:SW_HIDE);
        EnableWindow(GetDlgItem(state.dialog,id),ready?TRUE:FALSE);
    }
    // Only the isolated acceptance variant contains a real SDK write action.
    // Shipping preview builds keep the same control completely invisible.
#if defined(MMS_ENABLE_PHYSICAL_WRITES)
    const bool local_decisions_present=
        state.selected_track_index<state.review_decisions.size() &&
        std::any_of(state.review_decisions[state.selected_track_index].begin(),
                    state.review_decisions[state.selected_track_index].end(),
                    [](const djmeta::ReviewDecision& value) {
                        return value.action==djmeta::ReviewAction::Accept ||
                               value.action==djmeta::ReviewAction::ManualValue;
                    });
    // The restricted QA one-file writer is online-only. It must never apply
    // a partial postimage while a different local decision is accepted.
    const bool physical_writer_ready=ready && !local_decisions_present &&
        state.online_field_preview &&
        state.online_field_preview->explicitly_changed>0 &&
        !state.online_included_fields.empty() &&
        !state.physical_write_pending->load();
    const bool cue_writer_ready=qualified_cue_write_preview(state);
    const bool writer_ready=physical_writer_ready || cue_writer_ready;
    SetDlgItemTextW(state.dialog,IDC_ONLINE_WRITE_SELECTED,
        cue_writer_ready?L"Write CUE":L"Write tags");
    ShowWindow(GetDlgItem(state.dialog,IDC_ONLINE_WRITE_SELECTED),
               writer_ready?SW_SHOW:SW_HIDE);
    EnableWindow(GetDlgItem(state.dialog,IDC_ONLINE_WRITE_SELECTED),
                 writer_ready?TRUE:FALSE);
#else
    ShowWindow(GetDlgItem(state.dialog,IDC_ONLINE_WRITE_SELECTED),SW_HIDE);
    EnableWindow(GetDlgItem(state.dialog,IDC_ONLINE_WRITE_SELECTED),FALSE);
#endif
    // Inspect release and the dedicated field-preview reset share a physical
    // row only when the latter is NOT active; never overlap visible actions.
    ShowWindow(GetDlgItem(state.dialog,IDC_METADATA_MB_LOAD_RELEASE),
        state.show_candidate && !ready?SW_SHOW:SW_HIDE);
}

void refresh_musicbrainz_detail_rows(PreviewState& state) {
    if (!state.musicbrainz_details) return;
    ListView_DeleteAllItems(state.musicbrainz_details);
    if (!state.show_candidate || !state.musicbrainz_live_view ||
        state.candidate_source_index!=state.selected_track_index) return;
    const auto index=native_online_selected_candidate_index(
        state.metadata_list,state.candidate_view_order,
        state.candidate_rows.size());
    if(!index || *index>=state.musicbrainz_detail_groups.size()) return;
    const auto& detail=state.musicbrainz_detail_groups[*index];
    // Render a bounded but substantial field inventory. Never silently hide
    // additional provider/local fields behind the former 50-row cutoff.
    constexpr std::size_t max_detail_rows=1024;
    for (std::size_t i=0;i<detail.size()&&i<max_detail_rows;++i) {
        const auto& row=detail[i];
        const auto field=from_utf8(row.field);
        const auto original=show_field_values(row.original_values);
        const bool local_original=djmeta::online::is_local_physical_original(row);
        const bool local_cue=djmeta::online::is_local_cue_inventory(row);
        const bool cue_previewed=state.cue_value_preview &&
            state.cue_value_preview->eligible &&
            state.cue_postimage_snapshot &&
            state.cue_postimage_source==state.selected_track_index &&
            state.cue_postimage_discogs==state.discogs_live_view &&
            djmeta::online::cue_detail_row_in_preview(
                *state.cue_postimage_snapshot,
                state.cue_value_preview_indices,row);
        bool included=false;
        std::wstring selected_target;
        if (qualified_online_field_preview(state)) {
            auto field_index=djmeta::online::physical_discogs_stageable_field_index(
                *state.online_physical_edition,
                state.online_field_snapshot->evidence,row,true);
            if(!field_index)
                field_index=djmeta::online::physical_discogs_master_field_index(
                    *state.online_physical_edition,
                    state.online_field_snapshot->evidence,row,true);
            included=field_index && std::find(
                state.online_included_fields.begin(),
                state.online_included_fields.end(),*field_index)!=
                    state.online_included_fields.end();
            if(included) {
                if(const auto it=state.online_date_targets.find(*field_index);
                   it!=state.online_date_targets.end())
                    selected_target=from_utf8(it->second);
            }
        }
        const auto proposed=(local_original || local_cue)
            ? L"(not supplied)" : show_field_values(row.candidate.values);
        std::wstring status=row.reason=="local_physical_inventory_overflow"
            ? L"More original tags" :
            row.candidate.field=="MATCH_DIAGNOSTIC"
            ? (row.state==djmeta::online::FieldReviewState::Unchanged
                ? L"Suggested identity only" : L"Not safely matched") :
            local_original ? L"Keep original" :
            local_cue ? L"Keep original CUE" :
            cue_previewed ? (row.state==djmeta::online::FieldReviewState::Unchanged
                              ? L"Previewed: no-op" : L"Previewed: change") :
            included ? (selected_target.empty()?L"Included (preview)":
                L"Included -> "+selected_target) :
            qualified_online_field_preview(state) &&
            row.state==djmeta::online::FieldReviewState::NeedsReview &&
            djmeta::online::online_date_requires_explicit_target(row.candidate)
                ? L"Date policy needed" :
            row.reason=="musicbrainz_live_search_edition_date_display_only"
                ? L"Edition date only" :
            row.reason=="musicbrainz_live_search_isrc_identity_only"
                ? L"Recording ID only" :
            row.state==
            djmeta::online::FieldReviewState::Blocked ? L"Blocked"
            : row.state==djmeta::online::FieldReviewState::Unchanged
            ? L"No change" : L"Review";
        if(!local_original && !local_cue) {
            const auto preference=djmeta::online::online_field_preference_note(row,state.provider_preferences);
            if(preference.starts_with("Field preference") ||
               preference.starts_with("Physical tag preview excluded"))
                status+=L" | "+from_utf8(preference);
        }
        if(manual_source_comparison_group(state,*index)) {
            const auto comparison=djmeta::online::manual_source_comparison_note(detail,i);
            if(!comparison.empty()) status+=L" | "+from_utf8(comparison);
        }
        if (!insert_native_preview_detail_row(state.musicbrainz_details,
              static_cast<int>(i),field,original,proposed,status,
              static_cast<LPARAM>(i)))
            throw std::runtime_error("Native candidate detail columns could not be populated.");
    }
    if (detail.size()>max_detail_rows) {
        const auto count=std::to_wstring(detail.size()-max_detail_rows);
        if (!insert_native_preview_detail_row(state.musicbrainz_details,
              static_cast<int>(max_detail_rows),
              L"Additional fields not displayed",count,L"",
              L"Limit reached; no writes",-1))
            throw std::runtime_error("Native detail overflow warning could not be displayed.");
    }
    // The online selection changes the actual foobar raw naming expression
    // in memory. Show that delta alongside field proposals, not in a popup
    // and never as an already validated filesystem destination.
    if(qualified_online_field_preview(state) &&
       state.online_field_preview && state.online_raw_route_valid) {
        const int row=static_cast<int>(
            (std::min)(detail.size(),max_detail_rows))+
            (detail.size()>max_detail_rows ? 1 : 0);
        if(!insert_native_preview_detail_row(state.musicbrainz_details,
             row,L"Raw filename (what-if)",
             from_utf8(state.online_raw_route_before),
             from_utf8(state.online_raw_route_after),
             state.online_raw_route_before==state.online_raw_route_after
                ? L"No naming delta" : L"Raw delta; not FileOps",-2))
            throw std::runtime_error("Online naming comparison could not be shown.");
    }
    if(!native_sort_evidence_details(state.musicbrainz_details,
          state.online_detail_grid.sort_column,
          state.online_detail_grid.sort_descending))
        throw std::runtime_error("Native evidence sort source identity failed.");
    show_review_grid_sort_arrow(state.musicbrainz_details,
                                state.online_detail_grid);
}

void update_musicbrainz_browse_headers(PreviewState& state) {
    if (!state.metadata_list) return;
    const bool browse=state.show_candidate && state.musicbrainz_live_view &&
        state.candidate_source_index==state.selected_track_index;
    const wchar_t* names[5]={L"Field",L"Original",L"Proposed",L"Source",L"Status"};
    if (state.existing_tags_view && !state.show_candidate) {
        names[0]=L"Tag field"; names[1]=L"All original values";
        names[2]=L""; names[3]=L"Source"; names[4]=L"Write status";
    }
    if (browse) {
        if(pasted_comparison_group_view(state)) {
            names[0]=L"Comparison group";
            names[1]=state.cue_candidate_comparison_mode
                ? L"CUE original" : L"Physical";
            names[2]=L"Pasted";
            names[3]=L"Origin";
            names[4]=L"Review";
        } else {
            names[0]=state.musicbrainz_release_loaded
                ? L"Album / Track" : L"Recording / Release";
            names[1]=state.musicbrainz_release_loaded?L"Current":L"Artist";
            names[2]=state.musicbrainz_release_loaded?L"Suggested":L"Date";
            names[3]=L"Source";
            names[4]=state.musicbrainz_release_loaded?L"Match":L"Identity check";
        }
    }
    for(int i=0;i<5;++i) {
        LVCOLUMNW column{};
        column.mask=LVCF_TEXT;
        column.pszText=const_cast<LPWSTR>(names[i]);
        ListView_SetColumn(state.metadata_list,i,&column);
    }
    // Widths are a user setting, not a property of the selected track.
    // Apply only when changing between review and candidate modes; never
    // when a list is repainted, resorted, or another track is selected.
    if (browse != state.musicbrainz_browse_columns_active) {
        if (!browse && state.musicbrainz_browse_columns_active) {
            capture_review_grid_controls(state.metadata_list,
                state.candidate_detail_grid,state.active_dpi);
        }
        if (browse)
            apply_review_grid_controls(state.metadata_list,
                state.candidate_detail_grid,state.active_dpi);
        else
            apply_review_grid_controls(state.metadata_list,
                state.show_candidate?state.candidate_detail_grid:state.detail_grid,
                state.active_dpi);
        state.musicbrainz_browse_columns_active=browse;
    }
}

// The exact same provider/edition identity fence is used by the native
// button and BOTH explicit Load handlers. ListView position, displayed title,
// and a provider result ID alone are never sufficient for a network request.
bool online_selected_release_verified(const PreviewState& state,int selected,
                                      const NativeBrowserCandidateKey* pending_key=nullptr) {
    if(!state.metadata_list || !state.show_candidate ||
       !state.musicbrainz_live_view ||
       state.candidate_source_index!=state.selected_track_index ||
       selected<0 || ListView_GetSelectedCount(state.metadata_list)!=1 ||
       static_cast<std::size_t>(selected)>=state.candidate_view_order.size())
        return false;
    const auto rowid=state.candidate_view_order[static_cast<std::size_t>(selected)];
    if(!native_online_view_selection_matches(
           state.metadata_list,state.candidate_view_order,
           state.candidate_rows.size(),selected) ||
       rowid>=state.candidate_rows.size() ||
       state.candidate_rows[rowid].candidate.scope!=
           djmeta::online::EvidenceScope::Edition)
        return false;
    const std::string_view expected_provider=state.discogs_live_view
        ? "discogs" : "musicbrainz";
    if(!state.discogs_live_view &&
       state.musicbrainz_kind!=djmeta::online::musicbrainz::SearchKind::Release)
        return false;
    std::vector<NativeBrowserCandidateKey> visible;
    visible.reserve(state.candidate_view_order.size());
    for(const auto index:state.candidate_view_order) {
        if(index>=state.candidate_rows.size()) return false;
        const auto& row=state.candidate_rows[index];
        visible.push_back({row.candidate.provider,row.candidate.source_id,row.field});
    }
    std::vector<std::string> verified_ids;
    if(state.discogs_live_view) {
        verified_ids.reserve(state.discogs_results.size());
        for(const auto& hit:state.discogs_results)
            verified_ids.push_back(
                std::string(hit.kind==djmeta::online::discogs::EntityKind::Master
                    ? "master:" : "release:")+std::to_string(hit.id));
    } else {
        verified_ids.reserve(state.musicbrainz_results.size());
        for(const auto& hit:state.musicbrainz_results)
            if(hit.kind==djmeta::online::musicbrainz::SearchKind::Release)
                verified_ids.push_back(hit.mbid);
    }
    if(pending_key)
        return std::string_view((*pending_key)[0])==expected_provider &&
            native_verified_pending_release_row(
            visible,static_cast<std::size_t>(selected),
            static_cast<std::size_t>(ListView_GetSelectedCount(state.metadata_list)),
            *pending_key,verified_ids);
    return native_verified_release_row(
        visible,static_cast<std::size_t>(selected),
        expected_provider,verified_ids);
}

// The native action is enabled only for the selected verified release, not
// merely when some unrelated release is present in provider results.
void update_online_release_load_button(PreviewState& state) {
    if(!state.dialog || !state.metadata_list) return;
    // In a pasted comparison this same native action slot is explicitly
    // read-only. Keep the independent Import clipboard action for starting
    // a new comparison, and never present a pasted candidate as a release.
    const bool pasted=pasted_comparison_group_view(state) &&
        !state.cue_inspection_mode && !state.cue_candidate_comparison_mode;
    SetDlgItemTextW(state.dialog,IDC_METADATA_MB_LOAD_RELEASE,
        pasted ? L"Add pasted source" : L"Inspect release tracks");
    if(pasted) {
        EnableWindow(GetDlgItem(state.dialog,IDC_METADATA_MB_LOAD_RELEASE),
                     manual_source_comparison_can_add(state)?TRUE:FALSE);
        update_online_field_preview_controls(state);
        return;
    }
    std::vector<std::string> exact_ids;
    if(state.discogs_live_view) {
        for(const auto& hit:state.discogs_results) {
            const bool master=hit.kind==djmeta::online::discogs::EntityKind::Master;
            exact_ids.push_back(std::string(master?"master:":"release:")+
                                std::to_string(hit.id));
        }
    } else {
        for(const auto& hit:state.musicbrainz_results)
            if(hit.kind==djmeta::online::musicbrainz::SearchKind::Release)
                exact_ids.push_back(hit.mbid);
    }
    std::string selected_identity;
    const int selected=ListView_GetNextItem(state.metadata_list,-1,LVNI_SELECTED);
    if(selected>=0 && static_cast<std::size_t>(selected)<state.candidate_view_order.size()) {
        const auto index=state.candidate_view_order[static_cast<std::size_t>(selected)];
        if(index<state.candidate_rows.size())
            selected_identity=state.candidate_rows[index].candidate.source_id;
    }
    const bool ready=online_selected_release_verified(state,selected) &&
        native_release_loadable(
        state.show_candidate && state.musicbrainz_live_view &&
            state.musicbrainz_kind==djmeta::online::musicbrainz::SearchKind::Release,
        state.musicbrainz_release_loaded,
        state.candidate_source_index==state.selected_track_index,
        state.discogs_request!=nullptr || state.musicbrainz_request!=nullptr ||
            state.beatport_public_request!=nullptr,
        selected_identity,exact_ids,ListView_GetSelectedCount(state.metadata_list));
    EnableWindow(GetDlgItem(state.dialog,IDC_METADATA_MB_LOAD_RELEASE),
                 native_workspace_action_ready(state.stale,ready)?TRUE:FALSE);
    update_online_field_preview_controls(state);
}

// A display-only sort/filter must not discard a live source-bound online
// context or retarget it to another marked track. In particular a pending
// lookup may complete while its detail source is hidden by a Review filter.
bool master_detail_context_retained(const PreviewState& state) {
    return !state.online_included_fields.empty() ||
        state.online_field_snapshot.has_value() ||
        state.online_physical_edition.has_value() ||
        state.musicbrainz_request || state.discogs_request ||
        state.beatport_public_request || state.cue_target_job ||
        (state.candidate_source_index==state.selected_track_index &&
            (!state.candidate_rows.empty() || state.musicbrainz_live_view ||
             state.discogs_live_view || state.cue_inspection_mode ||
             state.cue_candidate_comparison_mode));
}

std::wstring master_detail_filter_notice(const PreviewState& state) {
    if(!state.show_metadata || state.selected_track_index>=state.entries.size() ||
       !master_detail_context_retained(state) ||
       std::find(state.track_view_order.begin(),state.track_view_order.end(),
                 state.selected_track_index)!=state.track_view_order.end())
        return {};
    return L" Current detail source is hidden by the track filter; its evidence "
           L"is retained. Clear the track filter to see that source. "
           L"Marked tracks are a separate action scope.";
}

// Every Review refresh uses the live dispatch audit, including selection,
// Accept/Reject/Reset and Undo; a tab-switch-only suffix goes stale.
void set_joint_preview_hint(PreviewState& state, const std::wstring& detail) {
    const NativeWorkflowPresentationFence fence(state,state.workflow_hint_presentation_revision);
    if(!fence.current()) return;
    const auto decision=current_unified_preview_decision(state,state.entries.size());
    if(!fence.current()) return;
    // Prioritize the exact dispatch blocker over optional track details.
    const auto hint=decision.preview_allowed
        ? detail+master_detail_filter_notice(state)+L" "+decision.reason
        : joint_preview_blocked_hint(decision);
    SetDlgItemTextW(state.dialog,IDC_BATCH_HINT,
        native_workspace_display_hint(state.stale,hint.c_str()));
}

void update_local_review_hint(PreviewState& state) {
    if(!state.dialog || !state.show_metadata || state.show_candidate ||
       state.existing_tags_view) return;
    const NativeWorkflowPresentationFence fence(state,state.workflow_hint_presentation_revision);
    if(!fence.current()) return;
    const std::wstring scope_notice=native_review_action_scope_hint(
        static_cast<int>(SendDlgItemMessageW(state.dialog,
            IDC_METADATA_REVIEW_SCOPE,CB_GETCURSEL,0,0)));
    if(!fence.current()) return;
    if(state.selected_track_index>=state.track_summaries.size()) {
        set_joint_preview_hint(state,scope_notice+
            L" No tracks match this filter. Choose All tracks to restore the full list.");
        return;
    }
    const auto summary=state.track_summaries[state.selected_track_index];
    const auto count=ListView_GetSelectedCount(state.metadata_track_list);
    if(!fence.current()) return;
    std::wstring notice=scope_notice+L" "+native_review_scope_hint(
        static_cast<std::size_t>(count),
        summary.music_changes,summary.extended_changes,
        summary.review_required,state.focused_metadata_rows.empty());
    notice+=L" Staged edits: "+std::to_wstring(summary.staged_changes)+
            L"; pending proposals: "+std::to_wstring(summary.pending_proposals)+
            L". Filter changes only the visible review queue.";
    if(state.review_pending_only)
        notice=L"Pending only (display); track/batch scopes unchanged. "+
            std::wstring(state.focused_metadata_rows.empty()
                ?L"No pending proposals; right-click to show all decisions. "
                :L"Decided proposals retained in the full preview. ")+notice;
    // Read-only exact physical ORIGINAL: never a new rule or proposal.
    // No virtual/CUE carrier, batch scan, provider fetch or metadata write.
    if(!state.stale && !state.refreshing &&
       state.selected_track_index<state.entries.size() &&
       state.selected_track_index<state.analyses.size()) {
        const auto& entry=state.entries[state.selected_track_index];
        const auto handle=entry.handle;
        const auto fingerprint=entry.input_fingerprint;
        const bool physical=entry.input.physical_source_qualified &&
            !is_external_cue_locator(entry.input.source_path);
        if(physical && handle && handle->get_subsong_index()==0) {
            if(!fence.current()) return;
            const auto info=handle->get_info_ref();
            if(!fence.current()) return;
            const auto original=metadata_from_file_info(info->info());
            if(!fence.current()) return;
            if(djmeta::fingerprint(original)==fingerprint) {
                const auto mix=djmeta::review_title_version(original);
                if(mix.state==djmeta::TitleVersionReviewState::Candidate)
                    notice+=L" TITLE suffix '"+from_utf8(mix.suffix)+
                        L"' has no VERSION field. Review only; no automatic split.";
                else if(mix.state==djmeta::TitleVersionReviewState::Consistent)
                    notice+=L" TITLE suffix '"+from_utf8(mix.suffix)+
                        L"' matches VERSION. No change.";
                else if(mix.state==djmeta::TitleVersionReviewState::Conflict)
                    notice+=L" TITLE suffix '"+from_utf8(mix.suffix)+
                        L"' conflicts with VERSION '"+from_utf8(mix.version)+
                        L"'. Review manually; no automatic split.";
                else if(mix.state==djmeta::TitleVersionReviewState::Ambiguous)
                    notice+=L" TITLE/VERSION identity ambiguous. Original values preserved.";
            } else
                notice+=L" TITLE/VERSION diagnostic unavailable: source changed; refresh.";
        }
    }
    if(fence.current()) set_joint_preview_hint(state,notice);
}

void update_metadata_table(PreviewState& state) {
    if(!state.existing_tags_view || state.show_candidate)
        state.existing_tag_source=static_cast<std::size_t>(-1);
    if (state.show_candidate) {
        update_online_field_preview_controls(state);
        // Candidate counts describe result identities, not field-change rows.
        // Update headers when entering live search, not just on tab switch.
        const wchar_t* candidate_headers[3]={
            state.musicbrainz_live_view
                ? (pasted_comparison_group_view(state)?L"Groups":L"Hits") : L"Tags",
            state.musicbrainz_live_view?L"Blocked":L"Diffs",
            state.musicbrainz_live_view?L"":L"Block"
        };
        for (int i=0;i<3;++i) {
            LVCOLUMNW column{};
            column.mask=LVCF_TEXT;
            column.pszText=const_cast<LPWSTR>(candidate_headers[i]);
            ListView_SetColumn(state.metadata_track_list,i+1,&column);
        }
        // A new track cannot reset a user-resized column. The online
        // track grid is initialized only when entering candidate mode.
        const bool browse_track=state.musicbrainz_live_view &&
            state.candidate_source_index==state.selected_track_index;
        if (browse_track && !state.candidate_online_track_columns_active) {
            capture_review_grid_controls(state.metadata_track_list,
                state.candidate_track_grid,state.active_dpi);
            ListView_SetColumnWidth(state.metadata_track_list,3,0);
            state.candidate_online_track_columns_active=true;
        } else if (!browse_track && state.candidate_online_track_columns_active) {
            // The fourth column is only meaningless during online browsing.
            const bool visible=(state.candidate_track_grid.visible_mask & (1u<<3))!=0;
            ListView_SetColumnWidth(state.metadata_track_list,3,
                visible ? MulDiv(state.candidate_track_grid.widths[3],
                                 state.active_dpi,96) : 0);
            state.candidate_online_track_columns_active=false;
        }
        const bool selected_valid = state.selected_track_index < state.entries.size();
        const bool physical = selected_valid &&
            state.entries[state.selected_track_index].input.physical_source_qualified &&
            !is_external_cue_locator(
                state.entries[state.selected_track_index].input.source_path);
        const bool selected_cue_preview = selected_valid &&
            state.candidate_source_index == state.selected_track_index &&
            (state.cue_inspection_mode || state.cue_candidate_comparison_mode);
        EnableWindow(GetDlgItem(state.dialog, IDC_METADATA_IMPORT_CANDIDATE),
                     native_workspace_action_ready(
                         state.stale,physical || selected_cue_preview)?TRUE:FALSE);
        const bool cue_readable = selected_valid &&
            (is_external_cue_locator(
                state.entries[state.selected_track_index].input.source_path) ||
             (physical && state.entries[state.selected_track_index].handle->get_subsong_index() == 0) ||
             // A foobar embedded CUE may be selected as a virtual track.
             // Enable read-only inspection, not physical/tag write access.
             (!is_external_cue_locator(
                 state.entries[state.selected_track_index].input.source_path) &&
              state.entries[state.selected_track_index].handle->get_subsong_index() != 0));
        EnableWindow(GetDlgItem(state.dialog, IDC_METADATA_INSPECT_CUE),
                     native_workspace_action_ready(state.stale,cue_readable)?TRUE:FALSE);
        const auto precision_gate=publish_marked_precision_cue_gate(state);
        const bool pending_online=state.discogs_request ||
            state.musicbrainz_request || state.beatport_public_request;
        EnableWindow(GetDlgItem(state.dialog, IDC_METADATA_MB_SEARCH),
            native_online_lookup_can_cancel(
                pending_online,state.online_user_cancel_requested) ||
            ((physical || (!state.beatport_offline_selected && cue_readable)) &&
             !pending_online && !state.stale) ? TRUE : FALSE);
        // Preserve the candidate, not its old sorted view row.
        NativeBrowserCandidateKey selected_browser_key{};
        bool had_browser_selection=false;
        const int selected_before=ListView_GetNextItem(
            state.metadata_list,-1,LVNI_SELECTED);
        if (selected_before>=0 &&
            static_cast<std::size_t>(selected_before)<state.candidate_view_order.size()) {
            const auto old_index=state.candidate_view_order[
                static_cast<std::size_t>(selected_before)];
            if (old_index<state.candidate_rows.size()) {
                const auto& old=state.candidate_rows[old_index];
                selected_browser_key={
                    old.candidate.provider,old.candidate.source_id,old.field};
                had_browser_selection=true;
            }
        }
        state.candidate_view_order.clear();
        if ((physical || state.cue_inspection_mode ||
             state.cue_candidate_comparison_mode || state.musicbrainz_live_view) &&
            state.selected_track_index == state.candidate_source_index) {
            state.candidate_view_order=native_candidate_view_order(
                state.candidate_rows.size(),state.candidate_sort_column,
                state.candidate_sort_descending,
                [&](std::size_t row,int column) {
                    return candidate_cell_text(state.candidate_rows[row],column);
                });
        }
        ListView_SetItemCountEx(state.metadata_list,
            static_cast<int>(state.candidate_view_order.size()),
            LVSICF_NOINVALIDATEALL | LVSICF_NOSCROLL);
        layout_musicbrainz_detail_pane(state);
        update_musicbrainz_browse_headers(state);
        if (state.musicbrainz_live_view &&
            state.candidate_source_index==state.selected_track_index) {
            std::vector<NativeBrowserCandidateKey> visible_keys;
            visible_keys.reserve(state.candidate_view_order.size());
            for(const auto index:state.candidate_view_order) {
                const auto& row=state.candidate_rows.at(index);
                visible_keys.push_back({
                    row.candidate.provider,row.candidate.source_id,row.field});
            }
            const auto match=had_browser_selection
                ? native_browser_identity_match(visible_keys,selected_browser_key)
                : NativeBrowserIdentityMatch{};
            const bool found=match.unique_row.has_value();
            const std::size_t target=match.unique_row.value_or(0);
            const int selected_now=ListView_GetNextItem(
                state.metadata_list,-1,LVNI_SELECTED);
            if(match.ambiguous) {
                // A duplicated provider/edition/field cannot silently inherit
                // the old selected row after a search, sort or page refresh.
                state.updating_musicbrainz_selection=true;
                ListView_SetItemState(state.metadata_list,-1,0,
                                      LVIS_SELECTED|LVIS_FOCUSED);
                state.updating_musicbrainz_selection=false;
            } else if(!state.candidate_view_order.empty() &&
                      native_browser_selection_requires_reset(
                          found,selected_now,target)) {
                state.updating_musicbrainz_selection=true;
                ListView_SetItemState(state.metadata_list,-1,0,LVIS_SELECTED);
                ListView_SetItemState(state.metadata_list,static_cast<int>(target),
                    LVIS_SELECTED|LVIS_FOCUSED,LVIS_SELECTED|LVIS_FOCUSED);
                state.updating_musicbrainz_selection=false;
            }
            refresh_musicbrainz_detail_rows(state);
        } else {
            ListView_DeleteAllItems(state.musicbrainz_details);
        }
        update_online_release_load_button(state);
        InvalidateRect(state.metadata_list, nullptr, FALSE);
        InvalidateRect(state.metadata_track_list, nullptr, FALSE); // counts may change after import
        const std::wstring hint = !selected_valid
            ? L"Select an audio file or CUE to inspect. No files are written."
            : state.musicbrainz_live_view &&
              state.candidate_source_index == state.selected_track_index
            ? (state.musicbrainz_release_loaded
                ? L"Release details and tentative CUE assignment, read-only. "
                  L"Unmatched tracks are blocked. No tags were written."
                : state.search_attempt_notice.empty()
                    ? L"Select a candidate for its field-by-field identity evidence. "
                      L"Online search rank is not match certainty; no files changed."
                    : state.search_attempt_notice)
            : state.cue_inspection_mode &&
              state.candidate_source_index == state.selected_track_index
            ? L"Source CUE metadata displayed read-only. To compare a clipboard candidate, "
              L"use @scope=edition for album, or @scope=recording and "
              L"@cue_track_ordinal=N for an exact CUE track. No tags were written."
            : state.cue_candidate_comparison_mode &&
              state.candidate_source_index == state.selected_track_index
            ? L"Manual clipboard evidence (provider unverified). CUE album / track comparison "
              L"only; Review/Blocked are not write approvals. No files were changed."
            : !physical
            ? L"Select Inspect CUE first, then Import clipboard to compare source "
              L"metadata. Direct virtual-subtrack writes remain blocked."
            : !state.candidate_view_order.empty()
            ? L"Pasted evidence (provider unverified). No change / Review / Blocked are "
              L"comparison statuses, not write approvals. No tags were written."
            : native_empty_online_candidate_hint(
                state.discogs_provider_selected,
                state.beatport_offline_selected);
        const auto joint_hint=hint+master_detail_filter_notice(state)+
            L" Precision CUE entry: "+precision_gate.reason;
        SetDlgItemTextW(state.dialog, IDC_BATCH_HINT,
            native_workspace_display_hint(state.stale,joint_hint.c_str()));
        return;
    }
    // A separate inventory mode is not a proposal and can never be accepted.
    if (state.existing_tags_view) {
        std::vector<std::size_t> selected_fields;
        std::optional<std::size_t> focused_field;
        if(state.existing_tag_source==state.selected_track_index) {
            selected_fields=selected_native_view_ids(state.metadata_list,state.existing_tag_view_order);
            const int focused=ListView_GetNextItem(state.metadata_list,-1,LVNI_FOCUSED);
            if(focused>=0) focused_field=original_tag_field_at(state,static_cast<std::size_t>(focused));
        }
        djmeta::MetadataDocument document;
        bool qualified=false;
        if(state.selected_track_index<state.entries.size()) {
            const auto& entry=state.entries[state.selected_track_index];
            verify_snapshot(entry);
            if(entry.input.physical_source_qualified && entry.handle->get_subsong_index()==0) {
                document=metadata_from_file_info(entry.handle->get_info_ref()->info());
                if(document.fields.size()>10000 || djmeta::fingerprint(document)!=entry.input_fingerprint)
                    throw std::runtime_error("Original tag inventory changed or exceeds its display limit.");
                qualified=true;
            }
        }
        std::vector<std::pair<std::wstring,std::wstring>> labels;
        std::vector<djmeta::MetadataDiffRow> sort_rows;
        labels.reserve(document.fields.size()); sort_rows.reserve(document.fields.size());
        for(std::size_t field=0;field<document.fields.size();++field) {
            const auto& original=document.fields[field];
            labels.emplace_back(from_utf8(original.name),show_field_values(original.values));
            djmeta::MetadataDiffRow sort_row;
            sort_row.field=original.name; sort_row.original=to_utf8(labels.back().second);
            sort_rows.push_back(std::move(sort_row));
        }
        auto order=djmeta::sort_metadata_diff_rows(sort_rows,{},
            state.detail_grid.sort_column==0?1:state.detail_grid.sort_column==1?2:-1,
            state.detail_grid.sort_descending);
        std::erase_if(order,[&](std::size_t field) {
            return !djmeta::literal_name_contains(document.fields[field].name,state.original_tag_query);
        });
        state.existing_tag_document=std::move(document);
        state.existing_tag_rows=std::move(labels); state.existing_tag_view_order=order;
        // Inventory field ordinals can never be reused as normalization proposal IDs.
        state.focused_track_index=static_cast<std::size_t>(-1);
        state.existing_tag_source=qualified?state.selected_track_index:static_cast<std::size_t>(-1);
        ListView_SetItemCountEx(state.metadata_list,static_cast<int>(order.size()),
            LVSICF_NOINVALIDATEALL|LVSICF_NOSCROLL);
        ListView_SetItemState(state.metadata_list,-1,0,LVIS_SELECTED|LVIS_FOCUSED);
        const std::set<std::size_t> selected_set(selected_fields.begin(),selected_fields.end());
        const bool all_selected=!order.empty() && std::all_of(order.begin(),order.end(),
            [&](std::size_t field) {return selected_set.contains(field);});
        if(all_selected) ListView_SetItemState(state.metadata_list,-1,LVIS_SELECTED,LVIS_SELECTED);
        for(std::size_t visible=0;visible<order.size();++visible) {
            if(!all_selected && selected_set.contains(order[visible]))
                ListView_SetItemState(state.metadata_list,static_cast<int>(visible),LVIS_SELECTED,LVIS_SELECTED);
            if(focused_field && order[visible]==*focused_field)
                ListView_SetItemState(state.metadata_list,static_cast<int>(visible),LVIS_FOCUSED,LVIS_FOCUSED);
        }
        set_joint_preview_hint(state,
            L"Original physical textual tags; Field contains filters names only. Sort by Field or Original. Ctrl+A selects all displayed fields; "
            L"Ctrl+C or right-click copies original field numbers and separate ordered values. "
            L"Read-only; virtual CUE subtracks are excluded. Pending-only does not filter this inventory.");
        InvalidateRect(state.metadata_list,nullptr,FALSE);
        return;
    }
    // Preserve source-local proposal identity rather than virtual row position.
    std::set<std::size_t> selected_proposals;
    if (state.metadata_list &&
        state.focused_track_index == state.selected_track_index) {
        int row = -1;
        while ((row = ListView_GetNextItem(state.metadata_list, row, LVNI_SELECTED)) >= 0) {
            const auto view_row = static_cast<std::size_t>(row);
            if (view_row < state.metadata_view_order.size() &&
                state.metadata_view_order[view_row] < state.focused_metadata_rows.size())
                selected_proposals.insert(
                    state.focused_metadata_rows[state.metadata_view_order[view_row]].proposal_index);
        }
    }
    auto focused_rows = djmeta::selected_track_diffs(
        state.metadata_rows, state.metadata_row_index,
        state.selected_track_index, state.metadata_focus);
    if(state.review_pending_only)
        focused_rows=djmeta::pending_review_diffs(focused_rows,state.review_decisions);
    // A failed decision projection must not replace the old row identities
    // while the HWND still displays its previous owner-data row map.
    state.focused_metadata_rows=std::move(focused_rows);
    state.focused_track_index = state.selected_track_index;
    const int logical_sort_column = state.detail_grid.sort_column == 4
        ? 99 : state.detail_grid.sort_column + 1;
    auto sorted_proposals = djmeta::sort_metadata_diff_rows(
        state.focused_metadata_rows, state.source_labels,
        logical_sort_column, state.detail_grid.sort_descending);
    if (state.detail_grid.sort_column == 4) {
        std::stable_sort(sorted_proposals.begin(), sorted_proposals.end(),
            [&](std::size_t a, std::size_t b) {
                const auto lhs = review_decision_caption(state, state.focused_metadata_rows[a]);
                const auto rhs = review_decision_caption(state, state.focused_metadata_rows[b]);
                return state.detail_grid.sort_descending ? lhs > rhs : lhs < rhs;
            });
    }
    // Projection validates every sorted index before any native ListView access.
    const auto grouped=djmeta::group_review_rows(
        state.focused_metadata_rows,sorted_proposals,state.review_group_expanded);
    state.metadata_view_order=grouped.row_order;
    state.metadata_view_group=grouped.group_at_row;
    state.review_group_counts=grouped.counts;
    if (state.metadata_list) {
        ListView_SetItemCountEx(state.metadata_list,
            static_cast<int>(state.metadata_view_order.size()),
            LVSICF_NOINVALIDATEALL | LVSICF_NOSCROLL);
        ListView_SetItemState(state.metadata_list, -1, 0, LVIS_SELECTED);
        for (std::size_t row = 0; row < state.metadata_view_order.size(); ++row) {
            const auto index=state.metadata_view_order[row];
            if(index<state.focused_metadata_rows.size() &&
               selected_proposals.count(
                   state.focused_metadata_rows[index].proposal_index))
                ListView_SetItemState(state.metadata_list, static_cast<int>(row),
                    LVIS_SELECTED, LVIS_SELECTED);
        }
        InvalidateRect(state.metadata_list, nullptr, FALSE);
    }
    update_local_review_hint(state);
}

void clear_track_name_query(PreviewState& state) {
    state.track_name_query.clear();
    if(state.dialog) SetDlgItemTextW(state.dialog,IDC_METADATA_NAME_QUERY,L"");
}

void update_master_table(PreviewState& state) {
    // Retain every underlying source identity, not just the focused row.
    // This is essential for Selected tracks actions after a sort/filter.
    const auto previously_selected =
        selected_native_view_ids(state.metadata_track_list, state.track_view_order);
    // Immutable source names are parsed once when capturing/refreshing the
    // snapshot. Avoid 54k repeated string allocations on every review action.
    if(state.cached_track_sort_labels.size()!=state.entries.size())
        throw std::runtime_error("Track sort-label cache is stale; refresh snapshot.");
    std::vector<std::size_t> sorted_sources;
    if(state.track_grid.sort_column==0) {
        // File identity/name cannot be edited by in-memory review decisions.
        // Reuse the stable filename sort during 54k-track batch approvals.
        auto& cached=state.track_grid.sort_descending
            ? state.cached_name_order_descending
            : state.cached_name_order_ascending;
        if(cached.size()!=state.entries.size())
            cached=djmeta::sort_track_summaries(
                state.track_summaries,state.cached_track_sort_labels,
                0,state.track_grid.sort_descending);
        sorted_sources=cached;
    } else {
        // Review counts change after Accept/Reject/Reset: always re-sort
        // those dynamic columns against the newly refreshed summaries.
        sorted_sources=djmeta::sort_track_summaries(
            state.track_summaries,state.cached_track_sort_labels,
            state.track_grid.sort_column,state.track_grid.sort_descending);
    }
    state.track_view_order = djmeta::filter_track_view(
        state.track_summaries, sorted_sources, state.track_discovery);
    state.track_view_order=djmeta::filter_track_names(
        state.cached_track_sort_labels,state.track_view_order,state.track_name_query);
    const std::set<std::size_t> visible(state.track_view_order.begin(),
                                        state.track_view_order.end());
    std::vector<std::size_t> selected;
    for (const auto id : previously_selected)
        if (visible.count(id) != 0) selected.push_back(id);
    // Detail identity and the marked action scope are independent. Sorting
    // or filtering cannot replace a visible current source just because it
    // is unmarked (including an explicitly chosen navigation target).
    // If its live evidence is hidden, keep that source until explicit
    // navigation; never invent marks or silently retire its provider state.
    const bool current_visible=visible.count(state.selected_track_index)!=0;
    const bool retain_hidden=state.selected_track_index<state.entries.size() &&
        master_detail_context_retained(state);
    if(!current_visible && !retain_hidden)
        state.selected_track_index=!selected.empty()?selected.front():
            state.track_view_order.empty()?state.track_summaries.size():
            state.track_view_order.front();
    if (!state.metadata_track_list) return;
    state.updating_track_selection = true;
    ListView_SetItemCountEx(state.metadata_track_list,
        static_cast<int>(state.track_view_order.size()),
        LVSICF_NOINVALIDATEALL | LVSICF_NOSCROLL);
    restore_native_view_selection(state.metadata_track_list, state.track_view_order,
                                  selected, state.selected_track_index);
    state.updating_track_selection = false;
    // A filter rebuild may erase every explicit mark without emitting an
    // LVN_ITEMCHANGED. Recompute CUE eligibility from the rebuilt native grid.
    publish_marked_precision_cue_gate(state);
    InvalidateRect(state.metadata_track_list, nullptr, FALSE);
}

void update_live_provider_controls(PreviewState& state) {
    if(!state.dialog) return;
    const bool candidate=state.show_candidate;
    const bool discogs=candidate && state.discogs_provider_selected;
    ShowWindow(GetDlgItem(state.dialog,IDC_METADATA_ONLINE_PROVIDER),
        candidate?SW_SHOW:SW_HIDE);
    ShowWindow(GetDlgItem(state.dialog,IDC_METADATA_DISCOGS_TOKEN_LABEL),
        discogs?SW_SHOW:SW_HIDE);
    ShowWindow(GetDlgItem(state.dialog,IDC_METADATA_DISCOGS_TOKEN),
        discogs?SW_SHOW:SW_HIDE);
    const bool next_master=discogs && state.discogs_live_view &&
        state.candidate_source_index==state.selected_track_index &&
        state.discogs_master_id &&
        state.discogs_master_page<state.discogs_master_pages &&
        state.discogs_master_page<
            djmeta::online::discogs::max_master_version_page;
    const bool pending=state.discogs_request || state.musicbrainz_request ||
                       state.beatport_public_request;
    const bool published_search=discogs && state.discogs_live_view &&
        !state.discogs_result_first_path.empty() &&
        state.search_plan_identity==state.discogs_result_identity &&
        !state.discogs_results.empty();
    const HWND search=GetDlgItem(state.dialog,IDC_METADATA_MB_SEARCH);
    if(!native_apply_online_cancel_button(
          search,pending,state.online_user_cancel_requested))
        SetDlgItemTextW(state.dialog,IDC_METADATA_MB_SEARCH,
            state.beatport_offline_selected ? L"Load Beatport URL" :
            native_discogs_search_caption(state.discogs_provider_selected,
                next_master,published_search,
                state.candidate_source_index==state.selected_track_index,
                state.musicbrainz_release_loaded,pending,
                state.discogs_result_attempt_index,
                state.discogs_result_attempt_total));
    if(state.beatport_offline_selected && !pending) {
        const bool selected=state.selected_track_index<state.entries.size();
        const bool physical=selected &&
            state.entries[state.selected_track_index].input.physical_source_qualified &&
            state.entries[state.selected_track_index].handle->get_subsong_index()==0 &&
            !is_external_cue_locator(
                state.entries[state.selected_track_index].input.source_path);
        EnableWindow(GetDlgItem(state.dialog,IDC_METADATA_MB_SEARCH),
                     state.show_candidate && physical && !pending && !state.stale);
    }
    SetDlgItemTextW(state.dialog,IDC_METADATA_IMPORT_CANDIDATE,
        L"Import clipboard");
    const bool next_result=discogs && state.discogs_live_view &&
        !state.musicbrainz_release_loaded && !state.discogs_master_id &&
        state.candidate_source_index==state.selected_track_index &&
        !state.stale && !state.discogs_request && !state.musicbrainz_request &&
        !state.discogs_result_first_path.empty() &&
        !state.discogs_result_identity.empty() &&
        state.search_plan_identity==state.discogs_result_identity &&
        state.search_attempt_index==state.discogs_result_attempt_index &&
        state.discogs_result_page>0 &&
        state.discogs_result_page<state.discogs_result_pages &&
        state.discogs_result_page<djmeta::online::discogs::max_search_result_page;
    const bool next_musicbrainz=state.show_candidate &&
        !discogs && !state.beatport_offline_selected &&
        state.musicbrainz_live_view && !state.discogs_live_view &&
        !state.musicbrainz_release_loaded &&
        state.candidate_source_index==state.selected_track_index &&
        !state.stale && !state.refreshing && !pending &&
        state.musicbrainz_more_pages &&
        state.musicbrainz_result_page>0 &&
        state.musicbrainz_result_page<
            djmeta::online::musicbrainz::max_search_page &&
        state.musicbrainz_results.size()<=
            djmeta::online::musicbrainz::max_search_candidates*7 &&
        !state.musicbrainz_page_one_path.empty() &&
        state.search_plan_identity==state.musicbrainz_page_identity &&
        state.search_attempt_index==state.musicbrainz_published_attempt_index;
    const bool crates_search=state.show_candidate &&
        state.beatport_offline_selected && !state.stale &&
        !state.refreshing && !pending &&
        state.selected_track_index<state.entries.size() &&
        state.entries[state.selected_track_index].input.physical_source_qualified &&
        state.entries[state.selected_track_index].handle->get_subsong_index()==0 &&
        !is_external_cue_locator(
            state.entries[state.selected_track_index].input.source_path);
    SetDlgItemTextW(state.dialog,IDC_METADATA_DISCOGS_NEXT_PAGE,
        state.beatport_offline_selected ? L"Find in Crates" : L"Next results page");
    ShowWindow(GetDlgItem(state.dialog,IDC_METADATA_DISCOGS_NEXT_PAGE),
               next_result || next_musicbrainz || crates_search?SW_SHOW:SW_HIDE);
    EnableWindow(GetDlgItem(state.dialog,IDC_METADATA_DISCOGS_NEXT_PAGE),
                 next_result || next_musicbrainz || crates_search?TRUE:FALSE);
}

// Native History and the clipboard receipt share one vocabulary.
const wchar_t* preview_history_action(PreviewHistoryKind kind) noexcept {
    return preview_history_receipt_action(kind);
}
const wchar_t* preview_history_scope(const PreviewHistoryEvent& event) noexcept {
    return preview_history_receipt_scope(event);
}
void refresh_preview_history_list(PreviewState& state) {
    if(!state.history_list) return;
    // Preserve the immutable event identity, not its filtered row position.
    // A bounded history may evict its oldest event while the tab is visible.
    const auto selected_sequence=native_history_selected_sequence(
        state.history_list,state.history_visible_sequences);
    if(!ListView_DeleteAllItems(state.history_list)) {
        state.history_view_order.clear();
        state.history_visible_sequences.clear();
        throw std::runtime_error("Cannot reset native History rows.");
    }
    const auto& events=state.preview_history.events();
    state.history_view_order=state.history_source_query.valid
        ? preview_history_visible_indices(state.preview_history,
              state.history_filter,state.history_source_query.source)
        : std::vector<std::size_t>{};
    state.history_visible_sequences.clear();
    state.history_visible_sequences.reserve(state.history_view_order.size());
    try {
    for(std::size_t i=0;i<state.history_view_order.size();++i) {
        const auto& event=events[state.history_view_order[i]];
        state.history_visible_sequences.push_back(event.sequence);
        std::wstring sequence=std::to_wstring(event.sequence);
        LVITEMW row{};
        row.mask=LVIF_TEXT|LVIF_PARAM;
        row.iItem=static_cast<int>(i);
        row.pszText=sequence.data();
        row.lParam=static_cast<LPARAM>(event.sequence);
        const int index=static_cast<int>(SendMessageW(state.history_list,LVM_INSERTITEMW,0,
            reinterpret_cast<LPARAM>(&row)));
        if(index<0) throw std::runtime_error("Cannot display preview history.");
        std::wstring sources=std::to_wstring(event.sources);
        std::wstring items=std::to_wstring(event.items);
        if(!native_set_history_text_cell(state.history_list,index,1,
                preview_history_action(event.kind)) ||
           !native_set_history_text_cell(state.history_list,index,2,
                preview_history_scope(event)) ||
           !native_set_history_text_cell(state.history_list,index,3,sources) ||
           !native_set_history_text_cell(state.history_list,index,4,items))
            throw std::runtime_error("Cannot display verified History action cells.");
        if(!native_set_history_source_cell(
               state.history_list,index,event,state.entries.size()))
            throw std::runtime_error("Cannot display History physical source: row="+
                std::to_string(index)+" count="+
                std::to_string(ListView_GetItemCount(state.history_list))+
                " columns="+std::to_string(Header_GetItemCount(
                    ListView_GetHeader(state.history_list)))+
                " ownerdata="+std::to_string((GetWindowLongPtrW(
                    state.history_list,GWL_STYLE)&LVS_OWNERDATA)!=0)+
                " unicode="+std::to_string(IsWindowUnicode(state.history_list)!=FALSE));
    }
    if(!native_history_rows_match(state.history_list,
                                  state.history_visible_sequences))
        throw std::runtime_error("Native History row identity mismatch.");
    } catch (...) {
        ListView_DeleteAllItems(state.history_list);
        state.history_view_order.clear();
        state.history_visible_sequences.clear();
        throw;
    }
    if(selected_sequence &&
       std::find(state.history_visible_sequences.begin(),
                 state.history_visible_sequences.end(),*selected_sequence)!=
                 state.history_visible_sequences.end() &&
       !native_history_restore_sequence(state.history_list,
             state.history_visible_sequences,*selected_sequence))
        ListView_SetItemState(state.history_list,-1,0,
                              LVIS_SELECTED|LVIS_FOCUSED);
    // History hint always follows exact filtered row identities; source
    // filters never attribute multi-track actions to an individual track.
    if(state.dialog && state.tabs && TabCtrl_GetCurSel(state.tabs)==3) {
        const auto summary=state.history_source_query.valid
            ? preview_history_impact_summary(state.preview_history,
                                             state.history_view_order)
            : std::nullopt;
        const std::wstring hint=!state.history_source_query.valid
            ? L"Invalid physical source #: clear or enter a captured source number."
            : state.stale || state.refreshing
            ? L"History source snapshot is stale; refresh before inspection or copy."
            : !summary
            ? L"History row identities invalid; refresh the source snapshot."
            : preview_history_impact_caption(*summary);
        SetDlgItemTextW(state.dialog,IDC_BATCH_HINT,hint.c_str());
    }
}
std::size_t record_preview_history(PreviewState& state,PreviewHistoryKind kind,
                            std::size_t sources,std::size_t items,unsigned scope,
                            std::size_t source_index=static_cast<std::size_t>(-1)) {
    if(!state.preview_history.append(kind,sources,items,scope,source_index)) return 0;
    hide_plan_review(state);
    const auto sequence=state.preview_history.events().back().sequence;
    if(state.tabs && TabCtrl_GetCurSel(state.tabs)==3) refresh_preview_history_list(state);
    return sequence;
}

// Bind the child preview to the captured Studio scope, not the current
// display row or provider text. The observer never grants a write approval.
StudioCuePreviewNotice make_precision_history_recorder(HWND dialog,
    std::vector<std::size_t> sources,StudioCueReviewCheck check_review) {
    const auto* owner=reinterpret_cast<PreviewState*>(GetWindowLongPtrW(dialog,GWLP_USERDATA));
    const auto generation=g_workspace_generation;
    return [dialog,owner,generation,sources=std::move(sources),check_review=std::move(check_review)]
           (std::size_t discs,std::size_t tracks) -> std::size_t {
        if(!IsWindow(dialog) || g_workspace!=dialog || g_workspace_generation!=generation) return 0;
        auto* live=reinterpret_cast<PreviewState*>(GetWindowLongPtrW(dialog,GWLP_USERDATA));
        if(!live || live!=owner || live->stale || live->refreshing ||
           sources.empty() || sources.size()>8 || discs!=sources.size() ||
           tracks<discs || tracks>1000000 || !check_review) return 0;
        for(std::size_t i=0;i<sources.size();++i)
            if(sources[i]>=live->entries.size() ||
               std::find(sources.begin(),sources.begin()+i,sources[i])!=sources.begin()+i)
                return 0;
        try { if(!check_review().empty()) return 0; }
        catch (...) { return 0; }
        // The parent check can pump Studio callbacks or retire the owner.
        // Recheck captured identity before dereferencing the earlier pointer.
        if(!IsWindow(dialog) || g_workspace!=dialog || g_workspace_generation!=generation ||
           GetWindowLongPtrW(dialog,GWLP_USERDATA)!=reinterpret_cast<LONG_PTR>(owner)) return 0;
        if(live->stale || live->refreshing) return 0;
        return record_preview_history(*live,PreviewHistoryKind::PrecisionCuePreview,
            discs,tracks,0,sources.size()==1?sources.front():static_cast<std::size_t>(-1));
    };
}

// Precision is an actual child page of the one Studio workspace. Keep the
// outgoing native controls' visibility so tab navigation never resets review.
void hide_precision_page(PreviewState& state) {
    if (!state.precision_page_visible) return;
    if (const HWND pane=studio_precision_cue_view(state.dialog))
        ShowWindow(pane,SW_HIDE);
    state.precision_page_visible=false;
    for (const HWND control:state.precision_hidden_controls)
        if (IsWindow(control)) ShowWindow(control,SW_SHOW);
    state.precision_hidden_controls.clear();
}

void layout_precision_page(PreviewState& state) {
    const HWND pane=studio_precision_cue_view(state.dialog);
    if (!pane || !state.precision_page_visible) return;
    RECT client{},tabs{};
    GetClientRect(state.dialog,&client);
    GetWindowRect(state.tabs,&tabs);
    MapWindowPoints(HWND_DESKTOP,state.dialog,reinterpret_cast<POINT*>(&tabs),2);
    const int gap=MulDiv(6,(std::max)(96,state.active_dpi),96);
    const int top=tabs.bottom+gap;
    SetWindowPos(pane,HWND_TOP,gap,top,
        (std::max)(1L,client.right-2*gap),
        (std::max)(1L,client.bottom-top-gap),SWP_NOACTIVATE);
}

bool show_precision_page(PreviewState& state) {
    const HWND pane=studio_precision_cue_view(state.dialog);
    if (!pane || state.stale || state.refreshing || state.checking_snapshot) return false;
    hide_plan_review(state);
    if (!state.precision_page_visible) {
        state.precision_hidden_controls.clear();
        for (HWND child=GetWindow(state.dialog,GW_CHILD);child;
             child=GetWindow(child,GW_HWNDNEXT)) {
            if (child==pane || child==state.tabs) continue;
            if (GetWindowLongPtrW(child,GWL_STYLE)&WS_VISIBLE) {
                state.precision_hidden_controls.push_back(child);
                ShowWindow(child,SW_HIDE);
            }
        }
        state.precision_page_visible=true;
    }
    TabCtrl_SetCurSel(state.tabs,4);
    layout_precision_page(state);
    ShowWindow(pane,SW_SHOW);
    SetFocus(GetDlgItem(pane,IDC_PRECISION_APPLE_LINK));
    return true;
}

bool rule_inventory_context_current(const PreviewState& state);

void show_preview_page(HWND dialog, PreviewState& state,
                       bool metadata, bool candidate = false,
                       bool preserve_query = false) {
    if(state.cue_target_job && !(metadata && candidate))
        state.cue_target_job->request_stop();
    hide_plan_review(state);
    hide_precision_page(state);
    if(state.history_list) ShowWindow(state.history_list,SW_HIDE);
    for(int id:{IDC_BATCH_HISTORY_FILTER,IDC_BATCH_HISTORY_FILTER_LABEL,
                IDC_BATCH_HISTORY_SOURCE,IDC_BATCH_HISTORY_SOURCE_LABEL})
        ShowWindow(GetDlgItem(dialog,id),SW_HIDE);
    if (metadata && state.native_grid_candidate_mode!=candidate &&
        state.metadata_track_list && state.metadata_list) {
        // Capture the outgoing grid ONCE at the actual previous display DPI.
        // Review and online search never reuse each other's column widths.
        if (state.native_grid_candidate_mode) {
            capture_review_grid_controls(state.metadata_track_list,
                state.candidate_track_grid,state.active_dpi);
            capture_review_grid_controls(state.metadata_list,
                state.candidate_detail_grid,state.active_dpi);
            state.candidate_online_track_columns_active=false;
            state.musicbrainz_browse_columns_active=false;
            apply_review_grid_controls(state.metadata_track_list,state.track_grid,
                                       state.active_dpi);
            apply_review_grid_controls(state.metadata_list,state.detail_grid,
                                       state.active_dpi);
        } else {
            capture_review_grid_controls(state.metadata_track_list,
                state.track_grid,state.active_dpi);
            capture_review_grid_controls(state.metadata_list,
                state.detail_grid,state.active_dpi);
            apply_review_grid_controls(state.metadata_track_list,
                state.candidate_track_grid,state.active_dpi);
            apply_review_grid_controls(state.metadata_list,
                state.candidate_detail_grid,state.active_dpi);
        }
        state.native_grid_candidate_mode=candidate;
    }
    state.show_metadata = metadata;
    state.show_candidate = candidate;
    SetDlgItemTextW(dialog, IDC_BATCH_GUIDE, candidate
        ? L"1. Find: search one track; mark 1-8 physical MP3s for Preview CUE."
        : metadata
        ? (state.existing_tags_view
            ? L"2. Original tags: inspect or copy; choose Music, Extended or All to review proposals."
            : L"2. Review: choose scope, accept/reject proposals, then Plan file locations.")
        : L"3. File plan: choose profile and action; preview selected, visible or all tracks.");
    if (candidate && !preserve_query) prefill_musicbrainz_query(state);
    ShowWindow(GetDlgItem(dialog,IDC_BATCH_UNDO),
               candidate ? SW_HIDE : SW_SHOW);
    EnableWindow(GetDlgItem(dialog,IDC_BATCH_UNDO),
                 state.last_preview_undo && !state.stale ? TRUE : FALSE);
    update_live_provider_controls(state);
    ShowWindow(GetDlgItem(dialog, IDC_METADATA_IMPORT_CANDIDATE),
        candidate ? SW_SHOW : SW_HIDE);
    ShowWindow(GetDlgItem(dialog, IDC_METADATA_INSPECT_CUE),
        candidate ? SW_SHOW : SW_HIDE);
    ShowWindow(GetDlgItem(dialog, IDC_METADATA_GENERATE_CUE),
        candidate ? SW_SHOW : SW_HIDE);
    ShowWindow(GetDlgItem(dialog, IDC_METADATA_MB_QUERY),
        candidate ? SW_SHOW : SW_HIDE);
    ShowWindow(GetDlgItem(dialog, IDC_METADATA_MB_SEARCH),
        candidate ? SW_SHOW : SW_HIDE);
    update_live_provider_controls(state); // also gates search page navigation
    ShowWindow(GetDlgItem(dialog, IDC_METADATA_MB_LOAD_RELEASE),
        candidate ? SW_SHOW : SW_HIDE);
    update_online_field_preview_controls(state);
    layout_musicbrainz_detail_pane(state);
    update_musicbrainz_browse_headers(state);
    const wchar_t* headers[2] = {
        candidate || state.existing_tags_view ? L"Source" : L"Safety",
        candidate ? L"Status" : state.existing_tags_view
            ? L"Write status" : L"Decision"
    };
    for (int i = 0; i < 2; ++i) {
        LVCOLUMNW col{};
        col.mask = LVCF_TEXT;
        col.pszText = const_cast<LPWSTR>(headers[i]);
        ListView_SetColumn(state.metadata_list, i + 3, &col);
    }
    const wchar_t* track_headers[3] = {
        candidate ? (state.musicbrainz_live_view
                ? (pasted_comparison_group_view(state)?L"Groups":L"Hits") : L"Tags") :
            state.existing_tags_view?L"Tags":L"Music",
        candidate ? (state.musicbrainz_live_view?L"Blocked":L"Diffs") :
            state.existing_tags_view?L"":L"Other",
        candidate ? (state.musicbrainz_live_view?L"":L"Block") :
            state.existing_tags_view?L"":L"Review"
    };
    for (int i = 0; i < 3; ++i) {
        LVCOLUMNW col{};
        col.mask = LVCF_TEXT;
        col.pszText = const_cast<LPWSTR>(track_headers[i]);
        ListView_SetColumn(state.metadata_track_list, i + 1, &col);
    }
    InvalidateRect(state.metadata_track_list, nullptr, FALSE);
    auto sort_view = state.detail_grid;
    if (candidate) {
        sort_view.sort_column = state.candidate_sort_column;
        sort_view.sort_descending = state.candidate_sort_descending;
    }
    show_review_grid_sort_arrow(state.metadata_list, sort_view);
    ShowWindow(state.metadata_list, metadata ? SW_SHOW : SW_HIDE);
    ShowWindow(state.metadata_track_list, metadata ? SW_SHOW : SW_HIDE);
    ShowWindow(state.metadata_filter, metadata && !candidate ? SW_SHOW : SW_HIDE);
    ShowWindow(state.metadata_track_filter, metadata && !candidate ? SW_SHOW : SW_HIDE);
    for(const int id:{IDC_METADATA_NAME_QUERY_LABEL,IDC_METADATA_NAME_QUERY,
                      IDC_METADATA_NAME_CLEAR})
        ShowWindow(GetDlgItem(dialog,id),metadata && !candidate ? SW_SHOW : SW_HIDE);
    ShowWindow(state.metadata_scope, metadata && !candidate && !state.existing_tags_view ? SW_SHOW : SW_HIDE);
    for(const int id:{IDC_METADATA_TAG_QUERY_LABEL,IDC_METADATA_TAG_QUERY,IDC_METADATA_TAG_CLEAR})
        ShowWindow(GetDlgItem(dialog,id),
            metadata && !candidate && state.existing_tags_view ? SW_SHOW : SW_HIDE);
    ShowWindow(GetDlgItem(dialog, IDC_METADATA_VISIBLE_WHITESPACE),
               metadata && !candidate ? SW_SHOW : SW_HIDE);
    for (int id : {IDC_METADATA_ACCEPT, IDC_METADATA_REJECT,
                   IDC_METADATA_RESET, IDC_METADATA_MANUAL_INPUT,
                   IDC_METADATA_USE_VALUE})
        ShowWindow(GetDlgItem(dialog,id),
                   metadata && !candidate && !state.existing_tags_view
                       ? SW_SHOW : SW_HIDE);
    ShowWindow(GetDlgItem(dialog, IDC_METADATA_TRACK_FILTER_LABEL),
        metadata && !candidate ? SW_SHOW : SW_HIDE);
    ShowWindow(GetDlgItem(dialog, IDC_METADATA_FILTER_LABEL),
        metadata && !candidate ? SW_SHOW : SW_HIDE);
    ShowWindow(state.list, metadata ? SW_HIDE : SW_SHOW);
    for(const int id:{IDC_BATCH_LOCATION_FILTER,IDC_BATCH_FILE_ACTION,
                      IDC_BATCH_LOCATION_FILTER_LABEL,IDC_BATCH_LOCATION_NOTE})
        ShowWindow(GetDlgItem(dialog,id),metadata?SW_HIDE:SW_SHOW);
    ShowWindow(GetDlgItem(dialog,IDC_BATCH_BACK_TO_CUE),
        !metadata && state.cue_return.has_value() ? SW_SHOW : SW_HIDE);
    ShowWindow(GetDlgItem(dialog,IDC_BATCH_NEXT_CUE),
        !metadata && !captured_cue_carriers(state).empty()
            ? SW_SHOW : SW_HIDE);
    ShowWindow(GetDlgItem(dialog,IDC_BATCH_AUDIT),
        metadata ? SW_HIDE : SW_SHOW);
    // The existing read-only rule inventory is now discoverable without a
    // context menu. It shares the Audit slot only in normal Review.
    const HWND browse_rules=GetDlgItem(dialog,IDC_RULE_BROWSER_OPEN);
    ShowWindow(browse_rules,metadata && !candidate && !state.existing_tags_view ? SW_SHOW : SW_HIDE);
    EnableWindow(browse_rules,rule_inventory_context_current(state)?TRUE:FALSE);
    ShowWindow(GetDlgItem(dialog,IDC_BATCH_COPY_AUDIT),
        metadata ? SW_HIDE : SW_SHOW);
    ShowWindow(GetDlgItem(dialog,IDC_BATCH_COPY_ISSUES),
        metadata ? SW_HIDE : SW_SHOW);
    ShowWindow(GetDlgItem(dialog,IDC_BATCH_NEXT_ISSUE),
        candidate ? SW_HIDE : SW_SHOW);
    EnableWindow(GetDlgItem(dialog,IDC_BATCH_NEXT_ISSUE),
        state.stale ? FALSE : TRUE);
    for (int id : {IDC_BATCH_ROUTE_LABEL,
                   IDC_BATCH_DEST_LABEL, IDC_BATCH_PATTERN_LABEL,
                   IDC_BATCH_PROFILE_PICKER, IDC_BATCH_PROFILE_SAVE,
                   IDC_BATCH_PROFILE_RENAME, IDC_BATCH_PROFILE_DELETE, IDC_BATCH_PROFILE_COPY,
                   IDC_BATCH_PROFILE_PASTE,
                   IDC_BATCH_DESTINATION, IDC_BATCH_PATTERN,
                   IDC_BATCH_APPLY_SELECTED, IDC_BATCH_APPLY_VISIBLE, IDC_BATCH_APPLY_ALL}) {
        ShowWindow(GetDlgItem(dialog,id), metadata ? SW_HIDE : SW_SHOW);
    }
    if (metadata) {
        update_metadata_table(state);
    } else {
        update_workflow_audit_hint(state);
    }
}

void show_history_page(HWND dialog,PreviewState& state) {
    // Reuse the same modeless workspace and source snapshot; no new writer,
    // window, persistent history database or clipboard access.
    show_preview_page(dialog,state,false,false);
    for(const int id:{IDC_BATCH_LIST,IDC_BATCH_LOCATION_FILTER,
        IDC_BATCH_FILE_ACTION,IDC_BATCH_BACK_TO_CUE,IDC_BATCH_NEXT_CUE,
        IDC_BATCH_LOCATION_FILTER_LABEL,IDC_BATCH_LOCATION_NOTE,
        IDC_BATCH_ROUTE_LABEL,IDC_BATCH_DEST_LABEL,IDC_BATCH_PATTERN_LABEL,
        IDC_BATCH_PROFILE_PICKER,IDC_BATCH_PROFILE_SAVE,
        IDC_BATCH_PROFILE_RENAME,IDC_BATCH_PROFILE_DELETE,IDC_BATCH_PROFILE_COPY,
        IDC_BATCH_PROFILE_PASTE,IDC_BATCH_DESTINATION,IDC_BATCH_PATTERN,
        IDC_BATCH_APPLY_SELECTED, IDC_BATCH_APPLY_VISIBLE, IDC_BATCH_APPLY_ALL,IDC_BATCH_AUDIT,
        IDC_BATCH_COPY_AUDIT,IDC_BATCH_COPY_ISSUES,IDC_BATCH_NEXT_ISSUE})
        ShowWindow(GetDlgItem(dialog,id),SW_HIDE);
    refresh_preview_history_list(state);
    ShowWindow(state.history_list,SW_SHOW);
    for(int id:{IDC_BATCH_HISTORY_FILTER,IDC_BATCH_HISTORY_FILTER_LABEL,
                IDC_BATCH_HISTORY_SOURCE,IDC_BATCH_HISTORY_SOURCE_LABEL})
        ShowWindow(GetDlgItem(dialog,id),SW_SHOW);
    SetDlgItemTextW(dialog,IDC_BATCH_GUIDE,
        L"4. History: filter actions, open current evidence, or copy receipts. Nothing is replayed.");
    // The refresh above already displays the exact filtered impact summary
    // in the native hint. This history is session-only and bounded.
}

// Fail closed on stale source/rules/route evidence even when invoked from
// unmanaged WM_NOTIFY: no C++ exception may escape a native window proc.
void mark_stale_workspace(PreviewState& state);

// A deliberate double-click/Enter, Next issue/CUE, history jump, album
// drilldown or provider switch may leave a source-bound online preview.
// Offer ONE default-No choice rather than silently losing explicit Include
// and date mappings or trapping the user in the current source forever.
// Ordinary single-click selection still uses LVN_ITEMCHANGING veto.
bool confirm_online_preview_navigation(HWND dialog,PreviewState& state,
    std::size_t next_source,bool changing_provider=false,
    const std::function<bool()>& target_current={}) {
    if(!native_online_preview_requires_explicit_discard(
           state.selected_track_index,next_source,
           state.online_included_fields.size(),changing_provider))
        return true;
    if(state.stale || state.refreshing || !state.online_field_snapshot ||
       state.online_edition_source!=state.selected_track_index ||
       state.selected_track_index>=state.entries.size() ||
       (!changing_provider && next_source>=state.entries.size())) {
        SetDlgItemTextW(dialog,IDC_BATCH_HINT,
            L"Online source switch refused: stale or invalid source identity.");
        return false;
    }
    try {
        verify_snapshot(state.entries[state.selected_track_index]);
        verify_rules_snapshot(state.captured_rules);
    } catch (...) {
        mark_stale_workspace(state);
        return false;
    }
    const auto generation=state.workspace_generation;
    const auto source=state.selected_track_index;
    const auto source_count=state.entries.size();
    const auto source_handle=state.entries[source].handle;
    const auto source_fingerprint=state.entries[source].input_fingerprint;
    const auto target_handle=changing_provider ? metadb_handle_ptr{} : state.entries[next_source].handle;
    const auto provider_target=SendDlgItemMessageW(dialog,IDC_METADATA_ONLINE_PROVIDER,CB_GETCURSEL,0,0);
    const auto context=state.online_context_version.current();
    const auto included=state.online_included_fields;
    const auto dates=state.online_date_targets;
    const auto capture=*state.online_field_snapshot;
    const auto frame_current=[&] {
        return IsWindow(dialog) && g_workspace==dialog && g_workspace_generation==generation &&
            GetWindowLongPtrW(dialog,GWLP_USERDATA)==reinterpret_cast<LONG_PTR>(&state);
    };
    const auto navigation_current=[&] {
        return frame_current() && !state.stale && !state.refreshing &&
            state.entries.size()==source_count && state.selected_track_index==source &&
            state.entries[source].handle==source_handle && state.entries[source].input_fingerprint==source_fingerprint &&
            state.online_edition_source==source && state.online_context_version.current()==context &&
            state.online_included_fields==included && state.online_date_targets==dates && state.online_field_snapshot &&
            djmeta::online::same_online_field_review_snapshot(capture,*state.online_field_snapshot) &&
            (changing_provider ? SendDlgItemMessageW(dialog,IDC_METADATA_ONLINE_PROVIDER,CB_GETCURSEL,0,0)==provider_target
                               : state.entries[next_source].handle==target_handle);
    };
    const std::wstring prompt=L"The current physical source has "+
        std::to_wstring(state.online_included_fields.size())+
        L" explicitly included online field(s).\n\n"
        L"Switching to "+std::wstring(changing_provider
            ? L"another provider" : L"another track")+
        L" will discard ONLY these in-memory Include/date choices and "
        L"their raw naming overlay. Original tags, CUE data, local review "
        L"decisions and saved profiles remain unchanged.\n\n"
        L"Dependent preview Undo and old raw-target checks will also be retired.\n\n"
        L"Discard this preview and continue? (Default: No)";
    const int answer=MessageBoxW(dialog,prompt.c_str(),L"Switch online preview source?",
                   MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2);
    if(!frame_current()) return false;
    if(answer!=IDYES) {
        SetDlgItemTextW(dialog,IDC_BATCH_HINT,
            L"Online field choices preserved; source/provider unchanged. "
            L"Double-click/Enter again to switch, or Reset online preview.");
        return false;
    }
    if(!navigation_current()) {
        SetDlgItemTextW(dialog,IDC_BATCH_HINT,
            L"Online choices or navigation target changed during confirmation; nothing discarded. Review and retry.");
        return false;
    }
    try {
        verify_snapshot(state.entries[source]);
        verify_rules_snapshot(state.captured_rules);
    } catch(...) {if(frame_current()) mark_stale_workspace(state); return false;}
    if(!navigation_current()) return false;
    // Route previews may have baked the accepted joint postimage into this
    // row. Rebuild from CURRENT local review before removing its evidence.
    auto local=state.entries[source];
    try {
        TitleformatBatchEvaluator formatter;
        const auto info=local.handle->get_info_ref();
        local.input.raw_relative_path=formatter.evaluate(local.handle->get_location(),
            info->info(),local.staged,local.route_expression);
        reset_raw_target_observation(local);
        local.input.filesystem_target_checked=false; local.input.cue_dependencies_checked=false;
    } catch(...) {
        if(frame_current()) SetDlgItemTextW(dialog,IDC_BATCH_HINT,L"Local route could not be rebuilt; online choices preserved. Review the file plan.");
        return false;
    }
    if(!navigation_current()) {
        if(frame_current()) SetDlgItemTextW(dialog,IDC_BATCH_HINT,L"Online choices changed while rebuilding the local route; nothing discarded.");
        return false;
    }
    // Guided navigation can have a narrower target than the source handle:
    // e.g. a pending proposal or queue issue that ceased to exist during
    // consent. Validate it BEFORE discarding any explicit online evidence.
    if(target_current && !target_current()) {
        if(frame_current()) SetDlgItemTextW(dialog,IDC_BATCH_HINT,
            L"Navigation target changed; online choices preserved. Review and retry.");
        return false;
    }
    if(!navigation_current()) return false;
    state.entries[source]=std::move(local);
    if(state.last_preview_undo && state.last_preview_undo->previous_entries.contains(source))
        state.last_preview_undo.reset();
    EnableWindow(GetDlgItem(dialog,IDC_BATCH_UNDO),state.last_preview_undo ? TRUE : FALSE);
    invalidate_online_request(state);
    state.online_included_fields.clear();
    state.online_date_targets.clear();
    state.online_field_preview.reset();
    state.online_physical_edition.reset();
    state.online_field_snapshot.reset();
    state.online_raw_target_observation.reset();
    state.online_edition_source=(std::numeric_limits<std::size_t>::max)();
    state.online_raw_route_valid=false;
    state.online_raw_route_before.clear();
    state.online_raw_route_after.clear();
    // Rebuild the complete source-order collision and CUE queue from the
    // local staged metadata, never from a now-discarded provider overlay.
    try {
        update_table(state);
    } catch (...) {
        mark_stale_workspace(state);
        return false;
    }
    return true;
}

// Forward declaration is required before History navigation invokes the
// native source revalidation gate; keep the implementation unchanged.
void revalidate_workspace(PreviewState& state,bool full_source_check);

// Inspect one historical source without replaying an action, starting a
// network request, or treating the session history as write authorization.
void navigate_preview_history(HWND dialog,PreviewState& state,int visible_row) {
    if(state.stale) throw std::invalid_argument("History source snapshot stale; refresh.");
    if(visible_row<0 ||
       static_cast<std::size_t>(visible_row)>=state.history_view_order.size()) return;
    if(!state.history_source_query.valid || !state.history_list ||
       ListView_GetSelectedCount(state.history_list)!=1 ||
       ListView_GetNextItem(state.history_list,-1,LVNI_SELECTED)!=visible_row ||
       !native_history_rows_match(state.history_list,state.history_visible_sequences) ||
       state.history_visible_sequences.size()!=state.history_view_order.size() ||
       state.history_view_order!=preview_history_visible_indices(
           state.preview_history,state.history_filter,
           state.history_source_query.source))
        throw std::invalid_argument("History filter changed; refresh.");
    LVITEMW native_row{};
    native_row.mask=LVIF_PARAM;
    native_row.iItem=visible_row;
    if(!state.history_list ||
       !(::SendMessageW(state.history_list, LVM_GETITEMW, 0, reinterpret_cast<LPARAM>(&native_row)) != 0) ||
       !preview_history_row_identity_matches(
           state.preview_history,state.history_view_order,
           static_cast<std::size_t>(visible_row),
           static_cast<std::size_t>(native_row.lParam)))
        throw std::invalid_argument("History event identity changed; refresh.");
    const auto index=state.history_view_order[static_cast<std::size_t>(visible_row)];
    const auto& event=state.preview_history.events()[index];
    const auto event_sequence=event.sequence;
    if(event.kind==PreviewHistoryKind::PrecisionCuePreview) {
        revalidate_workspace(state,true);
        if(state.retired) return;
        if(state.stale || state.refreshing ||
           !native_history_rows_match(state.history_list,state.history_visible_sequences) ||
           ListView_GetSelectedCount(state.history_list)!=1 ||
           ListView_GetNextItem(state.history_list,-1,LVNI_SELECTED)!=visible_row ||
           !preview_history_row_identity_matches(state.preview_history,state.history_view_order,
                static_cast<std::size_t>(visible_row),event_sequence))
            throw std::invalid_argument("CUE History source or event changed; refresh.");
        const HWND pane=studio_precision_cue_history_view(dialog,event_sequence);
        if(!pane || !show_precision_page(state)) {
            SetDlgItemTextW(dialog,IDC_BATCH_HINT,
                L"CUE report is no longer current or open. History never restores an edition, mapping or approval; preview again in Precision CUE.");
            return;
        }
        SetFocus(GetDlgItem(pane,IDC_PRECISION_PREVIEW_TEXT));
        return;
    }
    const auto source=preview_history_single_source(event,state.entries.size());
    if(!source) {
        SetDlgItemTextW(dialog,IDC_BATCH_HINT,
            L"Multiple sources: inspect the current Review/File locations queue instead.");
        return;
    }
    if(!confirm_online_preview_navigation(dialog,state,*source)) return;
    // Unlike an online single-source search, a History jump can change the
    // physical Review/File locations queue. Recheck the complete captured
    // source batch and exact event identity AFTER any confirmation.
    revalidate_workspace(state,true);
    if(state.retired) return;
    if(state.stale || state.refreshing || state.checking_snapshot ||
       !state.history_source_query.valid ||
       !native_history_rows_match(state.history_list,state.history_visible_sequences) ||
       state.history_view_order!=preview_history_visible_indices(
           state.preview_history,state.history_filter,
           state.history_source_query.source) ||
       ListView_GetSelectedCount(state.history_list)!=1 ||
       ListView_GetNextItem(state.history_list,-1,LVNI_SELECTED)!=visible_row ||
       !preview_history_row_identity_matches(
           state.preview_history,state.history_view_order,
           static_cast<std::size_t>(visible_row),event_sequence))
        throw std::invalid_argument("History source or selected event changed; refresh.");
    verify_snapshot(state.entries[*source]);
    verify_rules_snapshot(state.captured_rules);
    if(*source!=state.selected_track_index) invalidate_online_request(state);
    const bool route=event.kind==PreviewHistoryKind::Route ||
                     event.kind==PreviewHistoryKind::UndoRoute;
    if(route) {
        state.location_queue=djmeta::BatchLocationQueue::All;
        state.selected_track_index=*source;
        SendDlgItemMessageW(dialog,IDC_BATCH_LOCATION_FILTER,CB_SETCURSEL,0,0);
        update_table(state);
        TabCtrl_SetCurSel(state.tabs,2);
        show_preview_page(dialog,state,false,false);
        // The file queue is owner-data and may be sorted/rebuilt between
        // the History click and this navigation. A visible row number alone
        // is never a physical source identity. Reject missing, duplicate or
        // stale mappings before touching the current ListView selection.
        const auto focused=native_focus_verified_physical_source(
            state.list,state.view_order,*source,state.entries.size());
        if(!focused)
            throw std::invalid_argument(
                "History source not uniquely in current file queue.");
        SetFocus(state.list);
    } else {
        clear_track_name_query(state);
        state.track_discovery=djmeta::TrackDiscovery::All;
        SendDlgItemMessageW(dialog,IDC_METADATA_TRACK_FILTER,CB_SETCURSEL,0,0);
        // Preserve the previous selection until the verified native focus
        // transaction can replace it; no premature clear on failed mapping.
        state.selected_track_index=*source;
        state.focused_track_index=static_cast<std::size_t>(-1);
        update_master_table(state);
        TabCtrl_SetCurSel(state.tabs,1);
        show_preview_page(dialog,state,true,false);
        // Rebind the exact physical source to the CURRENT owner-data row.
        // Suppress programmatic LVN_ITEMCHANGED as a user selection gesture;
        // this is a read-only jump, not an online request or review action.
        state.updating_track_selection=true;
        const auto focused=native_focus_verified_physical_source(
            state.metadata_track_list,state.track_view_order,
            *source,state.entries.size());
        state.updating_track_selection=false;
        if(!focused)
            throw std::invalid_argument("History source not uniquely in review queue.");
        SetFocus(state.metadata_track_list);
    }
    SetDlgItemTextW(dialog,IDC_BATCH_HINT,
        L"History jump: current preview only. No action replayed or FileOps/CUE approval.");
}

// Modal discard consent and SDK validation must not retain references
// into the live source vector. Compare only the immutable source identity;
// local staging may legitimately change when an online overlay is discarded.
bool cue_navigation_source_current(const PreviewState& state,
                                   std::size_t source,const PreviewEntry& captured) {
    if(source>=state.entries.size()) return false;
    const auto& current=state.entries[source];
    return current.handle==captured.handle &&
        current.input.source_path==captured.input.source_path &&
        current.input_fingerprint==captured.input_fingerprint &&
        current.observed_physical_key==captured.observed_physical_key &&
        current.observed_source_guard==captured.observed_source_guard &&
        current.input.physical_source_qualified==captured.input.physical_source_qualified;
}

// Read the current full queue using its existing priority policy.
djmeta::WorkflowNextIssue current_workflow_issue(const PreviewState& state) {
    const auto audit=djmeta::audit_workflow_preview(
        state.table,state.analyses,state.review_decisions);
    return djmeta::next_workflow_issue(
        audit,state.table,state.analyses,state.review_decisions,state.next_issue_cursor);
}

bool same_workflow_issue(const djmeta::WorkflowNextIssue& a,
                         const djmeta::WorkflowNextIssue& b) {
    return a.kind==b.kind && a.source_index==b.source_index &&
           a.proposal_index==b.proposal_index && a.issue_code==b.issue_code;
}

// Navigate the entire captured read-only batch; no implicit search or write.
void navigate_next_workflow_issue(HWND dialog,PreviewState& state) {
    if(state.stale || state.refreshing || state.checking_snapshot) return;
    const auto next=current_workflow_issue(state);
    using Kind=djmeta::WorkflowNextIssueKind;
    if(next.kind==Kind::None || next.kind==Kind::FinalFileOpsUnqualified) {
        SetDlgItemTextW(dialog,IDC_BATCH_HINT,
            next.kind==Kind::FinalFileOpsUnqualified
            ? L"Local review/raw route queue resolved. Final foobar File "
              L"Operations destination, collision and CUE checks remain "
              L"UNQUALIFIED. No write or final approval."
            : L"No pending local proposals or raw route findings. "
              L"Final FileOps/CUE approval is not implied.");
        return;
    }
    if(next.source_index>=state.entries.size() || next.source_index>=state.analyses.size())
        throw std::runtime_error("Next issue source identity stale.");
    const bool route_issue=next.kind==Kind::RawRouteConflict || next.kind==Kind::RawRouteBlocker;
    const auto generation=state.workspace_generation;
    const auto cursor=state.next_issue_cursor;
    const auto target=state.entries[next.source_index];
    const auto proposals=state.analyses[next.source_index].proposals;
    const int page=TabCtrl_GetCurSel(state.tabs);
    const bool needs_consent=native_online_preview_requires_explicit_discard(
        state.selected_track_index,next.source_index,state.online_included_fields.size(),false);
    const auto target_current=[&] {
        if(!IsWindow(dialog) || g_workspace!=dialog || g_workspace_generation!=generation ||
           GetWindowLongPtrW(dialog,GWLP_USERDATA)!=reinterpret_cast<LONG_PTR>(&state))
            return false;
        return !state.stale && !state.refreshing && !state.checking_snapshot &&
            TabCtrl_GetCurSel(state.tabs)==page && state.next_issue_cursor==cursor &&
            cue_navigation_source_current(state,next.source_index,target) &&
            next.source_index<state.analyses.size() &&
            (route_issue || state.analyses[next.source_index].proposals==proposals) &&
            same_workflow_issue(current_workflow_issue(state),next);
    };
    if(!confirm_online_preview_navigation(dialog,state,next.source_index,false,target_current)) return;
    // The normal command gate already validated the full batch. A modal
    // confirmation can pump messages; only that path needs another full
    // host read and queue computation after the accepted overlay retirement.
    if(needs_consent) {
        if(!target_current()) {
            SetDlgItemTextW(dialog,IDC_BATCH_HINT,
                L"Next issue changed after online preview retirement; retry. No issue was skipped.");
            return;
        }
        revalidate_workspace(state,true);
        if(state.retired) return;
        if(!target_current()) return;
    } else if(!cue_navigation_source_current(state,next.source_index,target)) {
        return;
    }
    if(next.source_index!=state.selected_track_index && !needs_consent)
        invalidate_online_request(state);
    if(route_issue) {
        state.selected_track_index=next.source_index;
        // Guided navigation reveals hidden source IDs without weakening audit.
        state.location_queue=djmeta::BatchLocationQueue::All;
        SendDlgItemMessageW(dialog,IDC_BATCH_LOCATION_FILTER,CB_SETCURSEL,0,0);
        update_table(state);
        TabCtrl_SetCurSel(state.tabs,2);
        show_preview_page(dialog,state,false,false);
        const auto focused=native_focus_verified_physical_source(
            state.list,state.view_order,next.source_index,state.entries.size());
        if(!focused)
            throw std::runtime_error("Raw route source not uniquely focusable.");
        state.next_issue_cursor=(next.source_index+1)%state.entries.size();
        SetFocus(state.list);
        const std::wstring hint=L"Raw route issue on source #"+
            std::to_wstring(next.source_index+1)+L": "+
            from_utf8(issue_status_text(next.issue_code))+
            L". Review route; final FileOps destination and CUE links "
            L"remain unqualified. No writes.";
        SetDlgItemTextW(dialog,IDC_BATCH_HINT,hint.c_str());
        return;
    }
    clear_track_name_query(state);
    state.track_discovery=djmeta::TrackDiscovery::All;
    state.metadata_focus=djmeta::MetadataFocus::All;
    state.existing_tags_view=false;
    state.review_group_expanded={true,true,true};
    SendDlgItemMessageW(dialog,IDC_METADATA_TRACK_FILTER,CB_SETCURSEL,0,0);
    SendDlgItemMessageW(dialog,IDC_METADATA_FILTER,CB_SETCURSEL,2,0);
    // Review guidance focuses a proposal, not a bulk action. Keep the
    // protected current-source mark if its online Includes remain active.
    if(state.online_included_fields.empty()) {
        state.updating_track_selection=true;
        ListView_SetItemState(state.metadata_track_list,-1,0,LVIS_SELECTED);
        state.updating_track_selection=false;
    }
    state.selected_track_index=next.source_index;
    state.focused_track_index=(std::numeric_limits<std::size_t>::max)();
    update_master_table(state);
    TabCtrl_SetCurSel(state.tabs,1);
    show_preview_page(dialog,state,true,false);
    const auto master_row=native_verified_physical_source_row(
        state.metadata_track_list,state.track_view_order,next.source_index,state.entries.size());
    if(!master_row)
        throw std::runtime_error("Review source not uniquely visible.");
    ListView_EnsureVisible(state.metadata_track_list,*master_row,FALSE);
    std::optional<int> proposal_row;
    if(state.focused_track_index!=next.source_index ||
       state.metadata_view_group.size()!=state.metadata_view_order.size() ||
       state.metadata_view_order.size()!=static_cast<std::size_t>(ListView_GetItemCount(state.metadata_list)))
        throw std::runtime_error("Review proposal projection changed.");
    for(std::size_t row=0;row<state.metadata_view_order.size();++row) {
        if(state.metadata_view_group[row]>=0) continue;
        const auto index=state.metadata_view_order[row];
        if(index>=state.focused_metadata_rows.size())
            throw std::runtime_error("Review proposal row is stale.");
        if(state.focused_metadata_rows[index].proposal_index!=next.proposal_index) continue;
        if(proposal_row) throw std::runtime_error("Review proposal is ambiguous.");
        proposal_row=static_cast<int>(row);
    }
    if(!proposal_row) throw std::runtime_error(
        "Pending proposal no longer visible. Refresh snapshot.");
    ListView_SetItemState(state.metadata_list,-1,0,LVIS_SELECTED|LVIS_FOCUSED);
    ListView_SetItemState(state.metadata_list,*proposal_row,
        LVIS_SELECTED|LVIS_FOCUSED,LVIS_SELECTED|LVIS_FOCUSED);
    if(ListView_GetSelectedCount(state.metadata_list)!=1 ||
       ListView_GetNextItem(state.metadata_list,-1,LVNI_SELECTED)!=*proposal_row ||
       ListView_GetNextItem(state.metadata_list,-1,LVNI_FOCUSED)!=*proposal_row ||
       state.focused_track_index!=next.source_index)
        throw std::runtime_error("Pending proposal could not be focused.");
    ListView_EnsureVisible(state.metadata_list,*proposal_row,FALSE);
    // Guided single-proposal navigation must not inherit a bulk action.
    SendDlgItemMessageW(dialog,IDC_METADATA_REVIEW_SCOPE,CB_SETCURSEL,0,0);
    state.next_issue_cursor=(next.source_index+1)%state.entries.size();
    SetFocus(state.metadata_list);
    const wchar_t* level=next.kind==Kind::PendingReview?L"REVIEW":
        next.kind==Kind::PendingConfident?L"CONFIDENT":L"SAFE";
    const std::wstring hint=L"Next pending "+std::wstring(level)+
        L" proposal: source #"+std::to_wstring(next.source_index+1)+
        L". Scope: selected changes. Inspect original/proposed values, then "
        L"Accept, Reject or Manual. No writes.";
    SetDlgItemTextW(dialog,IDC_BATCH_HINT,hint.c_str());
}

void add_column(HWND list, int index, const wchar_t* name, int width) {
    LVCOLUMNW column = {};
    column.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_SUBITEM;
    column.pszText = const_cast<LPWSTR>(name);
    column.cx = width;
    column.iSubItem = index;
    if (ListView_InsertColumn(list, index, &column) < 0)
        throw std::runtime_error("Unable to add a preview table column.");
}


// All column IDs are logical IDs; the user may rearrange their visual order.
constexpr const wchar_t* kBatchColumnNames[djmeta::kBatchPreviewColumnCount] = {
    L"Source file", L"Profile", L"Proposed raw target", L"Status"
};
constexpr unsigned kColumnMenuBase = 41000u;
constexpr unsigned kColumnMenuReset = 41020u;

constexpr std::array<const wchar_t*, 4> kTrackGridColumnNames{
    L"Track", L"Music", L"Other", L"Review"
};
constexpr std::array<const wchar_t*, 5> kDetailGridColumnNames{
    L"Field", L"Original", L"Proposed", L"Safety", L"Decision"
};
constexpr std::array<const wchar_t*, 4> kCandidateTrackGridColumnNames{
    L"Track", L"Hits / Tags", L"Blocked / Diffs", L"Block"
};
constexpr std::array<const wchar_t*, 5> kCandidateDetailGridColumnNames{
    L"Field", L"Original / Artist", L"Candidate / Date", L"Source", L"Status"
};
constexpr unsigned kTrackColumnMenuBase = 41100u;
constexpr unsigned kDetailColumnMenuBase = 41200u;

int current_dpi(HWND window) {
    return native_window_dpi(window);
}
int to_pixels(HWND window, int logical) {
    return MulDiv(logical, current_dpi(window), 96);
}
int to_logical(HWND window, int pixels) {
    return MulDiv(pixels, 96, current_dpi(window));
}

void show_sort_arrow(PreviewState& state) {
    if (!state.list) return;
    const HWND header = ListView_GetHeader(state.list);
    if (!header) return;
    for (int col = 0; col < djmeta::kBatchPreviewColumnCount; ++col) {
        HDITEMW header_item{};
        header_item.mask = HDI_FORMAT;
        if (SendMessageW(header, HDM_GETITEMW, static_cast<WPARAM>(col),
                reinterpret_cast<LPARAM>(&header_item)) == 0) continue;
        header_item.fmt &= ~(HDF_SORTUP | HDF_SORTDOWN);
        if (col == state.layout.sort_column)
            header_item.fmt |= state.layout.sort_descending ? HDF_SORTDOWN : HDF_SORTUP;
        SendMessageW(header, HDM_SETITEMW, static_cast<WPARAM>(col),
            reinterpret_cast<LPARAM>(&header_item));
    }
}

void apply_column_layout(PreviewState& state) {
    if (!state.list) return;
    for (int col = 0; col < djmeta::kBatchPreviewColumnCount; ++col) {
        const unsigned flag = 1u << static_cast<unsigned>(col);
        const int width = (state.layout.visible_mask & flag) != 0
            ? to_pixels(state.list, state.layout.widths[static_cast<std::size_t>(col)])
            : 0;
        ListView_SetColumnWidth(state.list, col, width);
    }
    ListView_SetColumnOrderArray(
        state.list, djmeta::kBatchPreviewColumnCount, state.layout.order.data());
    show_sort_arrow(state);
}

void capture_column_layout(PreviewState& state) {
    if (!state.list) return;
    std::array<int, djmeta::kBatchPreviewColumnCount> current_order{};
    if (ListView_GetColumnOrderArray(
            state.list, djmeta::kBatchPreviewColumnCount,
            current_order.data())) {
        state.layout.order = current_order;
    }
    for (int col = 0; col < djmeta::kBatchPreviewColumnCount; ++col) {
        if ((state.layout.visible_mask & (1u << static_cast<unsigned>(col))) == 0)
            continue; // preserve remembered width of hidden columns
        const int pixels = ListView_GetColumnWidth(state.list, col);
        if (pixels > 0) {
            const int width = to_logical(state.list, pixels);
            state.layout.widths[static_cast<std::size_t>(col)] =
                (std::max)(48, (std::min)(3000, width));
        }
    }
}

void show_column_menu(HWND dialog, PreviewState& state, LPARAM pointer) {
    if (!state.list) return;
    capture_column_layout(state);
    HMENU menu = CreatePopupMenu();
    if (!menu) return;
    for (unsigned col = 0; col < djmeta::kBatchPreviewColumnCount; ++col) {
        const unsigned bit = 1u << col;
        const bool shown = (state.layout.visible_mask & bit) != 0;
        const UINT flags = MF_STRING |
            (shown ? MF_CHECKED : MF_UNCHECKED) |
            (shown && state.layout.visible_mask == bit ? MF_GRAYED : 0u);
        AppendMenuW(menu, flags, kColumnMenuBase + col, kBatchColumnNames[col]);
    }
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, kColumnMenuReset, L"Reset column layout");

    const POINT location=native_column_menu_point(
        ListView_GetHeader(state.list),pointer);
    const UINT selected = TrackPopupMenu(menu,
        TPM_RIGHTBUTTON | TPM_RETURNCMD | TPM_NONOTIFY, location.x, location.y,
        0, dialog, nullptr);
    DestroyMenu(menu);

    if (selected >= kColumnMenuBase &&
        selected < kColumnMenuBase + djmeta::kBatchPreviewColumnCount) {
        const unsigned column = selected - kColumnMenuBase;
        const unsigned bit = 1u << column;
        if ((state.layout.visible_mask & bit) != 0) {
            if (state.layout.visible_mask == bit) return; // one visible minimum
            state.layout.visible_mask &= ~bit;
        } else {
            state.layout.visible_mask |= bit;
        }
        apply_column_layout(state);
    } else if (selected == kColumnMenuReset) {
        state.layout = djmeta::default_batch_table_layout();
        apply_column_layout(state);
        update_table(state);
    }
}

// Shared context menu for the two independently configurable review grids.
// Drag reorder and widths are first captured from the real Windows header.
template<std::size_t N>
bool show_review_grid_column_menu(
    HWND dialog, HWND list, djmeta::ReviewGridLayout<N>& layout,
    const djmeta::ReviewGridLayout<N>& defaults,
    const std::array<const wchar_t*, N>& names, unsigned menu_base,
    LPARAM pointer, int temporarily_hidden_column = -1) {
    if (!list) return false;
    capture_review_grid_controls(list, layout, current_dpi(list));
    HMENU menu = CreatePopupMenu();
    if (!menu) return false;
    for (std::size_t i = 0; i < N; ++i) {
        const unsigned bit = 1u << i;
        const bool shown = (layout.visible_mask & bit) != 0;
        const UINT flags = MF_STRING |
            (shown ? MF_CHECKED : MF_UNCHECKED) |
            (shown && layout.visible_mask == bit ? MF_GRAYED : 0u);
        AppendMenuW(menu, flags, menu_base + static_cast<unsigned>(i), names[i]);
    }
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, menu_base + static_cast<unsigned>(N),
                L"Reset columns");

    const POINT location=native_column_menu_point(
        ListView_GetHeader(list),pointer);
    const UINT selected = TrackPopupMenu(menu,
        TPM_RIGHTBUTTON | TPM_RETURNCMD | TPM_NONOTIFY,
        location.x, location.y, 0, dialog, nullptr);
    DestroyMenu(menu);
    if (selected >= menu_base && selected < menu_base + N) {
        const std::size_t column = static_cast<std::size_t>(selected - menu_base);
        const bool visible = (layout.visible_mask & (1u << column)) != 0;
        if (!djmeta::set_review_column_visible(layout, column, !visible))
            return false;
    } else if (selected == menu_base + N) {
        layout = defaults;
        apply_review_grid_controls(list, layout, current_dpi(list),
                                   temporarily_hidden_column);
        return true; // sort key may also have changed: refresh source mapping
    } else return false;
    apply_review_grid_controls(list, layout, current_dpi(list),
                               temporarily_hidden_column);
    return false;
}

bool show_active_track_grid_column_menu(HWND dialog, PreviewState& state,
                                        LPARAM pointer) {
    const bool candidate=state.native_grid_candidate_mode;
    auto& layout=active_review_grid_layout(
        state.track_grid,state.candidate_track_grid,candidate);
    const auto defaults=candidate
        ? djmeta::default_review_grid_layout<4>({280,75,90,85})
        : default_track_grid_layout();
    return show_review_grid_column_menu(dialog,state.metadata_track_list,
        layout,defaults,
        candidate?kCandidateTrackGridColumnNames:kTrackGridColumnNames,
        kTrackColumnMenuBase,pointer,
        candidate && state.candidate_online_track_columns_active ? 3 : -1);
}

bool show_active_detail_grid_column_menu(HWND dialog, PreviewState& state,
                                         LPARAM pointer) {
    const bool candidate=state.native_grid_candidate_mode;
    auto& layout=active_review_grid_layout(
        state.detail_grid,state.candidate_detail_grid,candidate);
    const auto defaults=candidate
        ? djmeta::default_review_grid_layout<5>({260,165,130,95,160})
        : default_detail_grid_layout();
    return show_review_grid_column_menu(dialog,state.metadata_list,
        layout,defaults,
        candidate?kCandidateDetailGridColumnNames:kDetailGridColumnNames,
        kDetailColumnMenuBase,pointer);
}

// The header is a child of the ListView, not the dialog. Subclassing it
// ensures keyboard/mouse WM_CONTEXTMENU reliably reaches our column picker.
LRESULT CALLBACK batch_header_proc(
    HWND header, UINT message, WPARAM wp, LPARAM lp,
    UINT_PTR subclass_id, DWORD_PTR ref_data) {
    auto* state = reinterpret_cast<PreviewState*>(ref_data);
    if (message == WM_CONTEXTMENU && state && state->list) {
        const HWND dialog = GetParent(state->list);
        if (header == ListView_GetHeader(state->list)) {
            show_column_menu(dialog, *state, lp);
        } else if (header == ListView_GetHeader(state->metadata_track_list)) {
            if (show_active_track_grid_column_menu(dialog,*state,lp)) {
                update_master_table(*state);
                update_metadata_table(*state);
            }
        } else if (header == ListView_GetHeader(state->metadata_list)) {
            if (show_active_detail_grid_column_menu(dialog,*state,lp))
                update_metadata_table(*state);
        } else {
            return DefSubclassProc(header, message, wp, lp);
        }
        return 0;
    }
    if (message == WM_NCDESTROY)
        RemoveWindowSubclass(header, batch_header_proc, subclass_id);
    return DefSubclassProc(header, message, wp, lp);
}

void capture_resize_layout(PreviewState& state) {
    const HWND dialog = state.dialog;
    if (!dialog || !state.list) return;
    RECT client{}, window_rect{}, list_rect{};
    GetClientRect(dialog, &client);
    GetWindowRect(dialog, &window_rect);
    GetWindowRect(state.list, &list_rect);
    MapWindowPoints(HWND_DESKTOP, dialog,
                    reinterpret_cast<POINT*>(&list_rect), 2);
    state.initial_list_bottom = list_rect.bottom;
    state.initial_client_width = client.right;
    state.initial_client_height = client.bottom;
    state.initial_window_width = window_rect.right - window_rect.left;
    state.initial_window_height = window_rect.bottom - window_rect.top;
    state.initial_window_left = window_rect.left;
    state.initial_window_top = window_rect.top;
    state.resize_controls.clear();

    EnumChildWindows(dialog, [](HWND control, LPARAM state_ptr) -> BOOL {
        auto& current = *reinterpret_cast<PreviewState*>(state_ptr);
        if (GetParent(control) != current.dialog) return TRUE;
        NativePreviewResizeChild layout;
        layout.window = control;
        GetWindowRect(control, &layout.original);
        MapWindowPoints(HWND_DESKTOP, current.dialog,
                        reinterpret_cast<POINT*>(&layout.original), 2);
        const int id = GetDlgCtrlID(control);
        layout.stretch_width =
            id == IDC_BATCH_LIST || id == IDC_BATCH_HISTORY_LIST ||
            id == IDC_BATCH_PLAN_REVIEW ||
            id == IDC_BATCH_TABS || id == IDC_BATCH_PROFILE_PICKER ||
            id == IDC_BATCH_DESTINATION || id == IDC_BATCH_PATTERN ||
            id == IDC_RULE_BROWSER_QUERY || id == IDC_RULE_DRAFT_REPLACEMENT ||
            // Keep each resizable editor with its own right-anchored actions.
            // Full-row status and token fields have no trailing action.
            id == IDC_BATCH_HINT || id == IDC_BATCH_GUIDE ||
            id == IDC_METADATA_MB_QUERY || id == IDC_METADATA_DISCOGS_TOKEN ||
            id == IDC_METADATA_NAME_QUERY || id == IDC_METADATA_TAG_QUERY ||
            id == IDC_BATCH_LOCATION_FILTER || id == IDC_BATCH_HISTORY_FILTER ||
            id == IDC_METADATA_TRACK_FILTER ||
            id == IDC_METADATA_MANUAL_INPUT ||
            (id == -1 && layout.original.right >
             current.initial_client_width - 24);
        layout.stretch_height = id == IDC_BATCH_LIST ||
                                id == IDC_BATCH_PLAN_REVIEW ||
                                id == IDC_BATCH_HISTORY_LIST ||
                                id == IDC_METADATA_LIST ||
                                id == IDC_METADATA_TRACK_LIST;
        layout.shift_down = id != IDC_BATCH_LIST &&
            id != IDC_BATCH_PLAN_REVIEW &&
            id != IDC_BATCH_HISTORY_LIST && id != IDC_METADATA_LIST &&
            id != IDC_METADATA_TRACK_LIST &&
            id != IDC_BATCH_TABS &&
            layout.original.top >= current.initial_list_bottom;
        layout.shift_right = id == IDC_RULE_BROWSER_SEARCH ||
                             id == IDC_RULE_DRAFT_PREVIEW ||
                             id == IDC_RULE_DRAFT_RESET ||
                             id == IDC_RULE_DRAFT_COPY ||
                             id == IDC_METADATA_MB_SEARCH ||
                             id == IDC_METADATA_NAME_CLEAR ||
                             id == IDC_METADATA_TAG_CLEAR ||
                             id == IDC_METADATA_VISIBLE_WHITESPACE ||
                             id == IDC_BATCH_HISTORY_SOURCE_LABEL ||
                             id == IDC_BATCH_HISTORY_SOURCE ||
                             id == IDC_METADATA_GENERATE_CUE ||
                             id == IDC_METADATA_INSPECT_CUE ||
                             id == IDC_METADATA_MB_LOAD_RELEASE ||
                             id == IDC_METADATA_IMPORT_CANDIDATE ||
                             id == IDC_METADATA_USE_VALUE ||
                             id == IDC_BATCH_PROFILE_SAVE ||
                             id == IDC_BATCH_PROFILE_RENAME ||
                             id == IDC_BATCH_PROFILE_DELETE ||
                             id == IDC_BATCH_PROFILE_COPY ||
                             id == IDC_BATCH_PROFILE_PASTE ||
                             id == IDC_BATCH_FILE_ACTION ||
                             id == IDC_BATCH_LOCATION_NOTE ||
                             id == IDC_BATCH_APPLY_SELECTED ||
                              id == IDC_BATCH_APPLY_VISIBLE ||
                              id == IDC_BATCH_APPLY_ALL || id == IDCANCEL;
        current.resize_controls.push_back(layout);
        return TRUE;
    }, reinterpret_cast<LPARAM>(&state));
}

bool review_split_originals(const PreviewState& state, RECT& master, RECT& detail) {
    bool found_master=false, found_detail=false;
    for(const auto& child:state.resize_controls) {
        if(child.window==state.metadata_track_list) {
            master=child.original;
            found_master=true;
        }
        if(child.window==state.metadata_list) {
            detail=child.original;
            found_detail=true;
        }
    }
    return found_master && found_detail;
}

bool current_review_split_rects(const PreviewState& state,
                                RECT& master, RECT& detail) {
    if(!state.dialog || !state.metadata_track_list || !state.metadata_list ||
       !GetWindowRect(state.metadata_track_list,&master) ||
       !GetWindowRect(state.metadata_list,&detail)) return false;
    MapWindowPoints(HWND_DESKTOP,state.dialog,
                    reinterpret_cast<POINT*>(&master),2);
    MapWindowPoints(HWND_DESKTOP,state.dialog,
                    reinterpret_cast<POINT*>(&detail),2);
    return true;
}

void layout_rule_browser(PreviewState& state) {
    if(!state.rule_browser) return;
    RECT client{};
    if(!GetClientRect(state.dialog,&client)) return;
    const HWND list=GetDlgItem(state.dialog,IDC_RULE_BROWSER_LIST);
    const HWND detail=GetDlgItem(state.dialog,IDC_RULE_BROWSER_DETAIL);
    std::vector<NativePreviewResizeChild> panes;
    for(const auto& child:state.resize_controls)
        if(child.window==list || child.window==detail) panes.push_back(child);
    if(panes.size()==2)
        (void)apply_native_preview_resize(panes,list,detail,
            client.right-state.initial_client_width,client.bottom-state.initial_client_height,
            0,MulDiv(160,state.active_dpi,96),MulDiv(180,state.active_dpi,96));
    align_label_to_input(state.dialog,IDC_RULE_BROWSER_FILTER_LABEL,IDC_RULE_BROWSER_FILTER);
    align_label_to_input(state.dialog,IDC_RULE_BROWSER_QUERY_LABEL,IDC_RULE_BROWSER_QUERY);
    align_native_edit_to_action(state.dialog,IDC_RULE_BROWSER_QUERY,IDC_RULE_BROWSER_SEARCH);
    RECT table{};
    if(GetClientRect(list,&table)) {
        const int priority_width=MulDiv(65,state.active_dpi,96);
        const int state_width=MulDiv(75,state.active_dpi,96);
        const int safety_width=MulDiv(90,state.active_dpi,96);
        const int id_width=(std::max)(MulDiv(160,state.active_dpi,96),
            static_cast<int>(table.right)-priority_width-state_width-safety_width);
        const int widths[]{id_width,priority_width,state_width,safety_width};
        for(int column=0;column<4;++column)
            if(ListView_GetColumnWidth(list,column)!=widths[column])
                ListView_SetColumnWidth(list,column,widths[column]);
    }
}

void resize_batch_dialog(PreviewState& state, int width, int height) {
    if (state.resize_controls.empty() || width < 1 || height < 1) return;
    const int dx = width - state.initial_client_width;
    const int dy = height - state.initial_client_height;
    if (!apply_native_preview_resize(
            state.resize_controls, state.metadata_track_list, state.metadata_list,
            dx, dy, MulDiv(state.review_split_offset_96,state.active_dpi,96),
            MulDiv(160,state.active_dpi,96),
            MulDiv(180,state.active_dpi,96))) return;
    align_native_preview_form(state.dialog);
    layout_musicbrainz_detail_pane(state);
    layout_precision_page(state);
    layout_rule_browser(state);
    if (state.musicbrainz_live_view)
        update_musicbrainz_browse_headers(state);
    // Repaint moved siblings as a single region. Do not force synchronous
    // painting for every WM_SIZE while the user is dragging the border.
    RedrawWindow(state.dialog, nullptr, nullptr,
                 RDW_INVALIDATE | RDW_ALLCHILDREN | RDW_ERASE);
}

// Mouse, context menu and keyboard share the same clamped geometry and
// persisted 96-DPI offset. Only move HWNDs when a real visible change occurs.
bool apply_review_split_offset(PreviewState& state, int requested_96) {
    RECT original_master{},original_detail{},client{};
    if(!state.show_metadata ||
       !review_split_originals(state,original_master,original_detail) ||
       !GetClientRect(state.dialog,&client) || state.active_dpi<96)
        return false;
    const int dx=client.right-state.initial_client_width;
    const int dy=client.bottom-state.initial_client_height;
    const auto bounded=review_split_geometry(
        original_master,original_detail,dx,dy,
        MulDiv((std::clamp)(requested_96,-2000,2000),state.active_dpi,96),
        MulDiv(160,state.active_dpi,96),
        MulDiv(180,state.active_dpi,96));
    const int effective_px=bounded.master.right-
        (original_master.right+dx/2);
    const int effective_96=(std::clamp)(
        MulDiv(effective_px,96,state.active_dpi),-2000,2000);
    if(state.review_split_offset_96==effective_96) return false;
    state.review_split_offset_96=effective_96;
    resize_batch_dialog(state,client.right,client.bottom);
    return true;
}

void restore_batch_dialog_window_size(PreviewState& state) {
    if (!state.dialog || state.initial_window_width <= 0) return;
    const int dpi = (std::max)(96, state.active_dpi);
    const auto saved_placement=load_batch_preview_window_placement();
    const auto saved_size=load_batch_preview_window_size();
    if (!saved_placement && !saved_size) return;

    const int target_width = saved_placement
        ? MulDiv(saved_placement->width_at_96_dpi,dpi,96)
        : MulDiv(saved_size->width_at_96_dpi,dpi,96);
    const int target_height = saved_placement
        ? MulDiv(saved_placement->height_at_96_dpi,dpi,96)
        : MulDiv(saved_size->height_at_96_dpi,dpi,96);
    RECT proposed{};
    if (!GetWindowRect(state.dialog,&proposed)) return;
    int left=saved_placement
        ? MulDiv(saved_placement->left_at_96_dpi,dpi,96) : proposed.left;
    int top=saved_placement
        ? MulDiv(saved_placement->top_at_96_dpi,dpi,96) : proposed.top;

    RECT search_rect{left,top,left+target_width,top+target_height};
    HMONITOR monitor=MonitorFromRect(&search_rect,MONITOR_DEFAULTTONEAREST);
    MONITORINFO screen{};
    screen.cbSize=sizeof(screen);
    if (!monitor || !GetMonitorInfoW(monitor,&screen)) return;
    const bool workspace_coordinates=
        saved_placement && saved_placement->maximized;
    const auto clamped=djmeta::clamp_preview_restore_pixels(
        {left,top,target_width,target_height},
        state.initial_window_width,state.initial_window_height,
        {screen.rcMonitor.left,screen.rcMonitor.top,
         screen.rcWork.left,screen.rcWork.top,
         screen.rcWork.right-screen.rcWork.left,
         screen.rcWork.bottom-screen.rcWork.top},
        workspace_coordinates);
    if(!clamped) return;
    const RECT target{clamped->left,clamped->top,
                      clamped->left+clamped->width,
                      clamped->top+clamped->height};
    // This is the exact production HWND path tested by the Windows harness.
    // A maximized top-level dialog has workspace rcNormalPosition; normal
    // windows use actual screen rectangles. Do not interchange Win32 APIs.
    if(native_restore_saved_workspace_bounds(
           state.dialog,target,workspace_coordinates))
        state.last_nonminimized_maximized=workspace_coordinates;
}

void save_batch_dialog_window_size(const PreviewState& state) {
    if (!state.dialog || state.initial_window_width<=0 ||
        state.initial_window_height<=0) return;
    WINDOWPLACEMENT placement{};
    placement.length=sizeof(placement);
    if (!GetWindowPlacement(state.dialog,&placement))
        return;
    // For maximized dialogs rcNormalPosition holds the restored rectangle.
    // A normal window uses its actual desktop rect for correct screen position.
    RECT bounds=placement.rcNormalPosition;
    const bool iconic=IsIconic(state.dialog)!=FALSE;
    const bool maximized=native_workspace_saved_maximized(
        IsZoomed(state.dialog)!=FALSE,iconic,
        state.last_nonminimized_maximized);
    if(iconic && !maximized) {
        // GetWindowPlacement returns workspace coordinates for an iconic
        // window too. Keep the last real screen bounds captured on move/size.
        if(!state.has_last_normal_screen_bounds) return;
        bounds=state.last_normal_screen_bounds;
    } else if(!maximized &&
              !native_capture_normal_screen_bounds(state.dialog,bounds)) {
        return;
    }
    const int width=bounds.right-bounds.left;
    const int height=bounds.bottom-bounds.top;
    if (width<=0 || height<=0) return;
    const int dpi=(std::max)(96,state.active_dpi);
    djmeta::PreviewWindowPlacement saved{
        MulDiv(bounds.left,96,dpi), MulDiv(bounds.top,96,dpi),
        MulDiv(width,96,dpi), MulDiv(height,96,dpi), maximized};
    if (!djmeta::valid_preview_window_placement(saved)) return;
    if (!load_batch_preview_window_placement() && !maximized &&
        bounds.left==state.initial_window_left &&
        bounds.top==state.initial_window_top &&
        width==state.initial_window_width &&
        height==state.initial_window_height &&
        !load_batch_preview_window_size()) return;
    store_batch_preview_window_placement(saved);
}

void apply_review_action(HWND dialog, PreviewState& state,
                         djmeta::ReviewAction action) {
    const NativeWorkflowAuditFence fence(state);
    const auto require_review_current=[&] {
        if(!fence.current()) throw std::invalid_argument("Review context changed during validation; retry.");
    };
    require_review_current();
    const int scope = static_cast<int>(SendDlgItemMessageW(
        dialog, IDC_METADATA_REVIEW_SCOPE, CB_GETCURSEL, 0, 0));
    require_review_current();
    if (scope < 0 || scope > 5)
        throw std::invalid_argument("Choose a review scope.");

    // Resolve the one selected detail row to its immutable source/proposal
    // identity, not a sorted ListView coordinate or CUE virtual subsong.
    const auto selected_field_anchor=[&]() {
        const auto rows=selected_native_proposal_ids(
            state.metadata_list,state.metadata_view_order,
            state.focused_metadata_rows.size());
        if(rows.size()!=1)
            throw std::invalid_argument(
                "Select exactly one field proposal for field-scoped review.");
        const auto& row=state.focused_metadata_rows.at(rows.front());
        if(row.source_index>=state.analyses.size() ||
           row.proposal_index>=state.analyses[row.source_index].proposals.size() ||
           row.source_index>=state.entries.size() ||
           !state.entries[row.source_index].input.physical_source_qualified ||
           state.entries[row.source_index].handle->get_subsong_index()!=0 ||
           is_external_cue_locator(
               state.entries[row.source_index].input.source_path) ||
           state.entries[row.source_index].observed_physical_key.empty() ||
           state.entries[row.source_index].observed_source_guard.empty() ||
           row.field!=state.analyses[row.source_index]
                         .proposals[row.proposal_index].field)
            throw std::invalid_argument(
                "Selected field or physical source is stale or unqualified.");
        return std::pair<std::size_t,std::size_t>{
            row.source_index,row.proposal_index};
    };
    const auto field_scope_sources=[&](int requested_scope) {
        std::vector<std::size_t> ids;
        if(requested_scope==4) ids=state.track_view_order;
        else if(requested_scope==5) {
            ids.reserve(state.entries.size());
            for(std::size_t i=0;i<state.entries.size();++i) ids.push_back(i);
        } else throw std::invalid_argument("Unknown field review scope.");
        if(state.entries.size()!=state.analyses.size())
            throw std::invalid_argument("Field review batch snapshot stale.");
        std::vector<std::size_t> physical;
        physical.reserve(ids.size());
        for(const auto source:ids) {
            if(source>=state.entries.size())
                throw std::invalid_argument("Field review source identity stale.");
            const auto& entry=state.entries[source];
            if(entry.input.physical_source_qualified &&
               entry.handle->get_subsong_index()==0 &&
               !is_external_cue_locator(entry.input.source_path) &&
               !entry.observed_physical_key.empty() &&
               !entry.observed_source_guard.empty())
                physical.push_back(source);
        }
        return physical;
    };
    // Resolve the complete captured scope identically before and after consent.
    const auto all_review_targets=[&] {
        djmeta::ReviewProposalTargets result;
        for(std::size_t track=0;track<state.analyses.size();++track)
            for(std::size_t j=0;j<state.analyses[track].proposals.size();++j)
                result.emplace_back(track,j);
        return result;
    };
    std::pair<std::size_t,std::size_t> field_anchor{};
    std::string field_name;
    std::vector<std::size_t> field_sources;

    // The selected identity always refers to analysis.proposals; neither
    // a sorted UI row nor a filtered field name is an edit target.
    std::set<std::pair<std::size_t, std::size_t>> targets;
    if (state.existing_tags_view)
        throw std::invalid_argument(
            "Original tag inventory is read-only. Select a proposal view first.");
    if (scope == 0) {
        for (const auto proposal_row : selected_native_proposal_ids(
                state.metadata_list, state.metadata_view_order,
                state.focused_metadata_rows.size())) {
            const auto& diff = state.focused_metadata_rows[proposal_row];
            targets.emplace(diff.source_index, diff.proposal_index);
        }
    } else if (scope == 1) {
        for (const auto track :
                selected_native_view_ids(state.metadata_track_list, state.track_view_order)) {
            if (track >= state.analyses.size()) continue;
            for (std::size_t j = 0; j < state.analyses[track].proposals.size(); ++j)
                targets.emplace(track, j);
        }
    } else if (scope == 2) {
        const auto all=all_review_targets();
        targets.insert(all.begin(),all.end());
    } else if(scope==3) {
        // Filtered source IDs, not all selected tracks or visible row offsets.
        const auto visible=djmeta::visible_review_proposal_targets(
            state.analyses,state.track_view_order);
        targets.insert(visible.begin(),visible.end());
    } else {
        field_anchor=selected_field_anchor();
        field_name=state.analyses[field_anchor.first]
                        .proposals[field_anchor.second].field;
        field_sources=field_scope_sources(scope);
        const auto matching=djmeta::same_field_review_proposal_targets(
            state.analyses,field_sources,field_name);
        targets.insert(matching.begin(),matching.end());
    }
    if (targets.empty()) {
        MessageBoxW(dialog, L"Select changes or tracks with proposals first.",
                    L"Metadata Review", MB_OK | MB_ICONINFORMATION);
        return;
    }

    // Manual replacement is either one selected proposal, or one scalar
    // proposal of the SAME field per qualified physical source. Multivalue,
    // duplicate field names, virtual tracks and CUE remain out of scope.
    std::string manual_value;
    if(action==djmeta::ReviewAction::ManualValue) {
        if((scope!=0 && scope!=4 && scope!=5) ||
           (scope==0 && targets.size()!=1))
            throw std::invalid_argument(
                "Manual replacement requires one proposal or a physical same-field scope.");
        manual_value=to_utf8(read_control(dialog,IDC_METADATA_MANUAL_INPUT));
        if(!djmeta::valid_manual_review_value(manual_value) ||
           (scope>=4 && (manual_value.size()>512 ||
                          manual_value.find('\t')!=std::string::npos)))
            throw std::invalid_argument(
                "Enter a nonempty, single-line manual value (max 512 bytes for bulk).");
        if(scope>=4) {
            std::set<std::size_t> unique_sources;
            for(const auto& [source,proposal]:targets) {
                if(source>=state.entries.size() ||
                   !unique_sources.insert(source).second)
                    throw std::invalid_argument(
                        "Bulk Manual requires exactly one proposal per physical source.");
                const auto entry=state.entries[source];
                verify_snapshot(entry);
                require_review_current();
                const auto original=metadata_from_file_info(
                    entry.handle->get_info_ref()->info());
                require_review_current();
                if(!djmeta::scalar_manual_review_target(
                       original,state.analyses[source],proposal,field_name))
                    throw std::invalid_argument(
                        "Bulk Manual excludes multivalue, duplicate, protected or stale fields.");
            }
        }
    }

    // Bulk scope is always default-No. A modal dialog pumps Windows messages:
    // validate the exact source/proposal set, selected field, rules and all
    // physical snapshots again before staging a single in-memory decision.
    require_review_current();
    if(scope>=2) {
        const std::vector<std::pair<std::size_t,std::size_t>> captured_targets{
            targets.begin(),targets.end()};
        const auto changed=action==djmeta::ReviewAction::ManualValue
            ? djmeta::count_manual_review_action_changes(
                captured_targets,state.review_decisions,manual_value)
            : djmeta::count_visible_review_action_changes(
                captured_targets,state.review_decisions,action);
        if(changed==0) return;
        const auto decision_preimage=djmeta::capture_review_decision_preimage(
            captured_targets,state.review_decisions);
        const auto visible_sources=state.track_view_order;
        const auto filter=state.track_discovery;
        const auto focus=state.metadata_focus;
        const auto generation=state.workspace_generation;
        const auto selected_source=state.selected_track_index;
        const wchar_t* verb=action==djmeta::ReviewAction::Accept?L"ACCEPT":
            action==djmeta::ReviewAction::Reject?L"REJECT":
            action==djmeta::ReviewAction::Pending?L"RESET":L"MANUAL REPLACE";
        std::wstring confirmation;
        if(scope==2) {
            confirmation=L"Apply "+std::wstring(verb)+
                L" to all "+std::to_wstring(targets.size())+
                L" proposals in the complete captured batch ("+
                std::to_wstring(state.entries.size())+
                L" tracks)? "+std::to_wstring(changed)+
                L" decisions will actually change.\n\n"+
                L"Hidden and unmarked tracks are included; detail and track filters do not limit this action.";
        } else if(scope==3) {
            confirmation=L"Apply "+std::wstring(verb)+
                L" to all "+std::to_wstring(targets.size())+
                L" proposals in "+std::to_wstring(visible_sources.size())+
                L" currently visible tracks? "+std::to_wstring(changed)+
                L" decisions will actually change.\n\nThe Tracks filter selects sources; "+
                L"ALL proposal fields for those sources are included, even if "+
                L"the Music/Extended detail filter hides some.";
        } else {
            confirmation=L"Apply "+std::wstring(verb)+
                L" to the exact field '"+from_utf8(field_name)+L"' across "+
                std::to_wstring(field_sources.size())+
                L" qualified physical tracks ("+
                std::to_wstring(targets.size())+L" proposals, "+
                std::to_wstring(changed)+L" decisions changing)?\n\n"+
                (scope==4
                    ? L"Only the currently visible filtered source queue is in scope."
                    : L"ALL captured physical source tracks are in scope, including hidden rows.")+
                std::wstring(L"\nOnly this field (all its existing proposal values) is selected. ")+
                L"Other tags and CUE/virtual tracks are excluded.";
            if(action==djmeta::ReviewAction::ManualValue)
                confirmation+=L"\n\nManual replacement: \""+
                    from_utf8(manual_value)+
                    L"\"\nExactly one original scalar field value per physical source. "
                    L"Multivalues, duplicate-name fields and CUE are excluded.";
        }
        confirmation+=L"\n\nOnly in-memory review decisions and raw filename previews "+
                      std::wstring(L"change. No tags, CUE or audio files are written.");
        if(MessageBoxW(dialog,confirmation.c_str(),
                       L"Confirm bulk metadata review",
                       MB_YESNO|MB_ICONQUESTION|MB_DEFBUTTON2)!=IDYES)
            return;
        if(!IsWindow(dialog) || g_workspace!=dialog ||
           g_workspace_generation!=generation ||
           GetWindowLongPtrW(dialog,GWLP_USERDATA)!=
               reinterpret_cast<LONG_PTR>(&state))
            return;
        require_review_current();
        if(state.stale || !state.show_metadata || state.show_candidate ||
           state.existing_tags_view ||
           state.track_discovery!=filter || state.metadata_focus!=focus ||
           state.selected_track_index!=selected_source ||
           state.track_view_order!=visible_sources ||
           SendDlgItemMessageW(dialog,IDC_METADATA_REVIEW_SCOPE,
                               CB_GETCURSEL,0,0)!=scope)
            throw std::invalid_argument(
                "Bulk review selection changed during confirmation. Retry.");
        std::vector<std::pair<std::size_t,std::size_t>> fresh_targets;
        if(scope==2) {
            fresh_targets=all_review_targets();
        } else if(scope==3) {
            fresh_targets=djmeta::visible_review_proposal_targets(
                state.analyses,state.track_view_order);
        } else {
            if(selected_field_anchor()!=field_anchor ||
               state.analyses[field_anchor.first]
                   .proposals[field_anchor.second].field!=field_name ||
               field_scope_sources(scope)!=field_sources)
                throw std::invalid_argument(
                    "Field review anchor or physical source scope changed.");
            fresh_targets=djmeta::same_field_review_proposal_targets(
                state.analyses,field_sources,field_name);
        }
        std::sort(fresh_targets.begin(),fresh_targets.end());
        if(!djmeta::review_decision_preimage_matches(decision_preimage,fresh_targets,state.review_decisions) ||
           (action==djmeta::ReviewAction::ManualValue
               ? djmeta::count_manual_review_action_changes(
                   captured_targets,state.review_decisions,manual_value)
               : djmeta::count_visible_review_action_changes(
                   captured_targets,state.review_decisions,action))!=changed ||
           (action==djmeta::ReviewAction::ManualValue &&
            to_utf8(read_control(dialog,IDC_METADATA_MANUAL_INPUT))!=manual_value))
            throw std::invalid_argument(
                "Bulk review proposal identities, manual value or decisions changed.");
        for(std::size_t source=0;source<state.entries.size();++source) {
            verify_snapshot(state.entries[source]);
            require_review_current();
        }
        if(action==djmeta::ReviewAction::ManualValue) {
            for(const auto& [source,proposal]:captured_targets) {
                const auto handle=state.entries.at(source).handle;
                const auto original=metadata_from_file_info(handle->get_info_ref()->info());
                require_review_current();
                if(!djmeta::scalar_manual_review_target(
                       original,state.analyses.at(source),proposal,field_name))
                    throw std::invalid_argument(
                        "Bulk Manual field changed during confirmation.");
            }
        }
        verify_rules_snapshot(state.captured_rules);
    }

    require_review_current();
    // Stage only touched tracks. Deep-copying all captured metadata and
    // decisions for each Accept/Reject makes 50k+ track reviews O(library
    // size) in allocations even when changing a single field.
    std::map<std::size_t,std::vector<djmeta::ReviewDecision>> next_decisions;
    std::map<std::size_t,PreviewEntry> next_entries;
    std::set<std::size_t> affected_tracks;
    std::size_t changed_decisions=0;
    // Recalculate the currently selected online source's advisory raw path
    // together with a local decision. Never publish a route computed from
    // yesterday's accepted values or a half-applied batch.
    bool reviewed_online_route=false;
    std::optional<std::pair<std::string,std::string>> refreshed_online_route;
    for (const auto& target : targets) {
        const auto track = target.first;
        const auto proposal = target.second;
        if (track >= state.review_decisions.size() ||
            proposal >= state.review_decisions[track].size() ||
            track >= state.entries.size())
            throw std::invalid_argument("Selection no longer matches captured proposals.");
        const auto& previous=state.review_decisions[track][proposal];
        if(previous.action==action &&
           (action!=djmeta::ReviewAction::ManualValue ||
            previous.manual_value==manual_value))
            continue; // repeated Accept/Reject/Reset is a true preview no-op
        auto [it, inserted] = next_decisions.try_emplace(
            track,state.review_decisions[track]);
        it->second[proposal] = {action, manual_value};
        affected_tracks.insert(track);
        ++changed_decisions;
    }

    // A repeated identical decision is not a new action. Preserve the last
    // reversible preview state, layout, and costly 54k-row update.
    if(affected_tracks.empty()) return;
    TitleformatBatchEvaluator formatter;
    for (const auto track : affected_tracks) {
        auto [it, inserted] = next_entries.try_emplace(
            track,state.entries[track]);
        auto& entry = it->second;
        verify_snapshot(entry);
        require_review_current();
        const auto current = entry.handle->get_info_ref();
        require_review_current();
        const auto original = metadata_from_file_info(current->info());
        auto staged = djmeta::project_explicit_review_decisions(
            original, state.analyses[track], next_decisions[track]);
        // Unlike the visible SAFE-inclusive normalization preview, a
        // *potential physical write* must contain ONLY explicitly Accept or
        // ManualValue decisions. Recheck it against the actual physical
        // carrier and fresh source guard before displaying the new decision.
        // No SDK tag writer is called here; virtual/CUE selections remain
        // independently read-only.
        if(entry.input.physical_source_qualified) {
            bool selected_postimage_changed=false;
            djmeta::PhysicalTagSourceSnapshot physical;
            physical.qualified_physical=true;
            physical.host_physical_key=entry.observed_physical_key;
            physical.source_guard=entry.observed_source_guard;
            physical.original=original;
            const auto verified=djmeta::preview_explicit_normalizer_physical_tags(
                physical,original,entry.observed_physical_key,
                entry.observed_source_guard,
                state.analyses[track],state.analyses[track].ruleset_revision,
                next_decisions[track]);
            if(!verified.eligible)
                throw std::invalid_argument(
                    "Physical tag decisions rejected: "+verified.rejection);
            selected_postimage_changed=verified.changed;
            // An online selection already visible for THIS physical source
            // must remain compatible with the new local Accept/Manual choice.
            // Re-stage both independent immutable evidence streams before
            // publishing any new local decision; never prefer one silently.
            if(native_recheck_preserved_online_selection(
                   state.online_field_snapshot.has_value(),
                   state.online_edition_source,track,
                   state.online_included_fields.size())) {
                djmeta::UnifiedReviewBatchReprobe unified;
                unified.normalizer.live.captured=physical;
                unified.normalizer.live.fresh_tags=original;
                unified.normalizer.live.live_physical_key=
                    entry.observed_physical_key;
                unified.normalizer.live.live_source_guard=
                    entry.observed_source_guard;
                unified.normalizer.captured_analysis=state.analyses[track];
                unified.normalizer.active_ruleset_revision=
                    state.analyses[track].ruleset_revision;
                unified.normalizer.decisions=next_decisions[track];
                unified.online_capture=*state.online_field_snapshot;
                unified.selected_online_indices=state.online_included_fields;
                unified.explicit_date_targets=state.online_date_targets;
                djmeta::online::require_online_field_policy(*state.online_field_snapshot,
                    state.online_included_fields,state.online_date_targets,state.provider_preferences);
                const auto joint=djmeta::preview_unified_review_physical_tags(
                    unified);
                if(!joint.physical.eligible)
                    throw std::invalid_argument(
                        "Local change conflicts with selected online fields. "
                        "Review/ignore one source first: "+joint.rejection);
                reviewed_online_route=true;
                selected_postimage_changed=joint.physical.changed;
                // The current route belongs to this exact source only if its
                // per-track override agrees with the global native controls.
                // Otherwise clear the old raw preview; never claim it applies.
                try {
                    const auto choice=read_choice(dialog);
                    require_review_current();
                    if(choice.display_name==state.current_choice.display_name &&
                       choice.destination_root==state.current_choice.destination_root &&
                       choice.titleformat_expression==
                           state.current_choice.titleformat_expression &&
                       entry.input.profile==choice.display_name &&
                       entry.input.destination_root==choice.destination_root &&
                       entry.route_expression==choice.titleformat_expression &&
                       djmeta::raw_destination_root_lexically_safe(
                           choice.destination_root)) {
                        const auto before=evaluate_titleformat_against_canonical(
                            entry.handle->get_location(),current->info(),
                            original,choice.titleformat_expression);
                        const auto after=evaluate_titleformat_against_canonical(
                            entry.handle->get_location(),current->info(),
                            joint.physical.planned,choice.titleformat_expression);
                        if(before.size()<=2048 && after.size()<=2048 &&
                           djmeta::raw_relative_path_lexically_safe(before) &&
                           djmeta::raw_relative_path_lexically_safe(after))
                            refreshed_online_route=std::make_pair(before,after);
                    }
                } catch(const std::exception&) {
                    // Only the advisory filename is unqualified; the
                    // independently verified tag selection stays available.
                }
            }
            // Reset/Reject/Pending and accepted exact no-ops MUST NOT issue
            // thousands of OS probes in a 54k-track library. There is no
            // candidate physical mutation for these decisions.
            require_review_current();
            if(selected_postimage_changed) {
                const auto live=probe_host_file_readonly(entry.input.source_path);
                require_review_current();
                if(live.state!=HostFileState::ExistingFile ||
                   live.host_physical_key!=entry.observed_physical_key ||
                   live.source_guard!=entry.observed_source_guard)
                    throw std::runtime_error(
                        "Physical file changed during metadata review. Refresh snapshot.");
            }
            // A changed detached postimage is NOT authorization to write.
        }
        entry.staged = std::move(staged.document);
        entry.input.semantic_proposals_pending = staged.unresolved_semantic > 0;
        entry.input.raw_relative_path.clear();
        reset_raw_target_observation(entry);
        // Any decision invalidates prior filesystem/CUE preflight, even if a
        // user picks the original value. No file or tag writer is invoked.
        entry.input.filesystem_target_checked = false;
        entry.input.cue_dependencies_checked = false;
        if (entry.input.physical_source_qualified) {
            entry.input.raw_relative_path = formatter.evaluate(
                entry.handle->get_location(), current->info(),
                entry.staged, entry.route_expression);
        }
        require_review_current();
    }
    // Transactional whole-batch stale-input gate before publishing preview.
    for (std::size_t source=0;source<state.entries.size();++source) {
        verify_snapshot(state.entries[source]);
        require_review_current();
    }
    verify_rules_snapshot(state.captured_rules);
    require_review_current();

    // Every affected row and the entire source/ruleset snapshot have passed.
    // Commit only touched identities. No public writer or filesystem action.
    ++state.workflow_revision;
    for (auto& [track, entry] : next_entries) {
        using std::swap;
        swap(state.entries[track],entry);
        swap(state.review_decisions[track],next_decisions.at(track));
    }
    if(next_entries.size()<=kMaxPreviewUndoSources) {
        PreviewUndoFrame frame;
        frame.kind=PreviewUndoFrame::Kind::Review;
        frame.previous_entries=std::move(next_entries);
        frame.previous_decisions=std::move(next_decisions);
        state.last_preview_undo=std::move(frame);
    } else state.last_preview_undo.reset();
    if(reviewed_online_route) {
        state.online_raw_target_observation.reset();
        // Every affected source was validated before the local batch was
        // committed. A stale or per-track overridden route is never shown.
        state.online_raw_route_valid=refreshed_online_route.has_value();
        state.online_raw_route_before=refreshed_online_route
            ? std::move(refreshed_online_route->first):std::string{};
        state.online_raw_route_after=refreshed_online_route
            ? std::move(refreshed_online_route->second):std::string{};
    }
    // Source metadata and proposal types are snapshot-immutable. A decision
    // changes only the touched tracks' pending/staged/REVIEW queue counts.
    update_pending_review_summaries(state,affected_tracks);
    update_table(state);
    if(state.retired) return;
    EnableWindow(GetDlgItem(dialog,IDC_BATCH_UNDO),
                 state.last_preview_undo ? TRUE : FALSE);
    update_master_table(state);
    update_metadata_table(state);
    if (action == djmeta::ReviewAction::ManualValue)
        SetDlgItemTextW(dialog, IDC_METADATA_MANUAL_INPUT, L"");
    const auto kind=action==djmeta::ReviewAction::Accept
        ? PreviewHistoryKind::Accept
        : action==djmeta::ReviewAction::Reject
        ? PreviewHistoryKind::Reject
        : action==djmeta::ReviewAction::ManualValue
        ? PreviewHistoryKind::Manual : PreviewHistoryKind::Reset;
    record_preview_history(state,kind,affected_tracks.size(),
        changed_decisions,static_cast<unsigned>(scope),
        affected_tracks.size()==1 ? *affected_tracks.begin() : static_cast<std::size_t>(-1));
}

// One fail-closed entry decision for the visible Studio review and the
// Precision CUE dispatch callback. Keep the original specific blocker.
// Reuse the captured physical source and version identity at CUE entry and
// every later child-dialog review/dispatch. A valid path alone is insufficient.
bool precision_cue_source_evidence_current(
    const PreviewEntry& entry, const HostFileObservation& observed) {
    return entry.input.physical_source_qualified &&
        !entry.observed_physical_key.empty() &&
        !entry.observed_source_guard.empty() &&
        observed.state == HostFileState::ExistingFile &&
        observed.host_physical_key == entry.observed_physical_key &&
        observed.source_guard == entry.observed_source_guard;
}

// A host probe can fail independently of the Studio file-plan decision.
// Convert every observation failure into a visible fail-closed CUE blocker.
template <typename Observe>
std::wstring precision_cue_recheck_source_blocker(
    const PreviewEntry& entry, Observe&& observe) {
    try {
        if (!precision_cue_source_evidence_current(entry, observe()))
            return L"BLOCKED: selected physical MP3 source changed; reopen Precision CUE.";
    } catch (...) {
        return L"BLOCKED: selected physical MP3 source could not be rechecked; refresh and reopen Precision CUE.";
    }
    return {};
}

// One parent workflow revision must survive BOTH SDK boundaries. A valid
// final audit alone cannot prove that the preceding source checks belonged
// to the same plan. In particular do not start a second host call after
// the first one retired the workspace or rebuilt its review/route state.
constexpr wchar_t kPrecisionParentChangedDuringValidation[]=
    L"BLOCKED: Studio context or file plan changed during source validation; reopen Precision CUE.";

template <typename Verify, typename Observe>
std::wstring precision_cue_validate_captured_source(
    const NativeWorkflowAuditFence& fence,const PreviewEntry& entry,
    Verify&& verify,Observe&& observe) {
    if(!fence.current()) return kPrecisionParentChangedDuringValidation;
    try { verify(); }
    catch (...) {
        return L"BLOCKED: selected physical MP3 snapshot could not be verified; refresh and reopen Precision CUE.";
    }
    if(!fence.current()) return kPrecisionParentChangedDuringValidation;
    const auto blocker=precision_cue_recheck_source_blocker(entry,
        std::forward<Observe>(observe));
    if(!fence.current()) return kPrecisionParentChangedDuringValidation;
    return blocker;
}

// A native selection/decision callback must never let an unexpected SDK or
// owner-data exception escape into Precision CUE's review/dispatch path.
template <typename Check>
std::wstring precision_cue_review_callback_blocker(Check&& check) {
    try { return check(); }
    catch (...) {
        return L"BLOCKED: Studio selection or file plan could not be rechecked; refresh and reopen Precision CUE.";
    }
}

// Compare the original marked physical IDs AND SDK handles, not just the
// selection count. The child review and the native HWND regression share this
// predicate so a same-count replacement cannot reuse an earlier approval.
std::wstring precision_cue_marked_identity_blocker(
    const PreviewState& state,
    const std::vector<std::size_t>& captured_ids,
    const metadb_handle_list& captured_handles) {
    // The existing child may be revisited from Review or File plan. Require
    // the same marked identities, not the Find page's presentation mode.
    const auto current_ids=marked_precision_cue_sources(state,false);
    if(current_ids!=captured_ids ||
       current_ids.size()!=captured_handles.get_count())
        return L"BLOCKED: marked physical selection changed; reopen Precision CUE.";
    for(std::size_t i=0;i<current_ids.size();++i) {
        if(state.entries.at(current_ids[i]).handle!=captured_handles[i])
            return L"BLOCKED: marked physical selection changed; reopen Precision CUE.";
    }
    return {};
}

void require_precision_cue_entry_review(const std::wstring& blocker) {
    if (!blocker.empty())
        throw std::invalid_argument(
            "Unified review/file/CUE decision blocks Precision CUE: "+
            to_utf8(blocker));
}

void apply_to_rows(HWND dialog, PreviewState& state, NativeRoutePreviewScope scope) {
    if(!native_route_preview_snapshot_ready(
           state.stale,state.refreshing,TabCtrl_GetCurSel(state.tabs)))
        throw std::invalid_argument("File locations requires a fresh source snapshot.");
    const auto initial_decision=current_unified_preview_decision(
        state,state.entries.size());
    if(!initial_decision.preview_allowed)
        throw std::invalid_argument("Unified review/file/CUE decision blocks preview: "+to_utf8(initial_decision.reason));
    const NativeWorkflowAuditFence preparation(state);
    const auto require_route_current=[&] {
        if(!preparation.current()) throw std::runtime_error("File routing changed during preparation. Retry.");
    };
    require_route_current();
    verify_rules_snapshot(state.captured_rules);
    const auto choice=read_choice(dialog);
    const auto action=read_file_action(dialog);
    const auto selected_rows=[&]() {
        std::vector<std::size_t> rows;
        if(scope==NativeRoutePreviewScope::Selected) {
            int row=-1;
            while((row=ListView_GetNextItem(state.list,row,LVNI_SELECTED))>=0)
                rows.push_back(static_cast<std::size_t>(row));
        }
        return rows;
    };
    const auto selected=native_route_preview_source_ids(
        scope,state.entries.size(),state.view_order,selected_rows());
    require_route_current();
    const auto selection_decision=current_unified_preview_decision(
        state,selected.size());
    if(!selection_decision.preview_allowed)
        throw std::invalid_argument("Unified review/file/CUE selection blocked: "+to_utf8(selection_decision.reason));
    revalidate_workspace(state,true);
    if(state.retired) return;
    if(state.stale) throw std::runtime_error("Source changed; refresh preview.");
    require_route_current();
    const auto scoped_online_source=[&] {
        return state.online_field_snapshot.has_value() && !state.online_included_fields.empty() &&
            std::find(selected.begin(),selected.end(),state.online_edition_source)!=selected.end();
    };
    const bool online_source_scoped=scoped_online_source();
    const auto online_source=state.online_edition_source;
    const auto online_version=state.online_context_version.current();
    const auto online_selection=online_source_scoped ? state.online_included_fields : std::vector<std::size_t>{};
    const auto online_targets=online_source_scoped ? state.online_date_targets : std::map<std::size_t,std::string>{};
    const auto online_capture=online_source_scoped ? state.online_field_snapshot :
        std::optional<djmeta::online::OnlineFieldReviewSnapshot>{};
    // A modal can run a newer single-source route/Undo on the UI thread.
    // Freeze the exact scoped routing state, independently of metadata and
    // picker text. Own strings/handles; never retain references into rows.
    const auto generation=state.workspace_generation;
    const auto route_preimage=[](const PreviewEntry& row) {
        return std::make_tuple(row.handle,row.input_fingerprint,
            row.input.source_path,row.input.physical_id,
            row.observed_physical_key,row.observed_source_guard,
            row.input.profile,row.input.destination_root,row.route_expression,
            row.input.raw_relative_path,row.file_action,row.file_action_explicitly_staged);
    };
    std::map<std::size_t,decltype(route_preimage(state.entries.front()))> route_preimages;
    for(const auto source:selected) route_preimages.emplace(source,route_preimage(state.entries.at(source)));
    std::map<std::size_t,PreviewEntry> candidate;
    std::optional<std::pair<std::string,std::string>> refreshed_joint_route;
    TitleformatBatchEvaluator formatter;
    for(auto index:selected) {
        const auto old=state.entries.at(index);
        verify_snapshot(old);
        require_route_current();
        PreviewEntry next=old;
        next.file_action=action;
        next.file_action_explicitly_staged=true;
        next.input.profile=choice.display_name;
        next.input.destination_root=choice.destination_root;
        next.route_expression=choice.titleformat_expression;
        next.input.raw_relative_path.clear();
        if(next.input.physical_source_qualified) {
            const auto current=next.handle->get_info_ref();
            require_route_current();
            // The in-memory local-only staged document deliberately omits
            // separately accepted online edition fields. File locations
            // must use their JOINT, independently verified postimage for
            // this exact source rather than silently naming from local tags.
            auto route_postimage=next.staged;
            if(native_recheck_preserved_online_selection(
                   state.online_field_snapshot.has_value(),
                   state.online_edition_source,index,
                   state.online_included_fields.size())) {
                const auto original=metadata_from_file_info(current->info());
                const auto latest=probe_host_file_readonly(next.input.source_path);
                require_route_current();
                if(latest.state!=HostFileState::ExistingFile ||
                   latest.host_physical_key!=next.observed_physical_key ||
                   latest.source_guard!=next.observed_source_guard)
                    throw std::runtime_error(
                        "Physical source changed before combined File locations preview.");
                const djmeta::PhysicalTagSourceSnapshot physical{
                    next.input.physical_source_qualified,
                    next.handle->get_subsong_index()!=0,
                    next.observed_physical_key,next.observed_source_guard,
                    original
                };
                djmeta::online::require_online_field_policy(*state.online_field_snapshot,
                    state.online_included_fields,state.online_date_targets,state.provider_preferences);
                const auto joint=native_verified_joint_route_postimage(
                    physical,original,latest.host_physical_key,
                    latest.source_guard,state.analyses.at(index),
                    state.analyses.at(index).ruleset_revision,
                    state.review_decisions.at(index),
                    *state.online_field_snapshot,
                    state.online_included_fields,state.online_date_targets);
                if(!joint.physical.eligible)
                    throw std::invalid_argument(
                        "Conflicting accepted online/local fields prevent File locations preview: "+
                        joint.rejection);
                route_postimage=joint.physical.planned;
            }
            // Never bake provider-derived spelling into the persistent
            // local row or its Undo. Reset/Ignore/context invalidation retire
            // the separate online overlay; they must expose local names.
            next.input.raw_relative_path=formatter.evaluate(
                next.handle->get_location(),current->info(),next.staged,
                choice.titleformat_expression);
            require_route_current();
            if(index==state.online_edition_source &&
               online_source_scoped) {
                const auto original=metadata_from_file_info(current->info());
                const auto before=formatter.evaluate(
                    next.handle->get_location(),current->info(),original,
                    choice.titleformat_expression);
                const auto after=route_postimage==next.staged ? next.input.raw_relative_path : formatter.evaluate(
                    next.handle->get_location(),current->info(),route_postimage,
                    choice.titleformat_expression);
                if(before.size()<=2048 && after.size()<=2048 &&
                   djmeta::raw_relative_path_lexically_safe(before) &&
                   djmeta::raw_relative_path_lexically_safe(after))
                    refreshed_joint_route=std::make_pair(before,after);
            }
        }
        require_route_current();
        // An explicitly rebuilt online overlay can change while the local
        // row remains identical (e.g. after editing the search context).
        const bool overlay_changed=index==online_source && online_source_scoped &&
            (state.online_raw_route_valid!=refreshed_joint_route.has_value() ||
             (refreshed_joint_route &&
              (state.online_raw_route_before!=refreshed_joint_route->first ||
               state.online_raw_route_after!=refreshed_joint_route->second)));
        if(!overlay_changed && next.file_action==old.file_action &&
           next.file_action_explicitly_staged==old.file_action_explicitly_staged &&
           next.input.profile==old.input.profile &&
           next.input.destination_root==old.input.destination_root &&
           next.route_expression==old.route_expression &&
           next.input.raw_relative_path==old.input.raw_relative_path)
            continue; // exact no-op: keep target evidence, undo and history
        reset_raw_target_observation(next);
        next.input.filesystem_target_checked=false;
        next.input.cue_dependencies_checked=false;
        candidate.emplace(index,std::move(next));
    }
    verify_rules_snapshot(state.captured_rules);
    require_route_current();
    if(candidate.empty()) {
        SetDlgItemTextW(dialog,IDC_BATCH_HINT,
            L"Identical route preview. No history, undo or file writes.");
        return;
    }
    const auto route_review_targets=[&] {
        auto targets=djmeta::visible_review_proposal_targets(state.analyses,selected);
        std::sort(targets.begin(),targets.end());
        return targets;
    };
    const auto captured_review_targets=route_review_targets();
    const auto review_preimage=djmeta::capture_review_decision_preimage(
        captured_review_targets,state.review_decisions);
    // Single-source previews are read-only and need no redundant modal
    // consent. Multi-source actions always disclose their exact scope.
    if(selected.size()>1) {
        const wchar_t* name=scope==NativeRoutePreviewScope::Visible
            ? L"VISIBLE filtered queue (hidden rows excluded)"
            : scope==NativeRoutePreviewScope::All
            ? L"ALL captured tracks (including hidden rows)"
            : L"selected visible rows";
        const std::wstring scope_confirmation=std::wstring(L"Preview routing for ")+name+
            L"?\n\nSources: "+std::to_wstring(selected.size())+
            L"\nChosen file action: "+from_utf8(djmeta::file_action_label(action))+
            L" (read-only intent)"+
            L"\nChanged routes/intents: "+std::to_wstring(candidate.size())+
            L"\nExact no-ops: "+std::to_wstring(selected.size()-candidate.size())+
            L"\n\nOnly in-memory RAW paths and operation intentions change. Final foobar File Operations "
            L"destinations, CUE references and overwrites remain UNQUALIFIED. "
            L"No music files or tags are written.";
        if(MessageBoxW(dialog,scope_confirmation.c_str(),L"Confirm route preview scope",
                       MB_YESNO|MB_ICONQUESTION|MB_DEFBUTTON2)!=IDYES)
            return;
    }
    if(!IsWindow(dialog) || g_workspace!=dialog ||
       generation!=g_workspace_generation ||
       GetWindowLongPtrW(dialog,GWLP_USERDATA)!=
           reinterpret_cast<LONG_PTR>(&state) ||
       TabCtrl_GetCurSel(state.tabs)!=2) return;
    // Preserve the scoped modal checks below: an unrelated online query
    // revision alone does not supersede a purely local route.
    const NativeWorkflowAuditFence confirmation(state);
    revalidate_workspace(state,true);
    if(state.retired) return;
    const auto confirmed_decision=current_unified_preview_decision(state,selected.size());
    if(!confirmed_decision.preview_allowed)
        throw std::runtime_error("Unified review/file/CUE decision changed during confirmation: "+
                                 to_utf8(confirmed_decision.reason));
    const auto now=read_choice(dialog);
    if(now.display_name!=choice.display_name ||
       now.destination_root!=choice.destination_root ||
       now.titleformat_expression!=choice.titleformat_expression ||
       read_file_action(dialog)!=action ||
       native_route_preview_source_ids(
           scope,state.entries.size(),state.view_order,selected_rows())!=selected)
        throw std::runtime_error("Route scope or settings changed during confirmation.");
    if(scoped_online_source()!=online_source_scoped ||
       (online_source_scoped && (state.online_edition_source!=online_source ||
        state.online_context_version.current()!=online_version ||
        state.online_included_fields!=online_selection || state.online_date_targets!=online_targets ||
        !state.online_field_snapshot ||
        !djmeta::online::same_online_field_review_snapshot(*online_capture,*state.online_field_snapshot))))
        throw std::runtime_error("Online metadata selection changed during route confirmation. Retry.");
    if(!djmeta::review_decision_preimage_matches(review_preimage,route_review_targets(),state.review_decisions))
        throw std::runtime_error("Metadata review changed during route confirmation. Retry.");
    for(const auto& [source,before]:route_preimages)
        if(source>=state.entries.size() || route_preimage(state.entries[source])!=before)
            throw std::runtime_error("File routing changed during route confirmation. Retry.");
    for(const auto& [index,next]:candidate)
        if(state.entries.at(index).staged!=next.staged)
            throw std::runtime_error("Staged metadata changed during route confirmation. Retry.");
    verify_rules_snapshot(state.captured_rules);
    if(!confirmation.current() || state.workflow_revision!=preparation.revision)
        throw std::runtime_error("File routing changed during route confirmation. Retry.");
    const auto changed=candidate.size();
    const auto single=changed==1 ? candidate.begin()->first
        : static_cast<std::size_t>(-1);
    ++state.workflow_revision;
    for(auto& [index,next]:candidate) {
        using std::swap;
        swap(state.entries[index],next);
    }
    if(candidate.size()<=kMaxPreviewUndoSources) {
        PreviewUndoFrame frame;
        frame.kind=PreviewUndoFrame::Kind::Route;
        frame.previous_entries=std::move(candidate);
        frame.previous_choice=state.current_choice;
        state.last_preview_undo=std::move(frame);
    } else state.last_preview_undo.reset();
    state.current_choice=choice;
    // Preserve the independently verified joint raw route for update_table().
    // Clearing it here hid same-target collisions from the complete batch.
    if(online_source_scoped) {
        state.online_raw_route_valid=refreshed_joint_route.has_value();
        state.online_raw_route_before=refreshed_joint_route
            ? std::move(refreshed_joint_route->first):std::string{};
        state.online_raw_route_after=refreshed_joint_route
            ? std::move(refreshed_joint_route->second):std::string{};
    }
    state.online_raw_target_observation.reset();
    update_table(state); // collision scan always covers the entire batch
    if(state.retired) return;
    EnableWindow(GetDlgItem(dialog,IDC_BATCH_UNDO),
                 state.last_preview_undo ? TRUE : FALSE);
    record_preview_history(state,PreviewHistoryKind::Route,
        changed,changed,scope==NativeRoutePreviewScope::Visible ? 3u :
        scope==NativeRoutePreviewScope::All ? 2u : 1u,single);
    const std::wstring status=L"Read-only route preview: "+
        std::to_wstring(changed)+L" changed of "+
        std::to_wstring(selected.size())+
        L" scoped tracks. Full-batch collision checks retained; "
        L"final FileOps/CUE not qualified. No writes.";
    set_joint_preview_hint(state,status);
}

void undo_last_preview_action(HWND dialog, PreviewState& state) {
    if(!state.last_preview_undo || state.show_candidate)
        throw std::invalid_argument("No local preview change is available to undo.");
    // Undo is a reversible in-memory view action, not a source writer.
    // The command dispatcher also performs full source/physical checks.
    const NativeWorkflowAuditFence fence(state);
    const auto require_undo_current=[&] {
        if(!fence.current()) throw std::invalid_argument("Undo context changed during validation; retry.");
    };
    require_undo_current();
    for(std::size_t source=0;source<state.entries.size();++source) {
        verify_snapshot(state.entries[source]);
#ifdef MMS_DIALOG_DISPATCH_QA
        if(g_qa_rebuild_during_undo_check) {
            g_qa_rebuild_during_undo_check=false;
            SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(IDC_BATCH_LOCATION_FILTER,CBN_SELCHANGE),
                reinterpret_cast<LPARAM>(GetDlgItem(dialog,IDC_BATCH_LOCATION_FILTER)));
        }
#endif
        require_undo_current();
    }
    verify_rules_snapshot(state.captured_rules);
    require_undo_current();
    const auto& saved=*state.last_preview_undo;
    if(saved.previous_entries.empty() ||
       saved.previous_entries.size()>kMaxPreviewUndoSources)
        throw std::invalid_argument("Preview undo snapshot is invalid.");
    for(const auto& [index, before]:saved.previous_entries) {
        if(index>=state.entries.size() ||
           before.input.source_path!=state.entries[index].input.source_path ||
           before.input_fingerprint!=state.entries[index].input_fingerprint)
            throw std::invalid_argument("Preview undo source identity is stale.");
        if(saved.kind==PreviewUndoFrame::Kind::Review &&
           (index>=state.review_decisions.size() ||
            !saved.previous_decisions.contains(index) ||
            saved.previous_decisions.at(index).size()!=
                state.review_decisions[index].size()))
            throw std::invalid_argument("Preview undo decisions are stale.");
    }
    ++state.workflow_revision;
    auto rollback=std::move(*state.last_preview_undo);
    state.last_preview_undo.reset();
    const bool review=rollback.kind==PreviewUndoFrame::Kind::Review;
    std::set<std::size_t> affected;
    for(auto& [index, previous]:rollback.previous_entries) {
        using std::swap;
        swap(state.entries[index],previous);
        // A restored older preview is NOT fresh evidence for an existing
        // destination, CUE dependency or overwrite. Keep the user's raw
        // route and choices, but force all external target checks to be
        // repeated before any later approval or operation.
        reset_raw_target_observation(state.entries[index]);
        state.entries[index].input.cue_dependencies_checked=false;
        affected.insert(index);
        if(review)
            swap(state.review_decisions[index],
                 rollback.previous_decisions.at(index));
    }
    // Undo can restore a different local TITLE, GENRE, DATE or route.
    // Keep the verified online fields, but never retain a previous filename.
    state.online_raw_route_valid=false;
    state.online_raw_route_before.clear();
    state.online_raw_route_after.clear();
    state.online_raw_target_observation.reset();
    if(!review) {
        state.current_choice=std::move(rollback.previous_choice);
        // Undo replaces the picker context. A previous explicit template
        // selection must never become the target of an unrelated new name.
        state.selected_route_template.reset();
        EnableWindow(GetDlgItem(dialog,IDC_BATCH_PROFILE_RENAME),FALSE);
        SetDlgItemTextW(dialog,IDC_BATCH_PROFILE_PICKER,
                        from_utf8(state.current_choice.display_name).c_str());
        SetDlgItemTextW(dialog,IDC_BATCH_DESTINATION,
                        from_utf8(state.current_choice.destination_root).c_str());
        SetDlgItemTextW(dialog,IDC_BATCH_PATTERN,
                        from_utf8(state.current_choice.titleformat_expression).c_str());
    } else {
        update_pending_review_summaries(state,affected);
    }

    EnableWindow(GetDlgItem(dialog,IDC_BATCH_UNDO),FALSE);
    update_table(state);
    if(review) update_master_table(state);
    // Route Undo is also available from Review. Refresh its visible joint
    // decision even when the rollback did not change metadata proposals.
    if(state.show_metadata) update_metadata_table(state);
    record_preview_history(state,review?PreviewHistoryKind::UndoReview:
        PreviewHistoryKind::UndoRoute,affected.size(),affected.size(),0,
        affected.size()==1 ? *affected.begin() : static_cast<std::size_t>(-1));
}

// User-initiated inspection of RAW, unsanitized candidate paths only. No
// host File Operations resolution, no write/overwrite approval, no CUE gate.
// Scope deliberately follows selected underlying row IDs after sorting.
// One deliberate, bounded read-only FILE reference inventory for the
// selected external CUE. This is independent of target routing and never
// sets filesystem_target_checked or cue_dependencies_checked; real File
// Operations path sanitation and write safety are NOT certified here.
// Check the complete literal destination graph, using actual foobar
// filesystem mapping and native parent identity. This is intentionally NOT
// the built-in File Operations sanitizer or an execution/overwrite gate.

// Owned value-only context for the target graph. Capture on the UI thread;
// the graph itself must never retain PreviewState, metadb handles or HWNDs.
struct CueDestinationGraphContext {
    std::size_t batch_size=0;
    std::set<std::string> source_keys;
    std::string root,raw_name;
    djmeta::FileAction action=djmeta::FileAction::None;
    bool carrier_staged=false,carrier_physical=false,carrier_guarded=false;
    bool carrier_pending=false,carrier_collision=true;
    bool operator==(const CueDestinationGraphContext&) const=default;
};

CueDestinationGraphContext capture_cue_destination_graph_context(
    const PreviewState& state,const PreviewEntry& carrier) {
    CueDestinationGraphContext result;
    result.batch_size=state.entries.size();
    for(const auto& entry:state.entries)
        if(!entry.observed_physical_key.empty())
            result.source_keys.insert(entry.observed_physical_key);
    result.root=carrier.input.destination_root;
    result.raw_name=carrier.input.raw_relative_path;
    result.action=carrier.file_action;
    result.carrier_staged=carrier.file_action_explicitly_staged;
    result.carrier_physical=carrier.input.physical_source_qualified;
    result.carrier_guarded=!carrier.observed_physical_key.empty() &&
        !carrier.observed_source_guard.empty();
    result.carrier_pending=carrier.input.semantic_proposals_pending;
    result.carrier_collision=state.selected_track_index>=state.table.rows.size() ||
        state.table.rows[state.selected_track_index].has_raw_target_collision;
    return result;
}

std::string inspect_literal_cue_destination_graph(
    const CueDestinationGraphContext& graph,
    const djmeta::CueRawRouteImpact& impact,
    const djmeta::CueSidecarRawImpact& sidecar,
    const djmeta::CueRawReferencePreview& literal,
    LiteralDestinationPass& observations) {
    observations.check_cancelled();
    if(!literal.rewrite.eligible)
        return "CUE_RAW_TARGET_NOT_PREVIEWED";
    if(literal.references.size()!=impact.references.size() ||
       literal.references.empty() || literal.references.size()>128 ||
       !sidecar.raw_only_candidate || sidecar.raw_candidate.empty())
        return "CUE_RAW_TARGET_GRAPH_UNQUALIFIED";
    using Observation=LiteralDestinationObservation;
    const auto& root=graph.root;
    const auto observe=[&](const std::string& path) {
        return &observations.observe(path,root);
    };
    const auto normalized=[](const HostDestinationParentChain& chain) {
        return std::filesystem::path(chain.native_target).lexically_normal().native();
    };
    std::vector<const Observation*> direct,linked;
    direct.reserve(literal.references.size()+1);
    linked.reserve(literal.references.size());
    direct.push_back(observe(sidecar.raw_candidate));
    for(std::size_t i=0;i<literal.references.size();++i) {
        const auto& reference=literal.references[i];
        const auto& route=impact.references[i];
        if(reference.reference_index!=i || route.reference_index!=i ||
           route.selected_source_row>=graph.batch_size || route.raw_candidate.empty())
            return "CUE_RAW_TARGET_GRAPH_UNQUALIFIED";
        const auto sibling=djmeta::preview_cue_sibling_locator(
            sidecar.raw_candidate,reference.proposed_filename);
        if(!sibling.eligible)
            return "CUE_RAW_TARGET_REFERENCE_UNQUALIFIED";
        direct.push_back(observe(route.raw_candidate));
        linked.push_back(observe(sibling.source_candidate));
    }
    const auto qualified=[](const Observation* item) { return item && item->qualified(); };
    // Never present a partially observed graph as a complete target result.
    if(!std::all_of(direct.begin(),direct.end(),qualified) ||
       !std::all_of(linked.begin(),linked.end(),qualified))
        return "CUE_RAW_TARGET_HOST_UNQUALIFIED";
    bool existing=false,source_alias=false,collision=false;
    for(std::size_t i=0;i<direct.size();++i) {
        observations.check_cancelled();
        const auto& item=*direct[i];
        if(item.parents.destination_root_physical_key!=
               direct.front()->parents.destination_root_physical_key ||
           item.parents.destination_root_guard!=
               direct.front()->parents.destination_root_guard)
            return "CUE_RAW_TARGET_HOST_UNQUALIFIED";
        if(i>0) {
            const auto& reference=*linked[i-1];
            // Exact native spelling after host mapping, not a basename
            // match or assumed case equivalence. Identical literal pairs
            // reuse first-pass evidence; different spellings must agree.
            if(normalized(item.parents)!=normalized(reference.parents) ||
               !stable_raw_target_observation(item.file,reference.file) ||
               !stable_raw_destination_parent_chain(item.parents,reference.parents))
                return "CUE_RAW_TARGET_REFERENCE_UNQUALIFIED";
        }
        for(std::size_t j=0;j<i;++j)
            if(literal_destinations_may_alias(item,*direct[j])) collision=true;
        if(item.file.state==HostFileState::ExistingFile) {
            existing=true;
            if(graph.source_keys.count(item.file.host_physical_key))source_alias=true;
        }
    }
    // Provisional result only: the caller must finish the shared second
    // pass after all policy graphs have contributed their observations.
    observations.check_cancelled();
    if(collision)return "CUE_RAW_TARGET_COLLISION";
    if(source_alias)return "CUE_RAW_TARGET_SOURCE_ALIAS";
    if(existing)return "CUE_RAW_TARGET_EXISTS";
    return "CUE_RAW_TARGET_ALL_MISSING_STABLE";
}

// Hypothetical complete CUE graph per SDK leaf policy. The original
// RAW graph remains authoritative for the queue and every approval hold.
// Only the exact source-linked rows are projected; never infer a FILE
// source, change a parent/root, add an extension or relax an action gate.
struct SdkCuePolicyReview {
    std::string code="CUE_SDK_GRAPH_UNQUALIFIED";
    std::string target_code="CUE_RAW_TARGET_NOT_PREVIEWED";
    std::vector<std::string> names;
    std::vector<djmeta::CueReferenceRename> references;
    bool eligible=false;
    bool reused=false;
};

std::array<SdkCuePolicyReview,2> preview_sdk_cue_policy_graphs(
    const CueDestinationGraphContext& graph,
    std::string_view bytes,
    const std::vector<djmeta::CueObservedFileSource>& files,
    const djmeta::CuePhysicalSelectionAudit& matched,
    const std::vector<djmeta::CueRawRouteTrack>& tracks,
    const std::vector<bool>& explicitly_staged,
    const djmeta::CueRawReferencePreview& raw_literal,
    const std::string& raw_target_code,
    LiteralDestinationPass& observations) {
    observations.check_cancelled();
    std::array<SdkCuePolicyReview,2> result;
    if(!matched.eligible || files.empty() || files.size()>128 ||
       matched.file_to_selected_row.size()!=files.size() ||
       matched.unselected_files!=0 || tracks.size()>100000 ||
       explicitly_staged.size()!=tracks.size() ||
       !graph.carrier_staged || !graph.carrier_physical ||
       !graph.carrier_guarded || graph.carrier_pending || graph.carrier_collision ||
       (graph.action!=djmeta::FileAction::Move &&
        graph.action!=djmeta::FileAction::Copy))
        return result;
    std::vector<std::string> raw_names{graph.raw_name};
    std::set<std::size_t> ids;
    for(const auto id:matched.file_to_selected_row) {
        if(id>=tracks.size() || !ids.insert(id).second ||
           !explicitly_staged[id] || !tracks[id].qualified_physical ||
           tracks[id].pending_metadata_review || tracks[id].raw_batch_collision ||
           tracks[id].file_action!=graph.action ||
           tracks[id].destination_root!=graph.root)
            return result;
        raw_names.push_back(tracks[id].raw_relative_path);
    }
    const auto project=[](std::string_view raw,std::size_t policy) {
        const auto v=sdk_filename_variants(raw);
        if(!v.valid_input) return std::string{};
        const auto& leaf=policy==0?v.classic:v.modern;
        if(!sdk_variant_leaf_safe(leaf)) return std::string{};
        const auto relative=v.parent+leaf;
        return djmeta::raw_relative_path_lexically_safe(relative)?relative:std::string{};
    };
    for(std::size_t policy=0;policy<result.size();++policy) {
        observations.check_cancelled();
        auto& current=result[policy];
        for(const auto& raw:raw_names) current.names.push_back(project(raw,policy));
        if(std::any_of(current.names.begin(),current.names.end(),
                       [](const std::string& name){return name.empty();})) {
            current.code="CUE_SDK_NAME_UNQUALIFIED";
            continue;
        }
        // Identical complete graphs reuse the observation and byte-preview
        // result from this very inspection, never an older queue receipt.
        if(current.names==raw_names) {
            current.code=raw_literal.code;
            current.target_code=raw_target_code;
            current.references=raw_literal.references;
            current.eligible=raw_literal.rewrite.eligible;
            current.reused=true;
            continue;
        }
        if(policy==1 && current.names==result[0].names) {
            current=result[0];
            current.reused=true;
            continue;
        }
        auto projected=tracks;
        for(std::size_t i=0;i<matched.file_to_selected_row.size();++i)
            projected[matched.file_to_selected_row[i]].raw_relative_path=current.names[i+1];
        const auto impact=djmeta::inspect_cue_raw_route_impact(files,matched,projected);
        const auto sidecar=djmeta::inspect_cue_sidecar_raw_action(
            impact,graph.action,true,true,false,false,
            graph.root,current.names.front());
        const auto literal=djmeta::preview_raw_cue_references(
            bytes,impact,sidecar,projected,explicitly_staged,graph.action,
            graph.root,current.names.front());
        current.code=literal.code;
        current.eligible=literal.rewrite.eligible;
        current.references=literal.references;
        current.target_code=inspect_literal_cue_destination_graph(
            graph,impact,sidecar,literal,observations);
    }
    observations.check_cancelled();
    return result;
}

void append_sdk_cue_policy_review(
    const std::array<SdkCuePolicyReview,2>& policies,
    std::vector<djmeta::online::FieldReviewRow>& rows) {
    for(std::size_t p=0;p<policies.size();++p) {
        const auto& review=policies[p];
        const std::string policy=p==0?"classic":"modern";
        const auto append=[&](std::string field,std::string id,
                              std::vector<std::string> original,std::string value) {
            if(rows.size()>=10000)
                throw std::invalid_argument("CUE SDK policy review display limit reached.");
            djmeta::online::FieldReviewRow row;
            row.field=std::move(field);
            row.original_values=std::move(original);
            row.candidate.field="Hypothetical SDK "+policy+" graph (NOT FINAL FILEOPS)";
            row.candidate.provider="Local foobar SDK and CUE byte preview (read-only)";
            row.candidate.scope=djmeta::online::EvidenceScope::Edition;
            row.candidate.source_id=std::move(id);
            row.candidate.values={std::move(value)};
            row.state=djmeta::online::FieldReviewState::Blocked;
            row.reason="cue_sdk_policy_advisory_only";
            rows.push_back(std::move(row));
        };
        append("CUE / SDK "+policy+" target graph","cue-sdk-"+policy+"-summary",{},
            review.code+"; "+review.target_code+
            (review.reused?"; reused identical current graph.":"; separate hypothetical graph.")+
            " No final FileOps, full-batch collision or CUE approval.");
        for(const auto& ref:review.references)
            append("FILE #"+std::to_string(ref.reference_index+1)+" / SDK "+policy+" reference",
                "cue-sdk-"+policy+"-reference:"+std::to_string(ref.reference_index+1),
                {ref.expected_filename},ref.proposed_filename);
    }
}

// All worker inputs are values. No metadb_handle, HWND or PreviewState
// survives into the SDK background task. The UI separately owns the job ID.
struct ExternalCueTargetWork {
    std::size_t source_index=0,plan_epoch=0;
    std::vector<djmeta::CueQueuePlanRow> plan;
    std::string source_path,raw_cue_bytes;
    CueDestinationGraphContext graph;
    HostFileObservation original;
    std::map<std::string,HostFileObservation> probes;
    std::map<std::string,HostDestinationParentChain> parent_probes;
    std::vector<djmeta::CueObservedFileSource> file_sources;
    djmeta::CuePhysicalSelectionAudit matched;
    std::vector<djmeta::CueRawRouteTrack> route_tracks;
    std::vector<bool> explicitly_staged;
    djmeta::CueRawRouteImpact impact;
    djmeta::CueSidecarRawImpact sidecar;
    djmeta::CueRawReferencePreview literal;
    std::vector<djmeta::online::FieldReviewRow> rows;
};
struct ExternalCueTargetResult {
    std::string target_code;
    std::array<SdkCuePolicyReview,2> sdk_policies;
};

void recheck_external_cue_file_dependencies(
    const std::map<std::string,HostFileObservation>& probes,
    const std::map<std::string,HostDestinationParentChain>& parent_probes,
    const std::string& source_path) {
        // Every second (and later) file probe is immediately preceded by
        // the corresponding independent parent witness, not a bulk file
        // scan through an ancestor that may already have become unsafe.
        for(const auto& [candidate_path,earlier]:parent_probes) {
            const auto latest=probe_raw_destination_parent_chain_readonly(
                candidate_path,
                // The exact CUE parent is derived from the inspected carrier,
                // never from a destination FileOps profile.
                source_path.substr(
                    0,source_path.find_last_of("/\\")+1));
            if(!stable_raw_destination_parent_chain(earlier,latest))
                throw std::runtime_error(
                    "External CUE FILE parent directory or junction changed during inspection.");
            const auto observed=probes.find(candidate_path);
            if(observed==probes.end()) continue;
            const auto file_latest=probe_host_file_readonly(candidate_path);
            if(!stable_raw_target_observation(observed->second,file_latest))
                throw std::runtime_error(
                    "External CUE FILE dependency changed during read-only inspection. Refresh snapshot.");
        }
}
ExternalCueTargetWork prepare_external_cue_target_work(
    PreviewState& state, const PreviewEntry& entry,
    const djmeta::CueMetadataInventory& inventory,
    std::vector<djmeta::online::FieldReviewRow> rows,
    std::string_view raw_cue_bytes) {
    if (!is_external_cue_locator(entry.input.source_path))
        throw std::invalid_argument("External CUE target work requires a CUE carrier.");
    const auto original = probe_host_file_readonly(entry.input.source_path);
    if (original.state != HostFileState::ExistingFile ||
        original.source_guard.empty() ||
        original.source_guard != entry.observed_source_guard ||
        original.host_physical_key != entry.observed_physical_key)
        throw std::runtime_error(
            "External CUE physical source changed before FILE-reference inspection.");
    constexpr std::size_t maximum_probes=128;
    std::map<std::string, HostFileObservation> probes;
    std::map<std::string, HostDestinationParentChain> parent_probes;
    std::set<std::string> observed_ids;
    std::vector<djmeta::CueObservedFileSource> file_sources;
    std::vector<std::size_t> appended_file_rows;
    file_sources.reserve((std::min)(inventory.files.size(),maximum_probes));
    auto append = [&](std::size_t index, std::string filename,
                      std::string result) {
        if (rows.size() >= 10000)
            throw std::invalid_argument("Too many original CUE rows to show source checks.");
        djmeta::online::FieldReviewRow row;
        row.field = "FILE #" + std::to_string(index+1) +
            " / Physical source preflight";
        row.original_values.push_back(std::move(filename));
        row.candidate.field = "Read-only FILE dependency (not an approved move)";
        row.candidate.provider = "Local filesystem (read-only)";
        row.candidate.scope = djmeta::online::EvidenceScope::Edition;
        row.candidate.source_id = "cue-file:" + std::to_string(index+1);
        row.candidate.values.push_back(std::move(result));
        row.state = djmeta::online::FieldReviewState::Blocked;
        row.reason = "cue_reference_preflight_only";
        appended_file_rows.push_back(rows.size());
        rows.push_back(std::move(row));
    };
    for (std::size_t i=0;i<inventory.files.size();++i) {
        const auto& item=inventory.files[i];
        if (i>=maximum_probes) {
            if (i==maximum_probes) {
                // Force shape rejection in the shared pure matcher. Never
                // claim full coverage from a truncated 128-FILE prefix.
                file_sources.push_back({i,{}, {},false});
                append(i,"(further FILE references)",
                       "NOT INSPECTED: over 128 FILE references; operation blocked");
            }
            break;
        }
        const auto candidate = djmeta::preview_cue_sibling_locator(
            entry.input.source_path,item.filename);
        if (!candidate.eligible) {
            file_sources.push_back({i,{}, {},false});
            append(i,item.filename,"NOT QUALIFIED: "+candidate.reason);
            continue;
        }
        const auto [parent_it,parent_inserted]=parent_probes.try_emplace(
            candidate.source_candidate);
        if(parent_inserted)
            parent_it->second=probe_raw_destination_parent_chain_readonly(
                candidate.source_candidate,candidate.source_parent);
        const auto& parents=parent_it->second;
        // Existing CUE directory must be the EXACT physically observed root
        // of the FILE reference. A nested junction, absent directory or
        // out-of-tree alias cannot become a qualified audio dependency.
        const bool parent_qualified=parents.qualified &&
            std::all_of(parents.ancestors.begin(),parents.ancestors.end(),
                [](const HostDestinationAncestor& a) {return a.existing;});
        if(!parent_qualified) {
            file_sources.push_back({i,{}, {},false});
            append(i,item.filename,"NOT QUALIFIED: "+
                (parents.qualified?std::string("CUE_FILE_PARENT_MISSING"):
                                   parents.rejection));
            continue;
        }
        const auto [it, inserted] = probes.try_emplace(
            candidate.source_candidate);
        if (inserted)
            it->second = probe_host_file_readonly(candidate.source_candidate);
        const auto& observed=it->second;
        file_sources.push_back({
            i,observed.host_physical_key,observed.source_guard,
            observed.state==HostFileState::ExistingFile,
            observed.canonical_path});
        if (observed.state == HostFileState::ExistingFile &&
            !observed.host_physical_key.empty() &&
            !observed.source_guard.empty()) {
            if (observed.host_physical_key == original.host_physical_key)
                append(i,item.filename,
                       "NOT QUALIFIED: FILE resolves to the CUE carrier itself");
            else if (!observed_ids.insert(observed.host_physical_key).second)
                append(i,item.filename,
                       "ALIAS: physical audio already referenced; operation unqualified");
            else
                append(i,item.filename,
                       "PRESENT: independently observed physical file; read-only");
        } else if (observed.state==HostFileState::Missing) {
            append(i,item.filename,"MISSING: CUE FILE source absent");
        } else {
            append(i,item.filename,
                   "NOT QUALIFIED: source identity or filesystem unsupported");
        }
    }
    // The inventory can involve many FILE entries and slow network storage.
    // Before publishing any PRESENT/MISSING/ALIAS labels, re-observe EVERY
    // distinct physical reference. A CUE could remain byte-identical while
    // one of its audio dependencies is replaced, created or modified.
    // A stale or unsupported re-probe invalidates the entire preview.
    recheck_external_cue_file_dependencies(probes,parent_probes,entry.input.source_path);
    const auto current = probe_host_file_readonly(entry.input.source_path);
    if (current.state != HostFileState::ExistingFile ||
        current.host_physical_key != original.host_physical_key ||
        current.source_guard != original.source_guard)
        throw std::runtime_error(
            "External CUE changed during FILE-reference inspection.");

    // Match physical FILE source identities against ALL separately selected
    // top-level audio files, independent of how foobar displays/sorts rows.
    // Selected source IDs are never inferred from raw FILE names. Unsupported
    // virtual and ambiguous audio selections MUST be reported as blocked.
    std::vector<djmeta::CueSelectedPhysicalSource> selected_audio;
    selected_audio.reserve(state.entries.size());
    for(std::size_t index=0;index<state.entries.size();++index) {
        const auto& selected=state.entries[index];
        if(is_external_cue_locator(selected.input.source_path) ||
           selected.handle->get_subsong_index()!=0)
            continue;
        selected_audio.push_back({index,
            selected.observed_physical_key,selected.observed_source_guard,
            selected.input.physical_source_qualified});
    }
    const auto matched=djmeta::audit_cue_physical_selection(
        original.host_physical_key,file_sources,selected_audio);

    // Recheck the matching selected native file_info metadata snapshot after
    // slow host FILE observations. A matching physical file ID but changed
    // metadata/guard must never impersonate a selected review source.
    for(const auto index:matched.file_to_selected_row)
        if(index!=djmeta::cue_unselected_source_row) {
            const auto& selected=state.entries.at(index);
            verify_snapshot(selected);
            const auto live=probe_host_file_readonly(selected.input.source_path);
            if(live.state!=HostFileState::ExistingFile ||
               live.host_physical_key!=selected.observed_physical_key ||
               live.source_guard!=selected.observed_source_guard)
                throw std::runtime_error(
                    "Selected audio source changed during CUE FILE inspection.");
        }
    verify_rules_snapshot(state.captured_rules);

    // All presented rows are BLOCKED candidates, even when source identity
    // matches. The final foobar-sanitized destination and CUE relative FILE
    // postimage remain completely unchecked and cannot be approved here.
    if(matched.eligible &&
       matched.file_to_selected_row.size()==file_sources.size())
        for(std::size_t i=0;i<file_sources.size();++i) {
            const auto selected=matched.file_to_selected_row[i];
            if(selected!=djmeta::cue_unselected_source_row)
                rows.at(appended_file_rows[i]).candidate.values.front()+=
                    "; MATCHED selected physical audio row #"+
                    std::to_string(selected+1)+" (source only)";
        }
    // Show which *selected physical audio* a verified FILE depends on AND
    // what the currently staged Title Formatting would propose. This is a
    // user-visible impact assessment, not a new filename engine, and no RAW
    // spelling is ever promoted to a final foobar FileOps/CUE destination.
    std::vector<djmeta::CueRawRouteTrack> route_tracks(state.entries.size());
    std::vector<bool> explicitly_staged(state.entries.size(),false);
    for(std::size_t i=0;i<state.entries.size();++i) {
        const auto& source=state.entries[i];
        auto& target=route_tracks[i];
        target.host_physical_key=source.observed_physical_key;
        target.source_guard=source.observed_source_guard;
        target.file_action=source.file_action;
        explicitly_staged[i]=source.file_action_explicitly_staged;
        target.qualified_physical=source.input.physical_source_qualified &&
            source.handle->get_subsong_index()==0 &&
            !is_external_cue_locator(source.input.source_path);
        target.destination_root=source.input.destination_root;
        const bool online=native_recheck_preserved_online_selection(
            state.online_field_snapshot.has_value(),
            state.online_edition_source,i,state.online_included_fields.size());
        target.raw_relative_path=online
            ? (state.online_raw_route_valid ? state.online_raw_route_after
                                             : std::string{})
            : source.input.raw_relative_path;
        target.pending_metadata_review=source.input.semantic_proposals_pending ||
            (online && !state.online_raw_route_valid);
        if(i<state.table.rows.size())
            target.raw_batch_collision=state.table.rows[i].has_raw_target_collision;
    }
    const auto impact=djmeta::inspect_cue_raw_route_impact(
        file_sources,matched,route_tracks);
    std::size_t shown=0;
    for(const auto& route:impact.references) {
        if(shown>=appended_file_rows.size()) break;
        if(rows.size()>=10000)
            throw std::invalid_argument("CUE RAW routing impact display limit reached.");
        djmeta::online::FieldReviewRow row;
        row.field="FILE #"+std::to_string(route.reference_index+1)+
            " / RAW routing impact";
        row.original_values=rows.at(appended_file_rows[shown]).original_values;
        row.candidate.field="Staged audio routing (NOT final FileOps/CUE)";
        row.candidate.provider="Local foobar Title Formatting (read-only)";
        row.candidate.scope=djmeta::online::EvidenceScope::Edition;
        row.candidate.source_id=route.selected_source_row==
            djmeta::cue_unselected_source_row
            ? "cue-raw-route:"+std::to_string(shown+1)
            : djmeta::cue_file_navigation_id(
                route.reference_index,route.selected_source_row);
        std::string explanation=std::string(
            djmeta::describe_cue_raw_route_code(route.code))+
            " ["+route.code+"]";
        if(route.selected_source_row!=djmeta::cue_unselected_source_row)
            explanation+="; selected physical row #"+
                std::to_string(route.selected_source_row+1)+
                "; intent: "+std::string(djmeta::file_action_label(
                    route.requested_action));
        if(!route.raw_candidate.empty())
            explanation+="; RAW ONLY: "+route.raw_candidate;
        explanation+="; final FileOps target / relative CUE FILE unchecked";
        if(route.selected_source_row!=djmeta::cue_unselected_source_row)
            explanation+="; double-click or press Enter to inspect that physical source in File locations";
        row.candidate.values.push_back(std::move(explanation));
        row.state=djmeta::online::FieldReviewState::Blocked;
        row.reason="cue_raw_routing_impact_not_final_approval";
        rows.push_back(std::move(row));
        ++shown;
    }
    if(rows.size()>=10000)
        throw std::invalid_argument("CUE RAW impact summary display limit reached.");
    djmeta::online::FieldReviewRow impact_summary;
    impact_summary.field="CUE / RAW relocation impact (entire captured batch)";
    impact_summary.candidate.field="Source-linked preview; no FileOps approval";
    impact_summary.candidate.provider="Local foobar Title Formatting (read-only)";
    impact_summary.candidate.scope=djmeta::online::EvidenceScope::Edition;
    impact_summary.candidate.source_id="cue-raw-route-summary";
    impact_summary.candidate.values.push_back(
        "Move "+std::to_string(impact.move_raw_candidates)+
        " RAW-only (CUE rewrite needed), Copy "+
        std::to_string(impact.copy_raw_candidates)+
        " RAW-only (original FILE unchanged), No file action "+
        std::to_string(impact.kept_in_place)+
        ", Rename blocked "+std::to_string(impact.rename_blocked)+
        ", partial-graph Move blocked "+std::to_string(impact.partial_move_blocked)+
        ", other blocked "+std::to_string(
            impact.selected_blocked-impact.rename_blocked-impact.partial_move_blocked)+
        ", unselected FILE dependencies "+std::to_string(impact.unselected)+
        "; actual foobar FileOps targets/CUE postimages/writes NOT qualified");
    impact_summary.state=djmeta::online::FieldReviewState::Blocked;
    impact_summary.reason="cue_raw_routing_impact_not_final_approval";
    rows.push_back(std::move(impact_summary));

    // Reuse the file-action staging of the external CUE carrier itself.
    // The default Move template is NOT an explicit CUE sidecar choice;
    // a user must preview/stage that physical carrier in File locations.
    if(rows.size()>=10000)
        throw std::invalid_argument("CUE carrier action display limit reached.");
    const bool qualified_carrier=entry.input.physical_source_qualified &&
        !entry.observed_physical_key.empty() &&
        !entry.observed_source_guard.empty();
    const auto sidecar=djmeta::inspect_cue_sidecar_raw_action(
        impact,entry.file_action,entry.file_action_explicitly_staged,
        qualified_carrier,entry.input.semantic_proposals_pending,
        state.table.rows.size()>state.selected_track_index &&
        state.table.rows[state.selected_track_index].has_raw_target_collision,
        entry.input.destination_root,entry.input.raw_relative_path);
    djmeta::online::FieldReviewRow sidecar_row;
    sidecar_row.field="CUE carrier / Explicit sidecar operation";
    sidecar_row.candidate.field="Staged carrier and FILE consequences (RAW ONLY)";
    sidecar_row.candidate.provider="Local foobar File locations (read-only)";
    sidecar_row.candidate.scope=djmeta::online::EvidenceScope::Edition;
    sidecar_row.candidate.source_id="cue-sidecar-action";
    std::string sidecar_explanation=
        std::string(djmeta::describe_cue_sidecar_action(sidecar.code))+
        " ["+sidecar.code+"]"+
        "; carrier action: "+std::string(djmeta::file_action_label(entry.file_action));
    if(!sidecar.raw_candidate.empty())
        sidecar_explanation+="; carrier RAW ONLY: "+sidecar.raw_candidate;
    sidecar_explanation+="; double-click or press Enter to inspect the CUE carrier in File locations";
    sidecar_explanation+="; final FileOps/CUE postimage NOT approved";
    sidecar_row.candidate.values.push_back(std::move(sidecar_explanation));
    sidecar_row.state=djmeta::online::FieldReviewState::Blocked;
    sidecar_row.reason="cue_carrier_action_not_final_approval";
    rows.push_back(std::move(sidecar_row));
    // Propose literal relative FILE spellings only for the already inspected
    // complete graph. This is a byte-level what-if, not final FileOps.
    auto literal=djmeta::CueRawReferencePreview{};
    if(inventory.status==djmeta::CueSyntaxStatus::Parsed)
        literal=djmeta::preview_raw_cue_references(
            raw_cue_bytes,impact,sidecar,route_tracks,explicitly_staged,
            entry.file_action,entry.input.destination_root,entry.input.raw_relative_path);
    else literal.code="CUE_RAW_REFERENCE_SOURCE_SYNTAX_UNQUALIFIED";
    ExternalCueTargetWork work;
    work.source_index=state.selected_track_index;
    work.plan_epoch=state.cue_inspections.epoch;
    work.plan=current_cue_plan_rows(state,current_batch_route_inputs(state));
    work.source_path=entry.input.source_path;
    work.raw_cue_bytes=std::string(raw_cue_bytes);
    work.graph=capture_cue_destination_graph_context(state,entry);
    work.original=original;
    work.probes=std::move(probes);
    work.parent_probes=std::move(parent_probes);
    work.file_sources=std::move(file_sources);
    work.matched=matched;
    work.route_tracks=std::move(route_tracks);
    work.explicitly_staged=std::move(explicitly_staged);
    work.impact=impact;
    work.sidecar=sidecar;
    work.literal=std::move(literal);
    work.rows=std::move(rows);
    return work;
}

// RAW observation requires an eligible rewrite; SDK policy observation
// requires an explicitly staged carrier. Otherwise both graph paths
// return before observing a destination. Keep the source-only inventory
// synchronous, without creating an unnecessary modeless worker.
bool external_cue_target_work_needs_destination_io(const ExternalCueTargetWork& work) {
    return work.literal.rewrite.eligible || work.graph.carrier_staged;
}

ExternalCueTargetResult inspect_external_cue_target_work(
    const ExternalCueTargetWork& work,std::stop_token cancel={},abort_callback* sdk_abort=nullptr) {
    const auto& graph=work.graph;
    const auto& impact=work.impact;
    const auto& sidecar=work.sidecar;
    const auto& literal=work.literal;
    const auto& raw_cue_bytes=work.raw_cue_bytes;
    const auto& file_sources=work.file_sources;
    const auto& matched=work.matched;
    const auto& route_tracks=work.route_tracks;
    const auto& explicitly_staged=work.explicitly_staged;
    LiteralDestinationPass target_observations(cancel,sdk_abort);
    auto target_code=inspect_literal_cue_destination_graph(
        graph,impact,sidecar,literal,target_observations);
    auto sdk_policies=preview_sdk_cue_policy_graphs(
        graph,raw_cue_bytes,file_sources,matched,route_tracks,
        explicitly_staged,literal,target_code,target_observations);
    // Finish once, after RAW and both SDK graphs. A changed observation
    // anywhere prevents publication of a stable target status for any
    // eligible graph in this inspection (including reused variants).
    if(!target_observations.finish()) {
        if(literal.rewrite.eligible)
            target_code="CUE_RAW_TARGET_CHANGED_DURING_INSPECTION";
        for(auto& policy:sdk_policies)
            if(policy.eligible)
                policy.target_code="CUE_RAW_TARGET_CHANGED_DURING_INSPECTION";
    }
    target_observations.check_cancelled();
    return {std::move(target_code),std::move(sdk_policies)};
}

bool external_cue_target_work_current(const PreviewState& state,const ExternalCueTargetWork& work) {
    if(state.retired || state.stale || state.refreshing ||
       state.selected_track_index!=work.source_index ||
       work.source_index>=state.entries.size() ||
       state.cue_inspections.epoch!=work.plan_epoch)
        return false;
    const auto& entry=state.entries[work.source_index];
    return entry.input.source_path==work.source_path &&
        entry.observed_physical_key==work.original.host_physical_key &&
        entry.observed_source_guard==work.original.source_guard &&
        capture_cue_destination_graph_context(state,entry)==work.graph &&
        current_cue_plan_rows(state,current_batch_route_inputs(state))==work.plan;
}

std::vector<djmeta::online::FieldReviewRow> finish_external_cue_target_work(
    PreviewState& state,ExternalCueTargetWork& work,const ExternalCueTargetResult& result) {
    if(!external_cue_target_work_current(state,work))
        throw std::runtime_error("CUE target inspection expired; inspect current plan again.");
    const auto version=state.online_context_version.current();
    const auto entry=state.entries.at(work.source_index);
    const auto& literal=work.literal;
    const auto& matched=work.matched;
    const auto& impact=work.impact;
    const auto& sidecar=work.sidecar;
    const auto& original=work.original;
    const auto& raw_cue_bytes=work.raw_cue_bytes;
    const auto& target_code=result.target_code;
    const auto& sdk_policies=result.sdk_policies;
    auto rows=std::move(work.rows);
    // New destination observations may take time on network storage.
    // Recheck the original FILE graph after every policy, before publishing.
    if(literal.rewrite.eligible || sdk_policies[0].eligible || sdk_policies[1].eligible) {
        recheck_external_cue_file_dependencies(work.probes,work.parent_probes,entry.input.source_path);
        require_online_context_current(state,version);
        for(const auto index:matched.file_to_selected_row)
            if(index!=djmeta::cue_unselected_source_row) {
                const auto selected=state.entries.at(index);
                verify_snapshot(selected);
                require_online_context_current(state,version);
                const auto live=probe_host_file_readonly(selected.input.source_path);
                require_online_context_current(state,version);
                if(live.state!=HostFileState::ExistingFile ||
                   live.host_physical_key!=selected.observed_physical_key ||
                   live.source_guard!=selected.observed_source_guard)
                    throw std::runtime_error("Selected audio changed during CUE destination graph inspection.");
            }
        verify_rules_snapshot(state.captured_rules);
    }
    // Re-read the exact carrier bytes before displaying any postimage or
    // replacing its path-free receipt. No new file or writer is opened.
    require_online_context_current(state,version);
    if(read_cue_raw_on_demand(entry.handle,entry.input.source_path).raw_text!=raw_cue_bytes)
        throw std::runtime_error("External CUE bytes changed during literal reference preview.");
    require_online_context_current(state,version);
    if(!stable_raw_target_observation(original,probe_host_file_readonly(entry.input.source_path)))
        throw std::runtime_error("External CUE bytes changed during literal reference preview.");
    require_online_context_current(state,version);
    for(const auto& reference:literal.references) {
        if(rows.size()>=10000)
            throw std::invalid_argument("CUE literal reference display limit reached.");
        djmeta::online::FieldReviewRow row;
        row.field="FILE #"+std::to_string(reference.reference_index+1)+" / Literal reference preview";
        row.original_values={reference.expected_filename};
        row.candidate.field="Hypothetical relative FILE (RAW ONLY)";
        row.candidate.provider="Local CUE byte preview (read-only)";
        row.candidate.scope=djmeta::online::EvidenceScope::Edition;
        row.candidate.source_id="cue-literal-reference:"+std::to_string(reference.reference_index+1);
        row.candidate.values={reference.proposed_filename};
        row.state=djmeta::online::FieldReviewState::Blocked;
        row.reason="cue_literal_reference_not_final_approval";
        rows.push_back(std::move(row));
    }
    if(rows.size()>=10000)
        throw std::invalid_argument("CUE literal reference summary display limit reached.");
    djmeta::online::FieldReviewRow literal_summary;
    literal_summary.field="CUE / Literal FILE postimage";
    literal_summary.candidate.field="Read-only byte preview; final host targets unqualified";
    literal_summary.candidate.provider="Local CUE byte preview (read-only)";
    literal_summary.candidate.scope=djmeta::online::EvidenceScope::Edition;
    literal_summary.candidate.source_id="cue-literal-reference-summary";
    literal_summary.candidate.values={literal.code+
        (literal.rewrite.eligible
            ? "; all FILE references covered; other CUE bytes preserved."
            : "; no hypothetical FILE postimage produced.")+
        std::string(" Final foobar FileOps targets and execution remain unqualified.")};
    literal_summary.state=djmeta::online::FieldReviewState::Blocked;
    literal_summary.reason="cue_literal_reference_not_final_approval";
    rows.push_back(std::move(literal_summary));
    if(rows.size()>=10000)
        throw std::invalid_argument("CUE target graph summary display limit reached.");
    djmeta::online::FieldReviewRow target_summary;
    target_summary.field="CUE / Literal destination graph";
    target_summary.candidate.field="Read-only host filesystem observation (RAW ONLY)";
    target_summary.candidate.provider="Local foobar filesystem (read-only)";
    target_summary.candidate.scope=djmeta::online::EvidenceScope::Edition;
    target_summary.candidate.source_id="cue-literal-target-summary";
    target_summary.candidate.values={target_code+
        std::string("; final FileOps sanitation, permissions and execution not qualified.")};
    target_summary.state=djmeta::online::FieldReviewState::Blocked;
    target_summary.reason="cue_literal_target_not_final_approval";
    rows.push_back(std::move(target_summary));
    append_sdk_cue_policy_review(sdk_policies,rows);
    if(rows.size()>=10000)
        throw std::invalid_argument("CUE physical audit display limit reached.");
    djmeta::online::FieldReviewRow coverage;
    coverage.field="CUE / Selected physical audio coverage";
    coverage.candidate.field="Source-only batch CUE FILE mapping";
    coverage.candidate.provider="Local filesystem (read-only)";
    coverage.candidate.scope=djmeta::online::EvidenceScope::Edition;
    coverage.candidate.source_id="cue-physical-selection";
    coverage.candidate.values.push_back(matched.eligible
        ? "SOURCE MATCH ONLY: "+std::to_string(matched.selected_matched)+
          " selected audio, "+std::to_string(matched.unselected_files)+
          " unselected FILE sources; final FileOps/CUE target unqualified"
        : "BLOCKED: "+matched.rejection+
          "; source-to-batch mapping unqualified (no final file action)");
    coverage.state=djmeta::online::FieldReviewState::Blocked;
    coverage.reason="cue_physical_source_only_not_fileops_approval";
    rows.push_back(std::move(coverage));
    // Failed or truncated CUE inventory must never be recorded as inspected.
    // Recheck the plan again after the slow source/byte validation and row
    // building, immediately before committing the path-free receipt.
    if(!external_cue_target_work_current(state,work))
        throw std::runtime_error("CUE target plan changed during final validation.");
    verify_rules_snapshot(state.captured_rules);
    require_online_context_current(state,version);
    state.cue_inspections.observe(current_cue_plan_rows(
        state,current_batch_route_inputs(state)));
    ++state.workflow_revision;
    state.cue_inspections.record(state.selected_track_index,impact,sidecar,literal.code,target_code);
    return rows;
}

#ifdef MMS_DIALOG_DISPATCH_QA
// The original host fixture also exercises these exact production phases
// synchronously to isolate the filesystem and byte-preview regressions.
void append_external_cue_file_reference_evidence(
    PreviewState& state,const PreviewEntry& entry,
    const djmeta::CueMetadataInventory& inventory,
    std::vector<djmeta::online::FieldReviewRow>& rows,std::string_view raw_cue_bytes) {
    if(!is_external_cue_locator(entry.input.source_path)) return;
    auto work=prepare_external_cue_target_work(state,entry,inventory,std::move(rows),raw_cue_bytes);
    const auto result=inspect_external_cue_target_work(work);
    rows=finish_external_cue_target_work(state,work,result);
}
#endif

void publish_cue_inventory(PreviewState& state,std::vector<djmeta::online::FieldReviewRow> fields) {
    state.candidate_rows = std::move(fields);
    state.candidate_source_index = state.selected_track_index;
    state.cue_inspection_mode = true;
    state.cue_candidate_comparison_mode = false;
    state.musicbrainz_live_view = false;
    state.discogs_live_view = false;
    state.discogs_results.clear();
    state.discogs_master_id=0;
    state.discogs_master_page=state.discogs_master_pages=0;
    state.discogs_direct_edition.reset();
    state.discogs_search_was_cue = false;
    state.musicbrainz_results.clear();
    state.musicbrainz_detail_groups.clear();
    // finish_external_cue_target_work recorded the new receipt. A hidden
    // File locations CUE filter still has an owner-data row projection;
    // refresh it before another navigation can consume old row identities.
    if(state.selected_track_index<state.entries.size() &&
       is_external_cue_locator(state.entries[state.selected_track_index].input.source_path))
        refresh_published_cue_location_projection(state);
    update_metadata_table(state);
}

constexpr wchar_t kCueTargetCheckingHint[]=
    L"Checking CUE targets in background; previous evidence is not refreshed yet.";
constexpr wchar_t kCueTargetCancellingHint[]=L"Cancelling CUE target inspection...";
constexpr wchar_t kCueTargetCancelledHint[]=L"CUE target inspection cancelled; no evidence published.";

struct ExternalCueTargetJob {
    ExternalCueTargetWork work;
    std::shared_ptr<std::stop_source> cancel=std::make_shared<std::stop_source>();
    std::optional<ExternalCueTargetResult> result;
    std::string error;
    std::atomic<bool> ready{false};
};

void consume_external_cue_target_job(HWND dialog,std::uint64_t generation,
    std::uint64_t context_version,const std::shared_ptr<ExternalCueTargetJob>& job,bool host_aborted) {
    // Only the SDK main-thread callback can consume result/clear the global
    // slot. The worker never posts a raw pointer or touches native controls.
    if(g_cue_target_job!=job->cancel) return;
    if(!IsWindow(dialog) || g_workspace!=dialog || g_workspace_generation!=generation) {
        g_cue_target_job.reset();
        return;
    }
    // This direct SDK callback is not necessarily inside batch_dialog_proc.
    // Pin the workspace independently until the callback has unwound.
    const auto completion_lease=g_workspace_owner;
    auto* live=reinterpret_cast<PreviewState*>(GetWindowLongPtrW(dialog,GWLP_USERDATA));
    if(!live || completion_lease.get()!=live || live->retired ||
       live->workspace_generation!=generation || live->cue_target_job!=job->cancel) {
        g_cue_target_job.reset();
        return;
    }
    if(live->checking_snapshot) {
        // Preserve the finished job and its exact original context. The
        // source validator may still own references into the current plan.
        // Duplicate callbacks must not replace the first captured result.
        if(!live->deferred_cue_completion)
            live->deferred_cue_completion.emplace(
                DeferredCueTargetCompletion{job,generation,context_version,host_aborted});
        return;
    }
    // A duplicate direct callback must not bypass the retained original
    // completion (including its original abort bit). The posted wake owns
    // that handoff and removes the retained record before invoking us.
    if(live->deferred_cue_completion) return;
    g_cue_target_job.reset();
    live->cue_target_job.reset();
    SetDlgItemTextW(dialog,IDC_METADATA_INSPECT_CUE,L"Inspect CUE");
#ifdef MMS_DIALOG_DISPATCH_QA
    if(g_qa_destroy_during_cue_completion && !live->retired) {
        g_qa_destroy_during_cue_completion=false;
        DestroyWindow(dialog);
        g_qa_cue_retirement_observed=completion_lease->retired && !g_workspace_owner;
    }
#endif
    if(live->retired || live->stale || live->refreshing || !live->show_candidate ||
       live->online_close_requested || live->precision_page_visible ||
       live->plan_review_visible ||
       !live->online_context_version.matches(context_version) ||
       !live->online_included_fields.empty())
        return;
    if(host_aborted || job->cancel->stop_requested()) {
        // A superseding action may have installed a newer status while
        // leaving the provider context unchanged. Retire only our own hint;
        // never replace a newer Review/navigation/error notice.
        wchar_t hint[256]{};
        GetDlgItemTextW(dialog,IDC_BATCH_HINT,hint,static_cast<int>(std::size(hint)));
        const std::wstring_view current_hint(hint);
        if(current_hint==kCueTargetCheckingHint || current_hint==kCueTargetCancellingHint)
            SetDlgItemTextW(dialog,IDC_BATCH_HINT,kCueTargetCancelledHint);
        return;
    }
    try {
        if(!job->ready.load(std::memory_order_acquire))
            throw std::runtime_error("CUE target inspection did not complete.");
        if(!job->result) {
            if(job->error.empty()) throw std::runtime_error("CUE target inspection did not complete.");
            throw std::runtime_error(job->error);
        }
        if(!external_cue_target_work_current(*live,job->work))
            throw std::runtime_error("CUE target inspection expired; inspect the current plan again.");
        verify_snapshot(live->entries.at(job->work.source_index));
        require_online_context_current(*live,context_version);
        verify_rules_snapshot(live->captured_rules);
        require_online_context_current(*live,context_version);
        auto fields=finish_external_cue_target_work(*live,job->work,*job->result);
        require_online_context_current(*live,context_version);
        publish_cue_inventory(*live,std::move(fields));
        if(online_context_current(*live,context_version) &&
           IsWindow(dialog) && g_workspace==dialog && g_workspace_generation==generation)
            SetDlgItemTextW(dialog,IDC_BATCH_HINT,L"CUE target inspection completed; read-only evidence, no writes.");
    } catch(const std::exception& e) {
        if(online_context_current(*live,context_version) &&
           IsWindow(dialog) && g_workspace==dialog && g_workspace_generation==generation)
            SetDlgItemTextW(dialog,IDC_BATCH_HINT,(L"CUE target inspection blocked: "+from_utf8(e.what())).c_str());
    } catch(...) {
        if(online_context_current(*live,context_version) &&
           IsWindow(dialog) && g_workspace==dialog && g_workspace_generation==generation)
            SetDlgItemTextW(dialog,IDC_BATCH_HINT,L"CUE target inspection blocked; inspect again.");
    }
}

void run_external_cue_target_job(ExternalCueTargetJob& job,abort_callback& host_abort) {
    try {
        // SDK-owned cancellation and the workspace's stop request both
        // reach the SDK I/O aborter. Individual synchronous Win32 calls
        // can only be cancelled cooperatively at their surrounding fences.
        abort_callback_impl combined_abort;
        std::stop_callback stop_bridge(job.cancel->get_token(),[&combined_abort] {combined_abort.abort();});
        fb2k::abort_notify host_bridge(host_abort,[&combined_abort] {combined_abort.abort();});
        host_abort.check();
        job.result=inspect_external_cue_target_work(job.work,job.cancel->get_token(),&combined_abort);
        combined_abort.check();
        host_abort.check();
    } catch(const foobar2000_io::exception_aborted&) {
        job.cancel->request_stop();
        job.result.reset();
    } catch(const std::exception& e) {
        job.result.reset();
        job.error=e.what();
    } catch(...) {
        job.result.reset();
        job.error="Native CUE target observation failed.";
    }
    job.ready.store(true,std::memory_order_release);
}

void begin_external_cue_target_job(HWND dialog,PreviewState& state,ExternalCueTargetWork work) {
    if(g_cue_target_job || state.cue_target_job)
        throw std::runtime_error("A CUE target inspection is still finishing; inspect again after it completes.");
    if(!external_cue_target_work_current(state,work))
        throw std::runtime_error("CUE target plan changed before inspection.");
    const auto generation=state.workspace_generation;
    const auto version=state.online_context_version.current();
    auto job=std::make_shared<ExternalCueTargetJob>();
    job->work=std::move(work);
    auto callback=threaded_process_callback_lambda::create({},
        [job](threaded_process_status&,abort_callback& aborter) {
            run_external_cue_target_job(*job,aborter);
        },
        [dialog,generation,version,job](threaded_process_callback::ctx_t,bool aborted) {
            // Queue outside the SDK callback stack, even on the UI thread.
            fb2k::inMainThread([dialog,generation,version,job,aborted] {
                consume_external_cue_target_job(dialog,generation,version,job,aborted);
            });
        });
    g_cue_target_job=state.cue_target_job=job->cancel;
    SetDlgItemTextW(dialog,IDC_METADATA_INSPECT_CUE,L"Cancel CUE");
    SetDlgItemTextW(dialog,IDC_BATCH_HINT,kCueTargetCheckingHint);
    try {
        (void)threaded_process::g_run_modeless(callback,
            threaded_process::flag_show_abort|threaded_process::flag_show_delayed,
            core_api::get_main_window(),"Inspect CUE destination graph");
    } catch(...) {
        job->cancel->request_stop();
        if(g_cue_target_job==job->cancel) g_cue_target_job.reset();
        if(IsWindow(dialog) && g_workspace==dialog && g_workspace_generation==generation) {
            auto* live=reinterpret_cast<PreviewState*>(GetWindowLongPtrW(dialog,GWLP_USERDATA));
            if(live && live->cue_target_job==job->cancel) {
                live->cue_target_job.reset();
                SetDlgItemTextW(dialog,IDC_METADATA_INSPECT_CUE,L"Inspect CUE");
            }
        }
        throw;
    }
}

// Always independently derive the literal joint target from the current
// physical source, explicit local decisions, official online edition and
// actual foobar Title Formatting. No prior raw string is a source of truth.
std::string recheck_joint_raw_target_candidate(
    PreviewState& state,std::size_t index,const RoutePreviewChoice& choice) {
    if(!native_recheck_preserved_online_selection(
           state.online_field_snapshot.has_value(),
           state.online_edition_source,index,
           state.online_included_fields.size()) ||
       index>=state.entries.size() || index>=state.analyses.size() ||
       index>=state.review_decisions.size() || !state.online_raw_route_valid)
        throw std::invalid_argument(
            "Joint raw route missing or expired; reselect online fields.");
    const auto& entry=state.entries[index];
    if(!entry.input.physical_source_qualified ||
       entry.handle->get_subsong_index()!=0 ||
       is_external_cue_locator(entry.input.source_path) ||
       choice.display_name!=entry.input.profile ||
       choice.destination_root!=entry.input.destination_root ||
       choice.titleformat_expression!=entry.route_expression ||
       !djmeta::raw_destination_root_lexically_safe(choice.destination_root))
        throw std::invalid_argument(
            "Joint target has an unqualified physical source or per-row route.");
    verify_snapshot(entry);
    const auto host=probe_host_file_readonly(entry.input.source_path);
    if(host.state!=HostFileState::ExistingFile ||
       host.host_physical_key!=entry.observed_physical_key ||
       host.source_guard!=entry.observed_source_guard)
        throw std::runtime_error("Joint raw target physical source changed.");
    const auto info=entry.handle->get_info_ref();
    const auto current=metadata_from_file_info(info->info());
    djmeta::UnifiedReviewBatchReprobe unified;
    unified.normalizer.live.captured={
        true,false,entry.observed_physical_key,
        entry.observed_source_guard,current};
    unified.normalizer.live.fresh_tags=current;
    unified.normalizer.live.live_physical_key=host.host_physical_key;
    unified.normalizer.live.live_source_guard=host.source_guard;
    unified.normalizer.captured_analysis=state.analyses[index];
    unified.normalizer.active_ruleset_revision=
        state.analyses[index].ruleset_revision;
    unified.normalizer.decisions=state.review_decisions[index];
    unified.online_capture=*state.online_field_snapshot;
    unified.selected_online_indices=state.online_included_fields;
    unified.explicit_date_targets=state.online_date_targets;
    djmeta::online::require_online_field_policy(*state.online_field_snapshot,
        state.online_included_fields,state.online_date_targets,state.provider_preferences);
    const auto post=djmeta::preview_unified_review_physical_tags(unified);
    if(!post.physical.eligible)
        throw std::invalid_argument(
            "Joint raw target conflicts with selected fields: "+post.rejection);
    const auto before=evaluate_titleformat_against_canonical(
        entry.handle->get_location(),info->info(),current,
        choice.titleformat_expression);
    const auto after=evaluate_titleformat_against_canonical(
        entry.handle->get_location(),info->info(),post.physical.planned,
        choice.titleformat_expression);
    if(before!=state.online_raw_route_before ||
       after!=state.online_raw_route_after ||
       before.size()>2048 || after.size()>2048 ||
       !djmeta::raw_relative_path_lexically_safe(before) ||
       !djmeta::raw_relative_path_lexically_safe(after))
        throw std::invalid_argument(
            "Joint raw Title Formatting changed. Reselect online fields.");
    return choice.destination_root+"\\"+after;
}

// The explicit inspector already re-probes the physical source and rules
// before and after the target pass. Re-derive local names at both boundaries
// just as the joint-online path does, instead of trusting a cached string.
std::string recheck_local_raw_target_candidate(
    const PreviewState& state,std::size_t index,TitleformatBatchEvaluator& formatter) {
    const auto& entry=state.entries.at(index);
    verify_snapshot(entry);
    const auto info=entry.handle->get_info_ref();
    const auto current=metadata_from_file_info(info->info());
    const djmeta::PhysicalTagSourceSnapshot physical{
        entry.input.physical_source_qualified,entry.handle->get_subsong_index()!=0,
        entry.observed_physical_key,entry.observed_source_guard,current};
    const auto reviewed=djmeta::preview_explicit_normalizer_physical_tags(
        physical,current,entry.observed_physical_key,entry.observed_source_guard,
        state.analyses.at(index),state.analyses.at(index).ruleset_revision,
        state.review_decisions.at(index));
    verify_local_route_postimage(entry,info->info(),reviewed,formatter);
    if(is_external_cue_locator(entry.input.source_path) ||
       !djmeta::raw_destination_root_lexically_safe(entry.input.destination_root) ||
       !djmeta::raw_relative_path_lexically_safe(entry.input.raw_relative_path))
        throw std::invalid_argument("Local raw target is unqualified.");
    return entry.input.destination_root+"\\"+entry.input.raw_relative_path;
}

void inspect_selected_raw_targets(HWND dialog, PreviewState& state) {
    const RoutePreviewChoice typed = read_choice(dialog);
    if (typed.display_name != state.current_choice.display_name ||
        typed.destination_root != state.current_choice.destination_root ||
        typed.titleformat_expression != state.current_choice.titleformat_expression)
        throw std::invalid_argument(
            "Apply edited route settings to the preview before inspecting targets.");

    std::set<std::size_t> selected;
    int view_row = -1;
    while ((view_row = ListView_GetNextItem(state.list, view_row, LVNI_SELECTED)) >= 0) {
        const auto view = static_cast<std::size_t>(view_row);
        if (view < state.view_order.size())
            selected.insert(state.view_order[view]);
    }
    if (selected.empty())
        throw std::invalid_argument("Select raw destination rows before inspection.");
    // Local and joint raw names can be inspected in one bounded read-only
    // pass, with the actual joint postimage re-derived instead of guessed.
    // Until the SDK-backed async/batch target probe is qualified, keep
    // explicit GUI-thread filesystem reads bounded on slow network drives.
    if (selected.size() > 128)
        throw std::invalid_argument(
            "Select at most 128 raw candidates per preview inspection. "
            "Large-batch asynchronous host inspection is not qualified yet.");
    verify_rules_snapshot(state.captured_rules);

    struct RawObservation {
        std::size_t index;
        std::string raw_candidate;
        HostFileObservation observed;
        HostDestinationParentChain parents;
        bool joint=false;
    };
    std::vector<RawObservation> observations;
    observations.reserve(selected.size());
    TitleformatBatchEvaluator local_formatter;
    for (const auto index : selected) {
        const PreviewEntry& entry = state.entries.at(index);
        verify_snapshot(entry);
        if (!entry.input.physical_source_qualified ||
            entry.observed_physical_key.empty() ||
            entry.observed_source_guard.empty())
            throw std::invalid_argument(
                "An unqualified physical source cannot be inspected as a file move.");
        const bool joint=native_recheck_preserved_online_selection(
            state.online_field_snapshot.has_value(),
            state.online_edition_source,index,
            state.online_included_fields.size());
        if (!djmeta::raw_destination_root_lexically_safe(entry.input.destination_root) ||
            (!joint &&
             !djmeta::raw_relative_path_lexically_safe(entry.input.raw_relative_path)))
            throw std::invalid_argument(
                "Destination root or raw filename is unsafe; adjust routing before inspection.");

        const HostFileObservation latest =
            probe_host_file_readonly(entry.input.source_path);
        if (latest.state != HostFileState::ExistingFile ||
            latest.host_physical_key != entry.observed_physical_key ||
            latest.source_guard != entry.observed_source_guard)
            throw std::runtime_error(
                "Physical source changed since preview. Reopen Prepare Tracks.");

        // Reading the literal route does not mimic foobar's filename
        // sanitization or automatic source-extension handling.
        const std::string raw_candidate=joint
            ? recheck_joint_raw_target_candidate(state,index,typed)
            : recheck_local_raw_target_candidate(state,index,local_formatter);
        auto observed=observe_literal_destination_readonly(
            raw_candidate,entry.input.destination_root);
        observations.push_back({index,raw_candidate,
            std::move(observed.file),std::move(observed.parents),joint});
    }
    // All-or-nothing UI update: revalidate the entire captured metadata and
    // ruleset snapshot after the slowest selected filesystem observation.
    for (const auto& entry : state.entries) verify_snapshot(entry);
    verify_rules_snapshot(state.captured_rules);
    // Host metadb may retain cached metadata while another process modifies
    // the actual audio file. Re-probe EVERY selected physical source after
    // the final target lookup, before any observation is published.
    // On mismatch, the whole inspection fails without partially replacing
    // existing GUI observations or granting final-FileOps qualification.
    for (const auto index : selected) {
        const PreviewEntry& entry = state.entries.at(index);
        const HostFileObservation current =
            probe_host_file_readonly(entry.input.source_path);
        if (current.state != HostFileState::ExistingFile ||
            current.host_physical_key != entry.observed_physical_key ||
            current.source_guard != entry.observed_source_guard)
            throw std::runtime_error(
                "Physical source changed during raw destination inspection. Reopen Prepare Tracks.");
    }
    // A previously missing destination might have been created while
    // earlier target/source probes ran, or an existing hardlink may have
    // been swapped. Do not publish a mixture of before/after facts: all
    // raw target observations must remain identical on a second bounded
    // read-only pass immediately before the atomic table update.
    for (const auto& result : observations) {
        if(result.joint &&
           recheck_joint_raw_target_candidate(state,result.index,typed)!=
               result.raw_candidate)
            throw std::runtime_error(
                "Joint raw route changed while inspecting destinations.");
        if(!result.joint &&
           recheck_local_raw_target_candidate(state,result.index,local_formatter)!=
               result.raw_candidate)
            throw std::runtime_error(
                "Local raw route changed while inspecting destinations.");
        const auto current_parents=
            probe_raw_destination_parent_chain_readonly(
                result.raw_candidate,
                state.entries.at(result.index).input.destination_root);
        if(!stable_raw_destination_parent_chain(result.parents,current_parents))
            throw std::runtime_error(
                "Raw target parent directory, junction or filesystem identity "
                "changed during inspection. Refresh the entire preview.");
        // An initially refused parent never authorizes a file observation,
        // even on the second pass. Stable refusal remains a blocked row.
        if(result.parents.qualified) {
            const HostFileObservation current =
                probe_host_file_readonly(result.raw_candidate);
            if(!stable_raw_target_observation(result.observed,current))
                throw std::runtime_error(
                    "Raw destination changed during filesystem inspection. Refresh preview.");
        }
    }
    std::size_t unqualified_parents=0;
    std::string first_parent_rejection;
    for (auto& result : observations) {
        PreviewEntry& entry = state.entries[result.index];
        if(!result.parents.qualified) {
            ++unqualified_parents;
            if(first_parent_rejection.empty())
                first_parent_rejection=result.parents.rejection;
            // An observed raw file is never enough when its ancestor
            // chain contains a junction, changed directory or unsupported
            // physical identity. Never copy raw presence or source guard as
            // a usable target observation in that case.
            result.observed.state=HostFileState::Unqualified;
            result.observed.host_physical_key.clear();
            result.observed.source_guard.clear();
            result.observed.detail="Raw destination parent unqualified: "+
                result.parents.rejection;
        }
        if(result.joint) {
            state.online_raw_target_observation=JointRawTargetObservation{
                result.index,result.raw_candidate,
                entry.observed_physical_key,entry.observed_source_guard,
                std::move(result.observed)};
            continue; // local-only routing input must remain untouched
        }
        auto& input = entry.input;
        input.raw_target_physical_key.clear();
        input.raw_target_guard.clear();
        input.raw_target_host_canonical.clear();
        entry.raw_target_probe_detail = result.observed.detail;
        switch (result.observed.state) {
        case HostFileState::Missing:
            input.raw_target_presence = djmeta::RawTargetPresence::Missing;
            input.raw_target_host_canonical = result.observed.canonical_path;
            break;
        case HostFileState::ExistingFile:
            input.raw_target_presence = djmeta::RawTargetPresence::Existing;
            input.raw_target_host_canonical = result.observed.canonical_path;
            input.raw_target_physical_key = result.observed.host_physical_key;
            input.raw_target_guard = result.observed.source_guard;
            break;
        case HostFileState::Unqualified:
        default:
            input.raw_target_presence = djmeta::RawTargetPresence::Unqualified;
            break;
        }
        input.filesystem_target_checked = false; // invariant: final target unknown
    }
    update_table(state);
    std::size_t present = 0, missing = 0, unqualified = 0;
    std::size_t physical_source_aliases = 0;
    for (const auto& result : observations) {
        const auto& issues = state.table.rows.at(result.index).issues;
        for (const auto& issue : issues)
            if (issue == "RAW_TARGET_ALIASES_SOURCE" ||
                issue == "RAW_TARGET_IS_BATCH_SOURCE") {
                ++physical_source_aliases;
                break;
            }
        switch (result.joint
                    ? state.online_raw_target_observation->target.state
                    : result.observed.state) {
        case HostFileState::ExistingFile: ++present; break;
        case HostFileState::Missing: ++missing; break;
        case HostFileState::Unqualified: default: ++unqualified; break;
        }
    }
    // Preserve the distinction between an observed raw location and a
    // final foobar File Operations destination. These counts are UX-only.
    const std::wstring hint =
        L"Raw target inspection: " + std::to_wstring(observations.size()) +
        L" candidate(s); present " + std::to_wstring(present) +
        L", missing " + std::to_wstring(missing) +
        L", unqualified " + std::to_wstring(unqualified) +
        L", physical source aliases " + std::to_wstring(physical_source_aliases) +
        L". Final foobar destinations/CUE dependencies UNVERIFIED; no writes."
        L" Raw target ancestry only; unqualified parent chains: " +
        std::to_wstring(unqualified_parents) + L"." +
        (first_parent_rejection.empty()
            ? std::wstring{}
            : L" First cause: "+from_utf8(first_parent_rejection)+L".");
    SetDlgItemTextW(dialog, IDC_BATCH_HINT, hint.c_str());
}

std::vector<PreviewEntry> capture_preview(
    const metadb_handle_list& handles,
    const RoutePreviewChoice& choice,
    std::vector<djmeta::AnalysisResult>& analyses,
    djmeta::RulesTextSnapshot& captured_rules) {

    const auto loaded = load_rules_text();
    const auto rules = djmeta::parse_ruleset_json(loaded.json);
    // Source is part of the provenance: fallback to bundled rules or
    // migration to a roaming override invalidates existing previews.
    const djmeta::RulesTextSnapshot starting_rules{loaded.json, loaded.source_label};

    // Multiple virtual subsongs from the SAME external CUE all refer to
    // one physical, read-only carrier. Probe its bytes/version once per
    // distinct path, never once per subsong or as a writable audio file.
    std::map<std::string, HostFileObservation> cue_source_probes;
    std::map<std::string, std::size_t> count_per_path;
    for (t_size i = 0; i < handles.get_count(); ++i)
        ++count_per_path[std::string(handles[i]->get_path())];

    std::vector<PreviewEntry> entries;
    entries.reserve(static_cast<std::size_t>(handles.get_count()));
    for (t_size i = 0; i < handles.get_count(); ++i) {
        const metadb_handle_ptr handle = handles[i];
        const auto info_ref = handle->get_info_ref();
        const file_info& info = info_ref->info();
        const auto original = metadata_from_file_info(info);
        auto result = djmeta::Engine{}.analyze(
            original, rules.rules, rules.revision);
        // FileOps always uses only explicitly accepted/manual values. SAFE
        // remains visible as a suggestion in Review, not an implicit rename.
        auto staged = djmeta::project_explicit_review_decisions(original,result);

        PreviewEntry entry;
        entry.handle = handle;
        entry.input_fingerprint = result.input_fingerprint;
        entry.staged = std::move(staged.document);
        entry.input.source_path = handle->get_path();
        entry.input.physical_id = handle->get_path();
        entry.input.profile = choice.display_name;
        entry.input.destination_root = choice.destination_root;
        entry.route_expression = choice.titleformat_expression;
        entry.input.semantic_proposals_pending = staged.unresolved_semantic > 0;
        // Top-level subsong and raw-path uniqueness are only preliminary.
        // A real read-only OS+foobar probe supplies physical identity. This
        // prevents hardlinked files at different paths from being treated as
        // independent physical operations.
        const bool candidate = handle->get_subsong_index() == 0 &&
            count_per_path[entry.input.source_path] == 1;
        const bool external_cue = is_external_cue_locator(entry.input.source_path);
        if (candidate || external_cue) {
            HostFileObservation probe;
            if (external_cue) {
                const auto [it, inserted] =
                    cue_source_probes.try_emplace(entry.input.source_path);
                if (inserted)
                    it->second = probe_host_file_readonly(entry.input.source_path);
                probe = it->second;
            } else {
                probe = probe_host_file_readonly(entry.input.source_path);
            }
            entry.source_probe_detail = probe.detail;
            if (probe.state == HostFileState::ExistingFile) {
                entry.observed_physical_key = probe.host_physical_key;
                entry.observed_source_guard = probe.source_guard;
            }
        } else {
            entry.source_probe_detail =
                "Virtual subsong or duplicate selected foobar source path.";
        }
        // Raw titleformat outcomes are not validated File Operations paths.
        // A filesystem/cuesheet target gate remains permanently unqualified.
        entry.input.filesystem_target_checked = false;
        entry.input.cue_dependencies_checked = false;
        entry.input.physical_source_qualified = false;
        entries.push_back(std::move(entry));
        analyses.push_back(std::move(result));
    }

    std::vector<djmeta::PhysicalSelectionEvidence> evidence;
    evidence.reserve(entries.size());
    for (const auto& entry : entries)
        evidence.push_back({
            entry.handle->get_subsong_index() == 0 &&
                count_per_path[entry.input.source_path] == 1,
            entry.observed_physical_key, entry.observed_source_guard
        });
    const auto checked = djmeta::qualify_physical_selection(evidence);
    TitleformatBatchEvaluator formatter;
    for (std::size_t i = 0; i < entries.size(); ++i) {
        auto& entry = entries[i];
        if (!checked[i].qualified) {
            entry.source_probe_detail = checked[i].reason + ": " +
                entry.source_probe_detail;
            continue;
        }
        entry.input.physical_source_qualified = true;
        entry.input.source_physical_key = entry.observed_physical_key;
        const auto current = entry.handle->get_info_ref();
        entry.input.raw_relative_path = formatter.evaluate(
            entry.handle->get_location(), current->info(), entry.staged,
            choice.titleformat_expression);
    }
    for (const auto& entry : entries) verify_snapshot(entry);
    verify_rules_snapshot(starting_rules);
    captured_rules = starting_rules;
    return entries;
}

// Revalidation is synchronous and read-only. We never replace an open set of
// field decisions merely because foobar selection, playlist or tags changed.
void mark_stale_workspace(PreviewState& state) {
    if (state.retired || state.stale) return;
    state.stale = true;
    hide_plan_review(state);
    if(state.cue_target_job) state.cue_target_job->request_stop();
    hide_precision_page(state);
    if (TabCtrl_GetCurSel(state.tabs)==4) {
        TabCtrl_SetCurSel(state.tabs,0);
        show_preview_page(state.dialog,state,true,true);
    }
    close_studio_precision_cue_generator(state.dialog);
    for (int id : {IDC_METADATA_ACCEPT, IDC_METADATA_REJECT,
                   IDC_METADATA_RESET, IDC_METADATA_USE_VALUE,
                   IDC_BATCH_APPLY_SELECTED, IDC_BATCH_APPLY_VISIBLE, IDC_BATCH_APPLY_ALL,
                   IDC_BATCH_UNDO, IDC_BATCH_COPY_AUDIT,
                   IDC_BATCH_COPY_ISSUES, IDC_BATCH_NEXT_ISSUE,
                   IDC_METADATA_MB_SEARCH, IDC_METADATA_MB_LOAD_RELEASE,
                   IDC_METADATA_DISCOGS_NEXT_PAGE,
                   IDC_ONLINE_INCLUDE_FIELDS,IDC_ONLINE_IGNORE_FIELDS,
                   IDC_ONLINE_RESET_FIELDS, IDC_ONLINE_DATE_TARGET_LABEL,
                   IDC_ONLINE_DATE_TARGET, IDC_ONLINE_WRITE_SELECTED,
                   IDC_METADATA_INSPECT_CUE, IDC_METADATA_GENERATE_CUE,
                   IDC_METADATA_IMPORT_CANDIDATE,IDC_RULE_BROWSER_OPEN})
        EnableWindow(GetDlgItem(state.dialog,id), FALSE);
    SetWindowTextW(state.dialog,L"Music Metadata Studio - STALE snapshot (Read-only)");
    SetDlgItemTextW(state.dialog,IDC_BATCH_HINT,kNativeStaleWorkspaceHint);
}

// Verify the physical source on the UI thread before publishing asynchronous
// provider results. A cached foobar metadb fingerprint alone cannot detect
// replacement on disk. Only the selected track is probed: no batch-wide scan.
void verify_online_source_snapshot(PreviewState& state, const PreviewEntry& entry) {
    const auto version=state.online_context_version.current();
    const auto* entries=state.entries.data();
    const auto count=state.entries.size();
    const auto current=[&] {
        return online_context_current(state,version) &&
            state.entries.data()==entries && state.entries.size()==count;
    };
    const auto require_current=[&] {
        if(!current()) throw std::runtime_error("Source context changed during online validation.");
    };
    require_current();
    const auto path=entry.input.source_path;
    const auto physical_key=entry.observed_physical_key;
    const auto source_guard=entry.observed_source_guard;
    const bool physical=entry.input.physical_source_qualified;
    try {
        verify_snapshot(entry);
#ifdef MMS_DIALOG_DISPATCH_QA
        if(g_qa_destroy_during_online_check && !state.retired) {
            g_qa_destroy_during_online_check=false;
            DestroyWindow(state.dialog);
        }
#endif
        require_current();
        if (!source_guard.empty() || physical || is_external_cue_locator(path)) {
            if (source_guard.empty() || physical_key.empty())
                throw std::runtime_error("Online source lacks a physical identity guard.");
            const auto latest = probe_host_file_readonly(path);
            require_current();
            if (latest.state != HostFileState::ExistingFile ||
                latest.host_physical_key != physical_key ||
                latest.source_guard != source_guard)
                throw std::runtime_error(
                    "Physical source changed during the online lookup. Refresh snapshot.");
        }
        // External/embedded CUE has an independent original raw-text check
        // in each search/release publication path, including virtual subsongs.
    } catch (...) {
        // An old callback must not stale a newer capture after Refresh.
        if(current()) mark_stale_workspace(state);
        throw;
    }
}

// Wake only after the outer source check unwinds. Retain the completed
// job if the message queue refuses a post; another activation/check can
// retry. No polling, second transport, or synchronous result publication.
void repost_deferred_workspace_completions(PreviewState& state) noexcept {
    if(state.retired || state.checking_snapshot) return;
    if(!state.provider_completion_active && state.provider_completion_deferred &&
       PostMessageW(state.dialog,kReadOnlyNetworkDoneMessage,0,0))
        state.provider_completion_deferred=false;
    if(state.deferred_cue_completion && !state.cue_completion_posted)
        state.cue_completion_posted=
            PostMessageW(state.dialog,kDeferredCueTargetDoneMessage,0,0)!=FALSE;
}

void revalidate_workspace(PreviewState& state, bool full_source_check = false) {
    if (state.retired || state.checking_snapshot) return;
    if (state.stale || state.refreshing) {
        repost_deferred_workspace_completions(state);
        return;
    }
    state.checking_snapshot = true;
    state.validation_tab=state.tabs?TabCtrl_GetCurSel(state.tabs):-1;
    const auto selected_source=state.selected_track_index;
    const auto source_count=state.entries.size();
    bool fresh = true;
    try {
        verify_rules_snapshot(state.captured_rules);
        for (std::size_t i = 0; !state.retired && i < state.entries.size(); ++i) {
            // Focus and selected-source online actions avoid fetching
            // file_info for all 54k sources. Batch decisions and Apply still
            // check ALL captured tags and physical guards.
            if (!native_workspace_should_validate_entry(
                    i, selected_source, source_count,
                    full_source_check))
                continue;
            const auto& entry = state.entries[i];
            verify_snapshot(entry);
#ifdef MMS_DIALOG_DISPATCH_QA
            // Deliver actual nested WM_NCDESTROY at a completed host
            // snapshot boundary, never replace the production verifier.
            if(g_qa_destroy_during_source_check && !state.retired) {
                g_qa_destroy_during_source_check=false;
                DestroyWindow(state.dialog);
            }
#endif
            if(state.retired) break;
            // A virtual external CUE must never bypass stale checks merely
            // because it is NOT a qualified physical audio/write target.
            if (entry.observed_source_guard.empty()) {
                if (is_external_cue_locator(entry.input.source_path))
                    throw std::runtime_error(
                        "External CUE lacks a captured physical source guard.");
                continue;
            }
            const auto latest = probe_host_file_readonly(entry.input.source_path);
            if(state.retired) break;
            if (latest.state != HostFileState::ExistingFile ||
                latest.host_physical_key != entry.observed_physical_key ||
                latest.source_guard != entry.observed_source_guard) {
                throw std::runtime_error("A physical source changed on disk.");
            }
        }
        if(!state.retired) verify_rules_snapshot(state.captured_rules);
    } catch (...) {
        fresh = false;
    }
    // A selected-source pass must never combine two different focus
    // identities, even if a nested host notification escaped the UI veto.
    fresh=fresh && state.selected_track_index==selected_source &&
        state.entries.size()==source_count;
    state.validation_tab=-1;
    state.checking_snapshot = false;
    if(state.retired) return;
    if (!fresh) mark_stale_workspace(state);
    repost_deferred_workspace_completions(state);
}

bool same_physical_selection_entry(
    std::string_view captured_path,unsigned captured_subsong,
    std::string_view requested_path,unsigned requested_subsong) {
    return captured_path==requested_path &&
           captured_subsong==requested_subsong;
}

bool same_workspace_selection(const PreviewState& state,
                              const metadb_handle_list& handles) {
    if (handles.get_count() != state.entries.size()) return false;
    for (t_size i=0;i<handles.get_count();++i) {
        const auto& old = state.entries[static_cast<std::size_t>(i)].handle;
        if (!same_physical_selection_entry(
                old->get_path(),old->get_subsong_index(),
                handles[i]->get_path(),handles[i]->get_subsong_index()))
            return false;
    }
    return true;
}

// Help and the default-No Refresh prompt are owned, synchronous dialogs.
// A return from either is not an external activation or permission to
// discard dirty rule input. The original source/rules fence still wins.
int run_owned_receipt_modal(PreviewState& state,const std::function<int()>& invoke) {
    if(state.receipt_modal_active) return IDCANCEL;
    if(!state.plan_review_visible) return invoke();
    const NativeWorkflowAuditFence fence(state);
    fence.require_current();
    const int modal_tab=state.tabs?TabCtrl_GetCurSel(state.tabs):-1;
    if(modal_tab<0 || modal_tab>4)
        throw std::invalid_argument("Review tab changed; reopen the preview.");
    struct ReceiptModalScope {
        PreviewState& state;
        ReceiptModalScope(PreviewState& value,int tab):state(value) {
            state.receipt_modal_tab=tab;
            state.receipt_modal_active=true;
        }
        ~ReceiptModalScope() {
            state.receipt_modal_active=false;
            state.receipt_modal_tab=-1;
        }
    } scope(state,modal_tab);
    const int answer=invoke();
    // Yes on Refresh takes its existing explicit reload path. Help and No
    // must verify the live receipt before preserving it, including a fresh
    // full File plan report (not just cached target observations).
    if(answer!=IDYES && !state.retired && g_workspace_owner==fence.lease &&
       g_workspace==fence.dialog && state.plan_review_visible) {
        try {
            fence.require_current();
            if(!state.tabs || TabCtrl_GetCurSel(state.tabs)!=modal_tab)
                throw std::invalid_argument("Review tab changed during owned dialog.");
            revalidate_workspace(state,true);
            if(!state.retired && state.plan_review_visible) {
                fence.require_current();
                if(!state.tabs || TabCtrl_GetCurSel(state.tabs)!=modal_tab)
                    throw std::invalid_argument("Review tab changed during source validation.");
                if(!state.rule_report_visible) show_workflow_audit(state.dialog,state,true);
            }
        } catch(...) {
            if(!state.retired && g_workspace_owner==fence.lease && g_workspace==fence.dialog) {
                hide_plan_review(state);
                SetDlgItemTextW(state.dialog,IDC_BATCH_HINT,L"Review evidence changed; reopen the preview. No writes.");
            }
        }
    }
    return answer;
}

void refresh_workspace_snapshot(PreviewState& state) {
#if defined(MMS_ENABLE_PHYSICAL_WRITES)
    if(state.physical_write_pending->load())
        throw std::runtime_error(
            "Wait for the pending physical write result before refreshing.");
#endif
    const HWND dialog=state.dialog;
    const auto generation=state.workspace_generation;
    const auto owner=reinterpret_cast<LONG_PTR>(&state);
    if (run_owned_receipt_modal(state,[&] { return MessageBoxW(dialog,
            L"Reload the tracks already open in Music Metadata Studio?\n\n"
            L"All preview decisions, MusicBrainz hits, pasted comparisons and "
            L"file-location plans will be discarded.\n\n"
            L"To work on different tracks, close Studio and open it again "
            L"from their foobar context menu.\n\n"
            L"No music files or tags will be changed.",
            L"Refresh preview only",MB_ICONQUESTION|MB_YESNO|MB_DEFBUTTON2); })
        != IDYES) return;
    // MessageBox pumps messages. The old model may already be destroyed;
    // inspect only captured scalars and live HWND identity before touching it.
    if(!IsWindow(dialog) || g_workspace!=dialog || g_workspace_generation!=generation ||
       GetWindowLongPtrW(dialog,GWLP_USERDATA)!=owner) return;
    hide_plan_review(state);
    hide_precision_page(state);
    if (TabCtrl_GetCurSel(state.tabs)==4) TabCtrl_SetCurSel(state.tabs,0);
    close_studio_precision_cue_generator(state.dialog);
    // Declining Refresh must never cancel an unrelated in-flight lookup.
    invalidate_online_request(state);
    state.refreshing=true;
    try {
        // Refresh replaces captured metadata, not user-authored search text.
        // Keep its selected physical track so the manual query stays bound to
        // the same source instead of silently moving to row zero.
        const auto selected_before_refresh=state.selected_track_index;
        const auto query_before_refresh=read_control(
            state.dialog,IDC_METADATA_MB_QUERY);
        const bool preserve_manual_query=
            !djmeta::should_replace_auto_online_query(
                query_before_refresh,state.auto_search_text,false);
        const RoutePreviewChoice choice=read_choice(state.dialog);
        metadb_handle_list handles;
        for (const auto& entry: state.entries) handles.add_item(entry.handle);
        // Build the replacement fully before touching the displayed snapshot.
        PreviewState next;
        next.current_choice=choice;
        next.entries=capture_preview(handles,choice,next.analyses,next.captured_rules);
        next.metadata_rows=djmeta::describe_metadata_diffs(next.analyses);
        next.metadata_row_index=djmeta::index_track_diffs(
            next.metadata_rows,next.entries.size());
        for (const auto& analysis: next.analyses)
            next.review_decisions.emplace_back(analysis.proposals.size());
        for (const auto& entry: next.entries) {
            next.source_labels.push_back(entry.input.source_path);
            const auto name=readable_track_name(entry.input.source_path);
            next.cached_track_sort_labels.push_back(name);
            next.cached_track_names.push_back(from_utf8(name));
        }
        refresh_review_summaries(next);
        state.entries.swap(next.entries);
        // Every decision and receipt belongs to the old capture, even if
        // the refreshed physical identities and route strings are identical.
        // Context cancellation above protects callbacks; it intentionally
        // does not clear an explicitly included online edition on its own.
        state.online_included_fields.clear();
        state.online_date_targets.clear();
        state.online_field_preview.reset();
        state.online_physical_edition.reset();
        state.online_field_snapshot.reset();
        state.online_edition_source=(std::numeric_limits<std::size_t>::max)();
        state.cue_postimage_discogs=false;
        state.cue_return.reset();
        state.next_cue_cursor=0;
        state.cue_inspections.receipts.clear();
        state.cue_inspections.observe({});
        // A refreshed source snapshot must never inherit a preview rollback
        // or any stale user decisions from the previous captured batch.
        state.last_preview_undo.reset();
        // A new captured batch must not inherit an old ListView selection,
        // even if its first history sequence is also 1.
        if(state.history_list) ListView_DeleteAllItems(state.history_list);
        state.history_view_order.clear();
        state.history_visible_sequences.clear();
        state.preview_history.clear();
        EnableWindow(GetDlgItem(state.dialog,IDC_BATCH_UNDO),FALSE);
        state.analyses.swap(next.analyses);
        state.metadata_rows.swap(next.metadata_rows);
        std::swap(state.metadata_row_index,next.metadata_row_index);
        state.review_decisions.swap(next.review_decisions);
        state.track_summaries.swap(next.track_summaries);
        state.source_labels.swap(next.source_labels);
        state.cached_track_sort_labels.swap(next.cached_track_sort_labels);
        state.cached_track_names.swap(next.cached_track_names);
        state.captured_rules=std::move(next.captured_rules);
        state.current_choice=std::move(next.current_choice);
        state.candidate_rows.clear();
        state.candidate_view_order.clear();
        state.musicbrainz_results.clear();
        state.discogs_results.clear();
        state.discogs_master_id=0;
        state.discogs_master_page=state.discogs_master_pages=0;
        state.discogs_result_page=state.discogs_result_pages=0;
        state.discogs_result_first_path.clear();
        state.discogs_result_identity.clear();
        state.discogs_result_strategy.clear();
        state.discogs_result_attempt_index=state.discogs_result_attempt_total=0;
        state.discogs_direct_edition.reset();
        state.discogs_live_view=false;
        state.discogs_search_was_cue=false;
        state.musicbrainz_detail_groups.clear();
        state.musicbrainz_original_title.clear();
        state.musicbrainz_original_artist.clear();
        state.musicbrainz_page_one_path.clear();
        state.musicbrainz_page_identity.clear();
        state.musicbrainz_page_strategy.clear();
        state.musicbrainz_result_page=0;
        state.musicbrainz_page_attempt_total=0;
        state.musicbrainz_more_pages=false;
        state.musicbrainz_page_cue_mode=false;
        state.musicbrainz_page_cue_before.clear();
        state.musicbrainz_page_originals={};
        state.auto_search_text.clear();
        state.search_plan= {};
        state.search_plan_identity.clear();
        state.search_attempt_index=0;
        state.musicbrainz_has_published_attempt=false;
        state.musicbrainz_published_attempt_index=0;
        state.last_musicbrainz_stage_empty=false;
        state.search_attempt_notice.clear();
        state.auto_search_track=(std::numeric_limits<std::size_t>::max)();
        SetDlgItemTextW(state.dialog,IDC_METADATA_MB_QUERY,
            preserve_manual_query ? query_before_refresh.c_str() : L"");
        state.musicbrainz_live_view=false;
        state.musicbrainz_release_loaded=false;
        state.cue_inspection_mode=false;
        state.cue_candidate_comparison_mode=false;
        state.candidate_source_index=(std::numeric_limits<std::size_t>::max)();
        state.selected_track_index=selected_before_refresh<state.entries.size()
            ? selected_before_refresh : 0;
        state.focused_track_index=(std::numeric_limits<std::size_t>::max)();
        clear_track_name_query(state);
        state.track_discovery=djmeta::TrackDiscovery::All;
        state.next_issue_cursor=0;
        state.focused_metadata_rows.clear();
        state.track_view_order.clear();
        state.cached_name_order_ascending.clear();
        state.cached_name_order_descending.clear();
        state.metadata_view_order.clear();
        state.metadata_view_group.clear();
        state.review_group_counts={};
        state.view_order.clear();
        state.stale=false;
        prefill_musicbrainz_query(state);
        SetWindowTextW(state.dialog,L"Music Metadata Studio - Prepare Tracks (Read-only)");
        update_table(state);
        update_master_table(state);
        // Only publish controls once the source-order table and native
        // projections are complete. All pages now see the same fresh gate.
        state.refreshing=false;
        for (int id : {IDC_METADATA_ACCEPT, IDC_METADATA_REJECT,
                       IDC_METADATA_RESET, IDC_METADATA_USE_VALUE,
                       IDC_BATCH_COPY_AUDIT, IDC_BATCH_COPY_ISSUES})
            EnableWindow(GetDlgItem(state.dialog,id), TRUE);
        if(TabCtrl_GetCurSel(state.tabs)==3)
            show_history_page(state.dialog,state);
        else show_preview_page(state.dialog,state,state.show_metadata,state.show_candidate);
        set_joint_preview_hint(state,
            L"Snapshot refreshed. Previous candidate results and decisions discarded. "
            L"Read-only: nothing was written.");
    } catch (...) {
        // Cancellation/overlay retirement and a partial model replacement
        // must never leave the old dispatch gates apparently fresh.
        state.refreshing=false;
        mark_stale_workspace(state);
        throw;
    }
}

// Native context help, using HWND-owned tooltip storage and static immutable
// descriptions. No extra settings files, background requests or UI framework.
void install_workspace_tooltips(PreviewState& state) {
    const HWND dialog=state.dialog;
    const HWND tips=CreateWindowExW(0,TOOLTIPS_CLASSW,nullptr,
        WS_POPUP|TTS_NOPREFIX,
        CW_USEDEFAULT,CW_USEDEFAULT,CW_USEDEFAULT,CW_USEDEFAULT,
        dialog,nullptr,core_api::get_my_instance(),nullptr);
    if (!tips) throw std::runtime_error("Cannot initialize native tooltips.");
    state.help_tooltips=tips;
    SendMessageW(tips,TTM_SETMAXTIPWIDTH,0,MulDiv(340,current_dpi(dialog),96));
    SendMessageW(tips,TTM_SETDELAYTIME,TTDT_INITIAL,600);
    SendMessageW(tips,TTM_SETDELAYTIME,TTDT_RESHOW,200);
    SendMessageW(tips,TTM_SETDELAYTIME,TTDT_AUTOPOP,5200);
    struct HelpText { int id; const wchar_t* text; };
    const HelpText texts[] = { // static-lifetime literal text, dynamic provider ID
        {IDC_BATCH_TABS,L"Find and compare, Review proposals, Plan file locations, History and Precision CUE share this workspace. Mark 1-8 physical MP3s in Find before Preview CUE. No writes."},
        {IDC_BATCH_GUIDE,L"Follow the current page's next step. Online matches are evidence, never approved edits. In Find/Review, drag the divider or use Ctrl+Shift+arrows to resize the panes."},
        {IDC_METADATA_TRACK_LIST,L"Find tab: double-click/Enter searches MusicBrainz or Discogs, or opens Crates in Beatport mode using full TITLE and qualified ARTIST credits where available. Other tabs only navigate to Find without launching an online action."},
        {IDC_METADATA_MB_QUERY,L"Enter explicitly searches MusicBrainz, Discogs or a public Beatport URL; Escape cancels a pending lookup, otherwise closes Studio. IME editing is preserved. MusicBrainz TITLE searches recordings; album: NAME searches releases. Exact release URLs compare qualified physical tracks read-only. CUEs require Inspect CUE."},
        {IDC_METADATA_ONLINE_PROVIDER,L"MusicBrainz and Discogs use official APIs. Beatport + Crates supports single public Beatport URLs, lawful clipboard evidence and a hand-off to the public Crates browser; no logged-in API impersonation."},
        {IDC_METADATA_DISCOGS_TOKEN_LABEL,L"Discogs token only lives in this password control."},
        {IDC_METADATA_DISCOGS_TOKEN,L"Personal Discogs API token. Not saved, logged, embedded or copied into URLs."},
        {IDC_METADATA_MB_SEARCH,native_search_action_tooltip(
            state.discogs_provider_selected,state.beatport_offline_selected)},
        {IDC_METADATA_DISCOGS_NEXT_PAGE,L"Discogs: explicitly load one more page. Beatport: Find in Crates opens a public search with full TITLE/mix plus qualified ARTIST credits when available (otherwise TITLE only). Clipboard is unchanged on success; a failed browser launch copies the query as a fallback. No credentials, cookies or audio files are transferred."},
        {IDC_METADATA_MB_LOAD_RELEASE,L"Inspect a verified exact edition, or add another structured clipboard source to a selected pasted physical comparison. Pasted evidence is unverified and read-only; Import clipboard starts a new comparison. MusicBrainz physical releases are comparison-only; unmatched track credits remain blocked."},
        {IDC_ONLINE_INCLUDE_FIELDS,L"Include highlighted exact edition album fields or independently verified release-track credits in a detached preview. No files are changed."},
        {IDC_ONLINE_IGNORE_FIELDS,L"Remove highlighted edition fields from the in-memory preview. Existing tags remain intact."},
        {IDC_ONLINE_RESET_FIELDS,L"Clear every included online field for this exact edition. Does not modify any file or saved metadata."},
        {IDC_ONLINE_WRITE_SELECTED,L"QA-only: submit the exact displayed physical tag differences for this one verified file after a separate final confirmation. No CUE or file move."},
        {IDC_METADATA_GENERATE_CUE,L"Mark 1-8 visible qualified physical MP3s in the Find source grid (Ctrl/Shift selection). Sort/filter preserves source identities; hidden and unmarked sources are excluded. Read-only preview; creation locked."},
        {IDC_METADATA_INSPECT_CUE,L"Inspect original CUE metadata, structure, FILE sources and sidecar actions. Double-click/Enter a linked FILE routing row to jump to its exact physical source, or the carrier row to stage its sidecar action in File locations. No file changes."},
        {IDC_METADATA_IMPORT_CANDIDATE,L"Import structured clipboard evidence for Beatport/Crates, MusicBrainz, Discogs, Deezer or Spotify. Manual @provider claims are unverified, even if an ID is supplied. No authentication claim, tag change or file write."},
        {IDC_METADATA_LIST,L"Select a candidate or proposed change to inspect its source and status."},
        {IDC_METADATA_MB_DETAILS,L"Read-only field evidence: click a header to sort without changing source identities. Right-click or Ctrl+C copies provenance and ordered values. For a structured pasted physical candidate, right-click Add another pasted source to compare providers."},
        {IDC_ONLINE_DATE_TARGET_LABEL,L"Do not infer an edition date from your current physical DATE."},
        {IDC_ONLINE_DATE_TARGET,L"Choose a tag for each verified release date. DATE keeps only the four-digit year (YYYY); RELEASEDATE and DATE_RAW keep the full ISO date. PAIR stages Master -> ORIGINALDATE (or year-only DATE) plus Edition -> RELEASEDATE. Memory-only preview, no file write."},
        {IDC_METADATA_FILTER,L"Limit normalization review to music, extended or all tags. In source/detail lists, Ctrl+Shift+Left/Right resizes the divider; Ctrl+Shift+Home resets it."},
        {IDC_METADATA_TAG_QUERY,L"Filter original tag FIELD NAMES by literal text. ASCII case is ignored; non-ASCII text is exact. Values, duplicate fields and ordered multivalues remain intact. Ctrl+A and Copy include only displayed fields; this never filters or approves normalization proposals."},
        {IDC_METADATA_TAG_CLEAR,L"Clear the original field-name query. Hidden field selections are not restored; original tags and review decisions remain unchanged."},
        {IDC_METADATA_NAME_QUERY,L"Literal filename substring, combined with the Tracks status filter. ASCII case is ignored; non-ASCII text is exact. Hidden tracks are excluded from visible/selected review actions. No search request or metadata change."},
        {IDC_METADATA_NAME_CLEAR,L"Clear only the filename query. The current Tracks status filter remains active; hidden selections are not restored."},
        {IDC_METADATA_TRACK_FILTER,L"Review queue: all, proposals, pending REVIEW, pending any, staged edits, completed review, or no proposals. Filtering never changes source files or approvals."},
        {IDC_METADATA_REVIEW_SCOPE,L"Review selected changes/tracks, all tracks, visible queue, or one selected field across visible/all qualified physical tracks. Bulk Manual applies one scalar value per source; multivalues/duplicate fields/CUE are excluded. Default-No confirmation; preview only."},
        {IDC_METADATA_ACCEPT,L"Mark chosen rule proposals as accepted in memory. No music file is written."},
        {IDC_METADATA_REJECT,L"Reject chosen local rule proposals in memory, without changing source files."},
        {IDC_METADATA_RESET,L"Restore pending decisions for selected local proposals, preview only."},
        {IDC_METADATA_MANUAL_INPUT,L"Enter a replacement value for exactly one selected local rule proposal."},
        {IDC_METADATA_USE_VALUE,L"Use the entered value for one proposal or the selected scalar field across visible/all qualified physical tracks. Bulk requires default-No confirmation; no writes."},
        {IDC_METADATA_VISIBLE_WHITESPACE,L"Display tabs, spaces and other invisible characters visibly; original tags remain unchanged."},
        {IDC_BATCH_LIST,L"Proposed source-to-target rows. Right-click one physical source to inspect its uniquely linked, previously inspected CUE carrier. Multiple or stale CUE links are not guessed. Final foobar File Operations targets remain unqualified."},
        {IDC_BATCH_HISTORY_LIST,L"Last 256 session actions. Double-click to inspect; Ctrl+C copies the selected action, right-click copies filtered actions. Never replay or write."},
        {IDC_BATCH_HISTORY_FILTER,L"Filter session actions. Double-click/Enter on a CUE event opens only its still-current report; older previews and approvals are never restored. For CUE previews, Tracks counts physical mixes and Items counts catalog tracks. Counts are action touches, not executed writes; source order and event identities remain unchanged."},
        {IDC_BATCH_HISTORY_SOURCE,L"Optional physical source number (1-based). Only actions on that exact single source are shown and copied; multi-track summaries cannot be attributed to one track. Clear to see all."},
        {IDC_BATCH_LOCATION_FILTER,L"Display-only full-batch raw route and staged FileAction queues: BLOCKED, RAW ONLY or SKIP. Selected/visible previews use only visible original source IDs; Preview all and Audit include hidden rows. No final FileOps/CUE approval."},
        {IDC_BATCH_FILE_ACTION,L"Explicit action intent for the next selected/visible/all preview: Move, Copy, Rename or No file action. Each track retains its own intent; Rename awaits verified same-parent host destination. Nothing is executed."},
        {IDC_BATCH_BACK_TO_CUE,L"Return to the original CUE carrier and reread its full physical FILE reference and sidecar action evidence. Rechecks all sources; never writes files."},
        {IDC_BATCH_NEXT_CUE,L"Open the next uninspected, stale or blocked external CUE carrier from original source order. Reread FILE dependencies on demand. No online search or writer."},
        {IDC_BATCH_PROFILE_PICKER,L"Choose a built-in or saved route, or type a new name. Saved templates do not approve files."},
        {IDC_BATCH_PROFILE_RENAME,L"Select a saved custom route, edit its name in the picker, then Rename. Only the saved name changes; destination, expression and current batch stay unchanged. Built-ins and duplicate names are protected."},
        {IDC_BATCH_PROFILE_SAVE,L"Save this name, destination and Title Formatting expression in the foobar profile. Existing names require default-No confirmation. Preview again for RAW routes."},
        {IDC_BATCH_PROFILE_DELETE,L"Delete only a saved custom route after default-No confirmation. Built-in Singles/Alben/Livesets are immutable."},
        {IDC_BATCH_PROFILE_COPY,L"Copy all saved custom templates to Windows clipboard for another foobar profile. Includes destination roots; never share publicly."},
        {IDC_BATCH_PROFILE_PASTE,L"Paste a versioned template collection from Windows clipboard; validate every route and confirm all changes (default No). No files are changed."},
        {IDC_BATCH_DESTINATION,L"Destination root for the preview only. No folder is created."},
        {IDC_BATCH_PATTERN,L"foobar Title Formatting pattern for preview file names only. Actual paths are not yet validated."},
        {IDC_BATCH_APPLY_SELECTED,L"Preview selected visible physical sources only; full-batch recheck, no writes."},
        {IDC_BATCH_APPLY_VISIBLE,L"Preview all currently visible filtered File queue rows; hidden rows excluded, no writes."},
        {IDC_BATCH_APPLY_ALL,L"Preview every captured source, including hidden File queue rows; no writes."},
        {IDC_BATCH_REFRESH,L"Reload the original selection after a confirmation. Discards pending decisions, search hits and routing previews. Does not import a different selection."},
        {IDC_BATCH_HELP,L"Open the walkthrough of all five workspace views and explain what each can and cannot do."},
        {IDC_RULE_BROWSER_OPEN,L"Inspect captured normalization rules in execution order. No rules or review decisions change."},
        {IDC_RULE_BROWSER_FILTER,L"Show all, enabled or disabled captured rules. Apply filter to refresh the read-only list."},
        {IDC_RULE_BROWSER_QUERY,L"Filter the captured rule inventory by literal text. Enter applies the filter; Escape returns to Review. No rules change."},
        {IDC_RULE_BROWSER_SEARCH,L"Validate the current review and show matching captured rules. No rule is installed."},
        {IDC_RULE_BROWSER_DETAIL,L"Read the selected captured rule or inventory overview. No active rules or tags are changed."},
        {IDC_RULE_DRAFT_REPLACEMENT,L"Edit only the detached disabled REVIEW draft replacement. Enter previews impact; Escape returns to Review without installing or copying a rule."},
        {IDC_RULE_DRAFT_PREVIEW,L"Recheck the captured sources and preview the current detached replacement. No active rule changes."},
        {IDC_RULE_DRAFT_RESET,L"Restore the original detached replacement and recheck its impact. No active rule changes."},
        {IDC_RULE_DRAFT_COPY,L"Copy the freshly validated disabled REVIEW draft as JSON. This does not install a rule."},
        {IDC_BATCH_AUDIT,L"Recheck the whole batch and show the scrollable read-only metadata, File plan and CUE review in Studio. Back to files restores the existing selection. No approval."},
        {IDC_BATCH_NEXT_ISSUE,L"Navigate to pending REVIEW/CONFIDENT/SAFE proposals and raw route blockers; never searches, approves or writes."},
        {IDC_BATCH_COPY_AUDIT,L"Recheck every captured physical source and copy all source-order audit rows, including 54k+ libraries. No paths, tags, tokens or write approval."},
        {IDC_BATCH_COPY_ISSUES,L"Recheck the WHOLE batch, then copy only source rows needing attention: staged changes, pending decisions, raw conflicts or unqualified FileOps/CUE. Hidden rows are still validated. No writes."},
        {IDC_BATCH_UNDO,L"Undo the last local Accept/Reject/Manual or file route preview in memory. Up to 4096 affected tracks; no file writes or persisted approvals."},
        {IDCANCEL,L"Close the workspace without writing tags, CUE data or music files."}
    };
    for (const auto& item : texts) {
        // Tables have native row-specific infotips. Registering another
        // whole-table tracking tooltip caused 'stuck' explanatory overlays.
        if (item.id==IDC_METADATA_TRACK_LIST || item.id==IDC_METADATA_LIST ||
            item.id==IDC_BATCH_LIST || item.id==IDC_METADATA_MB_DETAILS)
            continue;
        const HWND child=GetDlgItem(dialog,item.id);
        if (!child) continue; // Optional page control absent on older hosts.
        TOOLINFOW tool{};
        tool.cbSize=TTTOOLINFOW_V2_SIZE;
        tool.uFlags=TTF_IDISHWND|TTF_SUBCLASS;
        tool.hwnd=dialog;
        tool.uId=reinterpret_cast<UINT_PTR>(child);
        tool.lpszText=const_cast<LPWSTR>(item.text);
        if (!SendMessageW(tips,TTM_ADDTOOLW,0,reinterpret_cast<LPARAM>(&tool)))
            throw std::runtime_error("Native tooltip registration failed.");
    }
}

void dismiss_workspace_tooltips(PreviewState& state) {
    native_workspace_pop_tooltips(state.help_tooltips,
        {state.metadata_track_list,state.metadata_list,
         state.musicbrainz_details,state.list,state.history_list,
         GetDlgItem(state.dialog,IDC_RULE_BROWSER_LIST)});
    // The embedded CUE page owns its own native tooltip HWNDs. Forward the
    // outer activation/close/cancel policy to the exact surviving child.
    if(!state.retired && g_workspace==state.dialog)
        dismiss_studio_precision_cue_tooltips(state.dialog);
}

// Tool info is HWND-identified exactly as when initially registered.
// A provider switch updates its text in place and dismisses any prior popup.
void update_workspace_search_tooltip(PreviewState& state) {
    const HWND child=GetDlgItem(state.dialog,IDC_METADATA_MB_SEARCH);
    if(!state.help_tooltips || !child) return;
    TOOLINFOW tool{};
    tool.cbSize=TTTOOLINFOW_V2_SIZE;
    tool.uFlags=TTF_IDISHWND|TTF_SUBCLASS;
    tool.hwnd=state.dialog;
    tool.uId=reinterpret_cast<UINT_PTR>(child);
    tool.lpszText=const_cast<LPWSTR>(native_search_action_tooltip(
        state.discogs_provider_selected,state.beatport_offline_selected));
    SendMessageW(state.help_tooltips,TTM_UPDATETIPTEXTW,0,
                 reinterpret_cast<LPARAM>(&tool));
    dismiss_workspace_tooltips(state);
}

void show_workspace_help(HWND dialog) {
    show_native_workspace_help(dialog,core_api::get_my_instance(),
        L"1. Find & compare\n"
        L"Select a track on the left. Its TITLE is already in the search box. "
        L"Choose Discogs or MusicBrainz and click Search. Discogs tries "
        L"the next bounded official strategy automatically only on zero hits; "
        L"click Search again to broaden even when results are present. "
        L"Paste an exact HTTPS Discogs release URL to inspect its edition directly. "
        L"Discogs search and release lookups use an isolated network worker, "
        L"so browsing and playback remain responsive during HTTPS. "
        L"Select a result to compare original and suggested fields below. "
        L"For physical audio, type album: Album Name to find releases, or "
        L"paste an exact MusicBrainz release URL. Its tracklist is read-only "
        L"evidence, never permission to import/write tags. For CUE, click "
        L"Inspect CUE first to compare its original contents.\n\n"
        L"2. Review proposals\n"
        L"See the separate normalization suggestions generated by the local "
        L"rule engine. Accept, Reject and Use value only change the preview. "
        L"Choose All original tags to inspect unchanged physical textual tags. Sort Field or Original; "
        L"Ctrl+A and Ctrl+C select/copy originals with their ordered values and field numbers, without review decisions. "
        L"Use Ctrl+A or Select visible proposals to select this track's visible values; "
        L"group headers and collapsed values are excluded. "
        L"Right-click Show pending proposals only to hide decided fields without changing the full preview or track/batch action scopes. "
        L"Browse rules opens the captured rule inventory. Choose a filter and Apply filter, then select a rule to inspect it. "
        L"Right-click a qualifying correction proposal to edit a detached rule draft; Preview impact then Copy JSON exports a disabled REVIEW draft, never installs it. "
        L"Press Ctrl+C or right-click to copy original, "
        L"rule proposal, current preview, rule reasons and decisions for review. "
        L"Copy never accepts or writes metadata; group headings are not proposals. "
        L"Online hits are NOT automatically imported as tag edits. "
        L"Discogs shows linked master and edition dates separately; "
        L"choose a tag for each or PAIR to preview both in one click.\n\n"
        L"Beatport + Crates is not an authorized catalog API. On Find, "
        L"double-click/Enter on a physical track to open Crates in your "
        L"browser with its ARTIST + full TITLE search already applied. "
        L"Only the search query enters the public browser URL; you choose "
        L"the actual release/track. Clipboard stays unchanged on success. "
        L"Load Beatport URL fetches ONE exact public track page only after "
        L"your explicit click, without login, cookies or API impersonation. "
        L"Alternatively select Import clipboard for lawfully supplied "
        L"@beatport-track-json on the first line, followed by track JSON. "
        L"Neither browser hand-off nor clipboard intake writes files. "
        L"Physical title, artist, version, ISRC and duration are compared. "
        L"Deezer and Spotify currently have no authenticated live lookup in "
        L"Studio. To compare facts you personally verified there, choose "
        L"Import clipboard with a plain-text candidate: "
        L"@provider=deezer (or spotify), then @id=track:NUMBER, then "
        L"TITLE=... and ARTIST=... on separate lines. Explicit dates use "
        L"DATE@digital=YYYY-MM-DD. These fields are labeled Pasted, never "
        L"official API evidence, and cannot silently change physical tags. "
        L"To compare more providers, select the pasted source group, copy the next structured @provider candidate, "
        L"then choose Add pasted source (also available in the field comparison context menu). "
        L"One per supported provider (Beatport, Crates, Discogs, Deezer, MusicBrainz); "
        L"same/different values do not prove a recording match. Date scopes stay separate. "
        L"Import clipboard starts a new comparison. "
        L"For a single Crates recording, open a track detail page and run "
        L"scripts/crates-copy-visible-track-facts.js as a bookmarklet. "
        L"For an entire release including its catalog number and tracklist, "
        L"open the release page and run "
        L"scripts/crates-copy-visible-release-facts.js. Select Import clipboard "
        L"to review @crates-public-track or @crates-public-release evidence. "
        L"The source remains Crates and its visible Date is NOT assumed to be "
        L"a qualified edition or recording date. "
        L"Alternatively @beatport-track-facts accepts explicitly typed "
         L"TITLE/ARTIST/VERSION/DURATION=MM:SS and other visible factual "
         L"fields with @provider=beatport and @id=track:NNN. "
         L"To compare an exact Beatport edition, paste @beatport-release-json "
         L"then the release detail JSON, then @beatport-tracks-json and its "
         L"complete track page. Incomplete or foreign pages fail closed. "
         L"Physical and inspected CUE tracks get independent, read-only "
         L"mix/identity evidence; no CUE ordinal is inferred from order. "
         L"Mismatches are blocked.\n\n"
        L"3. Plan file locations\n"
        L"Choose a routing profile, destination, naming expression and file action. "
        L"Preview selected uses marked visible rows; Preview visible uses the current "
        L"filtered queue; Preview all includes the entire captured selection. "
        L"Paths are provisional; neither moves nor renames are enabled. "
        L"Next issue opens the next pending proposal or raw route finding.\n\n"
        L"4. History\n"
        L"Review the current session's decisions and previews. Double-click or Enter "
        L"opens current evidence, never replays an action or restores consent. "
        L"Ctrl+C copies the selected receipt; right-click offers filtered receipts.\n\n"
        L"Precision CUE (optional)\n"
        L"In Find, mark 1-8 qualified physical MP3s and click Preview CUE. "
        L"Choose the exact album, explicitly assign each disc to an MP3, then "
        L"Preview reviewed mapping. Inspect timing evidence before confirming the "
        L"exact mix / edition. Copy selected disc CUE copies Unicode text only. "
        L"External .cue creation remains locked pending separate owner release. "
        L"Back to Find retains the current session; old or changed source evidence "
        L"cannot authorize copying.\n\n"
        L"Hover over buttons or fields for details. Refresh snapshot discards "
        L"pending work and reloads the SAME selected tracks. Close Studio and "
        L"open it again in foobar to work on a different selection.\n\n"
        L"ALL FIVE WORKSPACE VIEWS ARE PREVIEW-ONLY: audio files, CUE, tags "
        L"and timestamps are never changed by these actions.");
}

// Only immutable path/token strings cross into the worker. The thread has
// no access to foobar SDK, HWND controls, MetadataDocument or CUE bytes.
void begin_discogs_network(HWND dialog, PreviewState& state,
                           std::string path, std::string token,
                           PendingDiscogsContext context) {
    if(state.cue_target_job) state.cue_target_job->request_stop();
    if(state.discogs_request || state.musicbrainz_request ||
       state.beatport_public_request)
        throw std::runtime_error("An official provider request is already active.");
    // A worker-owned token is wiped whether WinHTTP succeeds or throws.
    auto transport=[route=std::move(path),secret=std::move(token)](
        std::stop_token cancel) mutable {
        struct Wipe {
            std::string& value;
            ~Wipe(){ if(!value.empty())
                SecureZeroMemory(value.data(),value.size()); }
        } wipe{secret};
        return fetch_discogs_json_readonly(route,secret,cancel);
    };
    context.context_version=state.online_context_version.current();
    auto job=start_readonly_network(dialog,std::move(transport));
    state.discogs_context.emplace(std::move(context));
    state.discogs_request=std::move(job);
    state.online_user_cancel_requested=false;
    update_live_provider_controls(state); // actual native button: Cancel lookup
    EnableWindow(GetDlgItem(dialog,IDC_METADATA_MB_LOAD_RELEASE),FALSE);
    EnableWindow(GetDlgItem(dialog,IDC_METADATA_DISCOGS_NEXT_PAGE),FALSE);
}



// Explicit Crates browser hand-off. The normal browser owns any Beatport
// account login. Only this one local TITLE+ARTIST search phrase crosses via
// the user's clipboard; no cookies, OAuth/session tokens, music paths,
// file bytes, ISRC inventory, or hidden Crates API requests leave foobar.
void copy_crates_search_text(HWND dialog,std::wstring_view query) {
    if(query.empty() || query.size()>200)
        throw std::invalid_argument("Crates clipboard query is invalid");
    if(!native_open_clipboard_bounded(dialog))
        throw std::runtime_error("Clipboard is busy; retry the Crates search copy.");
    struct Close { ~Close(){CloseClipboard();} } closer;
    const auto bytes=(query.size()+1)*sizeof(wchar_t);
    HGLOBAL handle=GlobalAlloc(GMEM_MOVEABLE,bytes);
    if(!handle) throw std::bad_alloc();
    auto* memory=static_cast<wchar_t*>(GlobalLock(handle));
    if(!memory) {
        GlobalFree(handle);
        throw std::runtime_error("Could not prepare Crates search clipboard text");
    }
    std::copy(query.begin(),query.end(),memory);
    memory[query.size()]=L'\0';
    GlobalUnlock(handle);
    if(!EmptyClipboard() || !SetClipboardData(CF_UNICODETEXT,handle)) {
        GlobalFree(handle);
        throw std::runtime_error("Could not copy Crates query to clipboard");
    }
    // System owns handle only after SetClipboardData succeeds.
}
// Explicit, read-only clipboard action. Verify the online/local source
// postimage exactly as Audit batch does before copying the entire source-order
// report. No disk, tags, CUE, or FileOps writer is reachable here.
void copy_workflow_audit(HWND dialog,const PreviewState& state,
                         bool attention_only=false) {
    std::optional<djmeta::WorkflowOnlineSourceCounts> verified_online;
    const auto verified_summary=workflow_audit_summary(state,&verified_online);
    const auto audit=djmeta::audit_workflow_preview(
        state.table,state.analyses,state.review_decisions);
    const auto tsv=attention_only
        ? djmeta::format_workflow_audit_tsv(state.table,audit,verified_online,
              djmeta::WorkflowAuditExportScope::AttentionRows)
        : djmeta::format_workflow_audit_tsv(
              state.table,audit,verified_online);
    const auto file_actions=current_file_action_audit(state,audit);
    const auto ledger=djmeta::format_workflow_file_action_tsv(
        file_actions,attention_only
            ? djmeta::WorkflowAuditExportScope::AttentionRows
            : djmeta::WorkflowAuditExportScope::AllRows);
    if(state.cue_inspections.plan.size()!=state.entries.size())
        throw std::invalid_argument("CUE_QUEUE_EXPORT_PLAN_STALE");
    const auto cue_ledger=state.cue_inspections.export_tsv(
        captured_cue_carriers(state),attention_only);
    const auto report=verified_summary+L"\r\n\r\n"+from_utf8(tsv)+
        L"\r\n"+from_utf8(ledger)+L"\r\n"+from_utf8(cue_ledger);
    native_copy_audit_text_to_clipboard(dialog,report);
    SetDlgItemTextW(dialog,IDC_BATCH_HINT,attention_only
        ? L"Read-only attention audit copied, including current CUE FILE action/risk codes by captured source row. No paths, tags or writes."
        : L"Full read-only audit copied, including per-FILE CUE source/action risks. No music paths, tag values or writes.");
}

void open_crates_for_selected_physical_track(
    HWND dialog,PreviewState& state) {
    if(!state.show_candidate || !state.beatport_offline_selected ||
       state.selected_track_index>=state.entries.size() ||
       state.stale || state.refreshing ||
       state.beatport_public_request || state.discogs_request ||
       state.musicbrainz_request)
        throw std::invalid_argument("Crates search requires a stable selected physical track");
    const auto& entry=state.entries[state.selected_track_index];
    verify_online_source_snapshot(state,entry);
    verify_rules_snapshot(state.captured_rules);
    if(!entry.input.physical_source_qualified ||
       entry.handle->get_subsong_index()!=0 ||
       is_external_cue_locator(entry.input.source_path))
        throw std::invalid_argument("Crates search cannot use a virtual CUE track");
    const auto info=entry.handle->get_info_ref();
    const auto original=metadata_from_file_info(info->info());
    const auto search=djmeta::online::prepare_crates_browser_search(original);
    verify_online_source_snapshot(state,entry);
    const auto url=from_utf8(search.browser_url);
    const HINSTANCE launched=ShellExecuteW(dialog,L"open",url.c_str(),
                                            nullptr,nullptr,SW_SHOWNORMAL);
    if(reinterpret_cast<INT_PTR>(launched)<=32) {
        // Only a failed browser launch needs the original clipboard fallback.
        copy_crates_search_text(dialog,from_utf8(search.search_text));
        throw std::runtime_error(
            "Could not open Crates in the default browser. The search query was copied to clipboard for manual search.");
    }
    // A new deliberate Crates search must not leave an OLD, still-valid
    // Beatport URL in the native query box. Otherwise the next Load click
    // would silently load the previous track instead of the newly copied
    // Crates result, even though the clipboard contains the fresh URL.
    SetDlgItemTextW(dialog,IDC_METADATA_MB_QUERY,L"");
    SetDlgItemTextW(dialog,IDC_BATCH_HINT,
        L"Crates opened with a source-derived TITLE/mix search, using "
        L"qualified ARTIST credits where available. Select "
        L"the exact edition in your browser, then copy its Beatport "
        L"track URL into Load Beatport URL. Clipboard and metadata "
        L"were not changed by this search.");
}

// A Beatport public URL is not a catalog API identity or staging authority.
// Exactly one user-requested page is fetched on an isolated cancellable worker.
void perform_beatport_public_page_lookup(HWND dialog,PreviewState& state) {
    using namespace djmeta::online;
    if(!state.beatport_offline_selected || !state.show_candidate ||
       state.selected_track_index>=state.entries.size())
        throw std::invalid_argument("Select a physical audio track in Beatport mode.");
    if(state.beatport_public_request || state.discogs_request ||
       state.musicbrainz_request)
        throw std::runtime_error("Another provider request is still running.");
    const auto& entry=state.entries[state.selected_track_index];
    verify_online_source_snapshot(state,entry);
    verify_rules_snapshot(state.captured_rules);
    if(!entry.input.physical_source_qualified ||
       entry.handle->get_subsong_index()!=0 ||
       is_external_cue_locator(entry.input.source_path))
        throw std::invalid_argument(
            "Beatport page requires one qualified physical track, not virtual CUE.");
    const auto target=qualify_beatport_public_track_url(
        to_utf8(read_control(dialog,IDC_METADATA_MB_QUERY)));
    const auto info=entry.handle->get_info_ref();
    if(state.cue_target_job) state.cue_target_job->request_stop();
    PendingBeatportPageContext ctx;
    ctx.source_index=state.selected_track_index;
    ctx.context_version=state.online_context_version.current();
    ctx.url=target.canonical_url;
    ctx.originals=metadata_from_file_info(info->info());
    const double seconds=info->info().get_length();
    if(seconds>0 && seconds<=36000)
        ctx.duration_ms=static_cast<std::int64_t>(seconds*1000.0+0.5);
    verify_online_source_snapshot(state,entry);
    auto job=start_readonly_network(dialog,
        [route=ctx.url](std::stop_token stop) {
            return fetch_beatport_public_html_readonly(route,stop);
        });
    state.beatport_public_context.emplace(std::move(ctx));
    state.beatport_public_request=std::move(job);
    state.online_user_cancel_requested=false;
    update_live_provider_controls(state); // actual native button: Cancel lookup
    SetDlgItemTextW(dialog,IDC_BATCH_HINT,
        L"Loading ONE public Beatport page. Access denials stop without "
        L"retry, bypass or changes to your files.");
}
void consume_beatport_public_network(HWND dialog,PreviewState& state) {
    auto job=state.beatport_public_request;
    if(!job || !readonly_network_finished(*job)) return;
    if(job->worker.joinable()) job->worker.join();
    auto ctx=std::move(state.beatport_public_context);
    state.beatport_public_request.reset();
    state.beatport_public_context.reset();
    const auto completion_version=state.online_context_version.current();
    const auto completion_current=[&] {
        return online_context_current(state,completion_version);
    };
    const bool cancelled=state.online_user_cancel_requested;
    state.online_user_cancel_requested=false;
    if(state.online_close_requested) {
        DestroyWindow(dialog);
        return;
    }
    try {
        update_live_provider_controls(state);
#ifdef MMS_DIALOG_DISPATCH_QA
        if(g_qa_provider_completion_hook) {
            auto hook=std::move(g_qa_provider_completion_hook);
            g_qa_provider_completion_hook={};
            hook(state);
        }
#endif
        if(!completion_current()) return;
        if(cancelled) {
            update_metadata_table(state);
            if(!completion_current()) return;
            SetDlgItemTextW(dialog,IDC_BATCH_HINT,
                L"Lookup cancelled. Existing comparisons and review decisions "
                L"were preserved; no files changed.");
            return;
        }
        if(!ctx || !state.online_context_version.matches(ctx->context_version)) {
            update_metadata_table(state);
            return; // provider/track/source changed while HTTP was running
        }
        if(!job->error.empty()) throw std::runtime_error(job->error);
        if(state.stale || state.refreshing || !state.show_candidate ||
           !state.beatport_offline_selected ||
           ctx->source_index>=state.entries.size() ||
           state.selected_track_index!=ctx->source_index)
            throw std::invalid_argument("Public-page request is stale.");
        const auto entry=state.entries[ctx->source_index];
        require_online_context_current(state,ctx->context_version);
        verify_online_source_snapshot(state,entry);
        verify_rules_snapshot(state.captured_rules);
        require_online_context_current(state,ctx->context_version);
        if(!entry.input.physical_source_qualified ||
           entry.handle->get_subsong_index()!=0 ||
           is_external_cue_locator(entry.input.source_path))
            throw std::invalid_argument("Source is no longer qualified audio.");
        const auto info=entry.handle->get_info_ref();
        const auto current=metadata_from_file_info(info->info());
        const double duration=info->info().get_length();
        const auto current_ms=duration>0 && duration<=36000
            ? static_cast<std::int64_t>(duration*1000.0+0.5)
            : std::int64_t{-1};
        if(current!=ctx->originals || current_ms!=ctx->duration_ms)
            throw std::invalid_argument("Original audio metadata/duration changed.");
        const auto record=djmeta::online::parse_beatport_public_html(
            ctx->url,job->response);
        auto reviewed=djmeta::online::review_beatport_user_track(
            current,ctx->duration_ms,record);
        for(auto& row:reviewed.fields) {
            if(djmeta::online::is_local_physical_original(row))
                row.field="Physical / "+row.field;
            else {
                row.field="Beatport Track / "+row.field;
                row.reason="beatport_public_webpage_"+row.reason;
            }
        }
        auto grouped=group_musicbrainz_release_rows(reviewed.fields);
        require_online_context_current(state,ctx->context_version);
        verify_online_source_snapshot(state,entry);
        verify_rules_snapshot(state.captured_rules);
        require_online_context_current(state,ctx->context_version);
        state.candidate_rows=std::move(grouped.summary);
        state.musicbrainz_detail_groups=std::move(grouped.detail);
        state.candidate_source_index=ctx->source_index;
        state.cue_inspection_mode=false;
        state.cue_candidate_comparison_mode=false;
        state.musicbrainz_live_view=true; // grouped browser, not MB authorization
        state.musicbrainz_release_loaded=true;
        state.musicbrainz_kind=djmeta::online::musicbrainz::SearchKind::Recording;
        state.discogs_live_view=false;
        state.online_physical_edition.reset(); // NOT authenticated API data
        state.online_raw_target_observation.reset();
        state.online_field_snapshot.reset();
        state.online_field_preview.reset();
        state.online_included_fields.clear();
        state.online_date_targets.clear();
        state.search_attempt_notice=
            L"Public Beatport HTML (unverified website facts). Independent "
            L"track/mix/ISRC/duration comparison only; never auto-stage or write.";
        update_metadata_table(state);
        if(!online_context_current(state,ctx->context_version)) return;
        // One real user-triggered, source-verified comparison, not a write.
        // Failed, canceled or partial searches do not create history.
        record_preview_history(state,PreviewHistoryKind::BeatportTrack,
            1,1,1,ctx->source_index);
        if(!online_context_current(state,ctx->context_version)) return;
        SetDlgItemTextW(dialog,IDC_BATCH_HINT,
            state.search_attempt_notice.c_str());
    } catch(const std::exception& error) {
        if(!completion_current() || (ctx && !state.online_context_version.matches(ctx->context_version))) return;
        state.search_attempt_notice=L"Beatport public HTML: "+
            from_utf8(error.what())+L" No metadata or files were changed.";
        update_metadata_table(state);
        if(!completion_current()) return;
        SetDlgItemTextW(dialog,IDC_BATCH_HINT,
            state.search_attempt_notice.c_str());
    }
}

// Official Discogs requests share the existing foobar snapshot/rules guards.
// Token is entered in a password-style control and never persisted or logged.
// One deliberate Search starts a bounded official plan: zero-hit responses
// may advance automatically, while nonempty hits require an explicit click.
void perform_discogs_search(HWND dialog, PreviewState& state) {
    using namespace djmeta::online;
    using namespace djmeta::online::discogs;
    if(state.discogs_request || state.musicbrainz_request ||
       state.beatport_public_request)
        throw std::runtime_error("Wait for the previous official provider request.");
    if(!state.show_candidate || state.selected_track_index>=state.entries.size())
        throw std::invalid_argument("Select a qualified audio or CUE source first.");
    const auto& entry=state.entries[state.selected_track_index];
    verify_snapshot(entry);
    verify_rules_snapshot(state.captured_rules);
    const bool cue_mode=is_external_cue_locator(entry.input.source_path) ||
        (state.candidate_source_index==state.selected_track_index &&
         (state.cue_inspection_mode || state.cue_candidate_comparison_mode ||
          (state.discogs_live_view && state.discogs_search_was_cue)));
    djmeta::MetadataDocument originals;
    std::string local_title,local_artist,local_album,local_version,cue_before;
    std::string local_barcode,local_catalog_number;
    if(cue_mode) {
        const auto raw=read_cue_raw_on_demand(entry.handle,entry.input.source_path);
        const auto cue=djmeta::inspect_cue_metadata(raw.raw_text,raw.carrier);
        if(cue.status!=djmeta::CueSyntaxStatus::Parsed)
            throw std::invalid_argument("Discogs CUE search needs a qualified CUE inventory.");
        const auto hints=cue_search_hints(cue);
        local_title=hints.title;
        local_artist=hints.artist;
        local_album=hints.album; // Qualified CUE-global album, not a virtual tag.
        cue_before=raw.raw_text;
    } else {
        if(!entry.input.physical_source_qualified)
            throw std::invalid_argument("Discogs search requires a qualified physical source.");
        const auto info=entry.handle->get_info_ref();
        originals=metadata_from_file_info(info->info());
        // An exact manually entered URL (or a manual text query) must
        // remain reachable even if local TITLE, ARTIST, ALBUM or identifiers
        // are ambiguous. No local hint proves a provider track association.
        const auto hints=physical_search_hints(originals);
        local_title=hints.title;
        local_artist=hints.artist;
        local_album=hints.album;
        local_version=hints.version;
        local_barcode=hints.barcode;
        local_catalog_number=hints.catalog_number;
    }
    const auto entered=to_utf8(read_control(dialog,IDC_METADATA_MB_QUERY));
    const bool auto_query=entered.empty() ||
        (state.auto_search_track==state.selected_track_index &&
         entered==to_utf8(state.auto_search_text));
    const std::string term=entered.empty()?local_title:entered;
    if(term.empty() && (!auto_query ||
       (local_album.empty() && local_barcode.empty() &&
        local_catalog_number.empty() && local_artist.empty())))
        throw std::invalid_argument(
            "Enter a track, artist, album, edition identifier or exact Discogs release URL.");
    auto token=to_utf8(read_control(dialog,IDC_METADATA_DISCOGS_TOKEN));
    if(token.empty()) throw std::invalid_argument(
        "Discogs needs an authorized personal access token (not saved).");
    const auto direct_id=release_id_from_url(term);
    const auto master_id=master_id_from_url(term);
    if(term.starts_with("https://") && !direct_id && !master_id)
        throw std::invalid_argument(
            "Only canonical HTTPS Discogs release/master URLs are accepted.");
    std::string path,strategy,identity;
    std::uint64_t master_page=1;
    std::size_t total=1;
    std::size_t attempt_index=0;
    if(direct_id) {
        path=release_path(direct_id);
        strategy="Exact release URL";
        identity="discogs|direct|"+std::to_string(direct_id)+"|"+
            entry.input.source_path;
    } else if(master_id) {
        identity="discogs|master|"+std::to_string(master_id)+"|"+
            entry.input.source_path+"|"+std::to_string(state.selected_track_index);
        const bool continuing=state.discogs_live_view &&
            !state.musicbrainz_release_loaded &&
            state.candidate_source_index==state.selected_track_index &&
            state.discogs_master_id==master_id &&
            state.search_plan_identity==identity &&
            state.discogs_master_page>0 &&
            state.discogs_master_page<state.discogs_master_pages &&
            state.discogs_master_page<max_master_version_page;
        if(continuing) master_page=state.discogs_master_page+1;
        path=master_versions_path(master_id,master_page);
        strategy="Master edition candidates, page "+std::to_string(master_page);
    } else {
        const auto plan=track_search_plan(
            term,auto_query?local_artist:std::string{},
            auto_query?local_barcode:std::string{},
            auto_query?local_catalog_number:std::string{},
            auto_query?local_album:std::string{},true,
            auto_query?local_version:std::string{});
        identity="discogs|"+entry.input.source_path+"|"+
            std::to_string(state.selected_track_index)+"|"+term+"|"+
            (auto_query?local_artist:"")+"|"+
            (auto_query?local_barcode:"")+"|"+
            (auto_query?local_catalog_number:"")+"|"+
            (auto_query?local_album:"")+"|"+
            (auto_query?local_version:"");
        // Only the last PUBLISHED response advances the plan. A network
        // failure does not consume a strategy; even irrelevant nonempty
        // hits can be broadened by another deliberate Search click.
        attempt_index=next_search_attempt(
            state.search_plan_identity,identity,
            state.search_attempt_index,plan.size());
        total=plan.size();
        const auto& attempt=plan.at(attempt_index);
        path=attempt.path;
        strategy=attempt.label;
    }
    SetDlgItemTextW(dialog,IDC_BATCH_HINT,
        (L"Discogs official HTTPS (read-only): "+from_utf8(strategy)+L" ["+
         std::to_wstring(attempt_index+1)+L"/"+
         std::to_wstring(total)+L"]...").c_str());
    RedrawWindow(dialog,nullptr,nullptr,RDW_INVALIDATE|RDW_UPDATENOW);
    PendingDiscogsContext context;
    context.kind=PendingDiscogsContext::Kind::Search;
    context.source_index=state.selected_track_index;
    context.cue_mode=cue_mode;
    context.cue_before=std::move(cue_before);
    context.originals=std::move(originals);
    context.release_id=direct_id;
    context.master_id=master_id;
    context.master_page=master_page;
    context.plan_identity=std::move(identity);
    context.strategy=std::move(strategy);
    context.attempt_index=attempt_index;
    context.total=total;
    if(!direct_id && !master_id)
        context.result_first_path=path; // official page-one search only
    begin_discogs_network(dialog,state,std::move(path),std::move(token),
                          std::move(context));
}

// A separate user action navigates ONE extra page, without advancing the
// staged query or borrowing an unrelated source's provider identity.
void perform_discogs_next_page(HWND dialog, PreviewState& state) {
    using namespace djmeta::online::discogs;
    if(state.discogs_request || state.musicbrainz_request ||
       state.stale || !state.show_candidate || !state.discogs_provider_selected ||
       !state.discogs_live_view || state.musicbrainz_release_loaded ||
       state.selected_track_index!=state.candidate_source_index ||
       state.selected_track_index>=state.entries.size() ||
       state.discogs_result_first_path.empty() ||
       state.search_plan_identity!=state.discogs_result_identity ||
       state.search_attempt_index!=state.discogs_result_attempt_index ||
       !state.discogs_result_page ||
       state.discogs_result_page>=state.discogs_result_pages ||
       state.discogs_result_page>=max_search_result_page)
        throw std::invalid_argument("No qualified next Discogs result page.");
    const auto& entry=state.entries[state.selected_track_index];
    verify_snapshot(entry);
    verify_rules_snapshot(state.captured_rules);
    PendingDiscogsContext request;
    request.kind=PendingDiscogsContext::Kind::Search;
    request.source_index=state.selected_track_index;
    request.cue_mode=state.discogs_search_was_cue;
    if(request.cue_mode) {
        const auto raw=read_cue_raw_on_demand(entry.handle,entry.input.source_path);
        if(djmeta::inspect_cue_metadata(raw.raw_text,raw.carrier).status!=
           djmeta::CueSyntaxStatus::Parsed)
            throw std::invalid_argument("CUE source is no longer qualified.");
        request.cue_before=raw.raw_text;
    } else {
        if(!entry.input.physical_source_qualified ||
           is_external_cue_locator(entry.input.source_path))
            throw std::invalid_argument("Physical source is no longer qualified.");
        const auto info=entry.handle->get_info_ref();
        request.originals=metadata_from_file_info(info->info());
    }
    request.result_page=state.discogs_result_page+1;
    request.result_first_path=state.discogs_result_first_path;
    request.plan_identity=state.discogs_result_identity;
    request.strategy=state.discogs_result_strategy;
    request.attempt_index=state.discogs_result_attempt_index;
    request.total=state.discogs_result_attempt_total;
    const auto path=search_result_page_path(
        request.result_first_path,request.result_page);
    auto token=to_utf8(read_control(dialog,IDC_METADATA_DISCOGS_TOKEN));
    if(token.empty())
        throw std::invalid_argument("Authorized Discogs token required.");
    SetDlgItemTextW(dialog,IDC_BATCH_HINT,
        (L"Discogs official search page "+std::to_wstring(request.result_page)+
         L" (read-only)...").c_str());
    begin_discogs_network(dialog,state,path,std::move(token),std::move(request));
}

void publish_discogs_release(HWND dialog, PreviewState& state,
                             const PendingDiscogsContext& request,
                             const djmeta::online::ReleaseEdition& edition);

void publish_discogs_search(HWND dialog, PreviewState& state,
                            const PendingDiscogsContext& request,
                            const std::string& reply) {
    (void)dialog;
    using namespace djmeta::online;
    using namespace djmeta::online::discogs;
    if(!state.online_context_version.matches(request.context_version) ||
       state.stale || state.refreshing ||
       !state.show_candidate || !state.discogs_provider_selected ||
       state.selected_track_index!=request.source_index ||
       request.source_index>=state.entries.size())
        throw std::runtime_error("Discogs result discarded: the selected source changed.");
    const auto entry=state.entries[request.source_index];
    require_online_context_current(state,request.context_version);
    verify_online_source_snapshot(state, entry);
    verify_rules_snapshot(state.captured_rules);
    require_online_context_current(state,request.context_version);
    if(request.cue_mode && read_cue_raw_on_demand(
        entry.handle,entry.input.source_path).raw_text!=request.cue_before)
        throw std::runtime_error("CUE changed during Discogs lookup. Retry.");
    SearchResults result;
    std::optional<MasterVersionsPage> version_page;
    std::optional<SearchResultPage> search_page;
    std::optional<ReleaseEdition> direct_edition;
    if(request.master_id) {
        version_page=parse_master_versions_page(
            reply,request.master_id,request.master_page);
        result=version_page->results;
    } else if(request.release_id) {
        direct_edition=parse_release(reply,request.release_id);
        SearchHit hit;
        hit.kind=EntityKind::Release;
        hit.id=request.release_id;
        hit.canonical_url=canonical_url(hit.kind,request.release_id);
        for(const auto& field:direct_edition->fields) {
            if(field.values.empty()) continue;
            if(field.field=="ALBUM") hit.title=field.values.front();
            else if(field.field=="DATE") hit.year=field.values.front();
            else if(field.field=="COUNTRY") hit.country=field.values.front();
            else if(field.field=="ALBUM ARTIST") hit.artist=field.values.front();
        }
        result.hits.push_back(std::move(hit));
    } else {
        search_page=parse_search_result_page(reply,request.result_page);
        result=search_page->results;
    }
    // The final host recheck is on the UI thread immediately before display;
    // a remote response never becomes tag-write authorization.
    require_online_context_current(state,request.context_version);
    verify_online_source_snapshot(state, entry);
    verify_rules_snapshot(state.captured_rules);
    require_online_context_current(state,request.context_version);
    auto browse=discogs_search_rows(result,request.originals);
    state.candidate_rows=std::move(browse.summary);
    state.musicbrainz_detail_groups=std::move(browse.detail);
    state.musicbrainz_results.clear();
    state.discogs_results=std::move(result.hits);
    state.discogs_master_id=version_page?request.master_id:0;
    state.discogs_master_page=version_page?version_page->page:0;
    state.discogs_master_pages=version_page?version_page->pages:0;
    state.discogs_result_page=search_page?search_page->page:0;
    state.discogs_result_pages=search_page?search_page->pages:0;
    state.discogs_result_first_path=search_page?request.result_first_path:std::string{};
    state.discogs_result_identity=search_page?request.plan_identity:std::string{};
    state.discogs_result_strategy=search_page?request.strategy:std::string{};
    state.discogs_result_attempt_index=request.attempt_index;
    state.discogs_result_attempt_total=request.total;
    state.discogs_direct_edition=std::move(direct_edition);
    state.discogs_search_was_cue=request.cue_mode;
    state.candidate_source_index=request.source_index;
    state.musicbrainz_kind=musicbrainz::SearchKind::Release;
    state.discogs_live_view=true;
    state.musicbrainz_live_view=true;
    state.musicbrainz_release_loaded=false;
    state.cue_inspection_mode=false;
    state.cue_candidate_comparison_mode=false;
    state.search_plan_identity=request.plan_identity;
    state.search_attempt_index=request.attempt_index;
    const bool broaden_empty=!request.release_id && !request.master_id &&
        request.result_page==1 && state.discogs_results.empty() &&
        request.attempt_index+1<request.total;
    state.search_attempt_notice=request.master_id
        ? L"Discogs master "+std::to_wstring(request.master_id)+L", page "+
          std::to_wstring(state.discogs_master_page)+L"/"+
          std::to_wstring(state.discogs_master_pages)+L": "+
          std::to_wstring(state.discogs_results.size())+
          L" edition candidates. Select a release and Load release. "+
          (state.discogs_master_page<state.discogs_master_pages &&
           state.discogs_master_page<max_master_version_page
              ? L"Click Next master page for more (read-only)."
              : L"Last supported page. No tags written.")
        : L"Discogs query "+std::to_wstring(request.attempt_index+1)+L"/"+
        std::to_wstring(request.total)+L" - "+from_utf8(request.strategy)+
        L" (page "+std::to_wstring(state.discogs_result_page)+L"/"+
        std::to_wstring(state.discogs_result_pages)+L"): "+
        std::to_wstring(state.discogs_results.size())+L" result(s). "+
        (broaden_empty
            ? L"No hits; trying the next bounded official query automatically."
            : state.discogs_results.empty()
                ? L"No release found. Paste an exact HTTPS Discogs release URL."
                : request.attempt_index+1<request.total
                    ? L"Review any exact release or click Broaden Discogs "
                      L"to try the next official strategy. "
                      L"Nonmatching results are never accepted."
                : state.discogs_result_page<state.discogs_result_pages &&
                  state.discogs_result_page<max_search_result_page
                    ? L"Next results page available; select only an exact edition."
                    : L"Select an exact release; Search restarts the plan.");
    // This is an internal projection reset, not a new user selection.
    state.updating_musicbrainz_selection=true;
    ListView_SetItemState(state.metadata_list,-1,0,LVIS_SELECTED);
    state.updating_musicbrainz_selection=false;
    if(!online_context_current(state,request.context_version)) return;
    update_metadata_table(state);
    if(!online_context_current(state,request.context_version)) return;
    update_live_provider_controls(state);
    if(!online_context_current(state,request.context_version)) return;
    if(state.discogs_direct_edition) {
        // The deliberate exact URL search already fetched this edition.
        // Reuse it for read-only Track/CUE field comparison in one action.
        const auto target="release:"+std::to_string(request.release_id);
        std::size_t view_index=state.candidate_view_order.size();
        for(std::size_t i=0;i<state.candidate_view_order.size();++i) {
            const auto row=state.candidate_view_order[i];
            if(row<state.candidate_rows.size() &&
               state.candidate_rows[row].candidate.source_id==target) {
                view_index=i;
                break;
            }
        }
        if(view_index==state.candidate_view_order.size())
            throw std::runtime_error("Exact Discogs release missing from native result list.");
        state.updating_musicbrainz_selection=true;
        ListView_SetItemState(state.metadata_list,-1,0,LVIS_SELECTED);
        ListView_SetItemState(state.metadata_list,static_cast<int>(view_index),
            LVIS_SELECTED|LVIS_FOCUSED,LVIS_SELECTED|LVIS_FOCUSED);
        state.updating_musicbrainz_selection=false;
        PendingDiscogsContext exact_request=request;
        exact_request.kind=PendingDiscogsContext::Kind::Release;
        require_online_context_current(state,request.context_version);
        if(!state.discogs_direct_edition) return;
        const auto edition=*state.discogs_direct_edition;
        publish_discogs_release(dialog,state,exact_request,
                                edition);
    } else if(broaden_empty) {
        // Each request remains isolated, cancelable, token-header-only and
        // snapshot-checked. Stop on the first nonempty page or an error.
        // No provider call occurs without the initiating Search click.
        perform_discogs_search(dialog,state);
    }
}

void perform_discogs_load(HWND dialog, PreviewState& state) {
    using namespace djmeta::online;
    using namespace djmeta::online::discogs;
    if(state.discogs_request || state.musicbrainz_request)
        throw std::runtime_error("Another provider request is still in progress.");
    if(!state.show_candidate || !state.discogs_live_view ||
       state.musicbrainz_release_loaded ||
       state.candidate_source_index!=state.selected_track_index ||
       state.selected_track_index>=state.entries.size())
        throw std::invalid_argument("Run a Discogs search for this source first.");
    const int selected=ListView_GetNextItem(state.metadata_list,-1,LVNI_SELECTED);
    if(ListView_GetSelectedCount(state.metadata_list)!=1 || selected<0 ||
       static_cast<std::size_t>(selected)>=state.candidate_view_order.size())
        throw std::invalid_argument("Select exactly one Discogs edition first.");
    const auto rowid=state.candidate_view_order[static_cast<std::size_t>(selected)];
    if(rowid>=state.candidate_rows.size())
        throw std::invalid_argument("Selected Discogs result expired.");
    if(!online_selected_release_verified(state,selected))
        throw std::invalid_argument(
            "Selected Discogs row has a foreign or ambiguous edition identity.");
    const auto source_id=state.candidate_rows[rowid].candidate.source_id;
    if(source_id.starts_with("master:")) {
        // A master is a navigation target only. This explicit Load action
        // searches its official bounded versions page, not release details.
        const auto digits=std::string_view(source_id).substr(7);
        std::uint64_t master_id=0;
        const auto [end,ec]=std::from_chars(
            digits.data(),digits.data()+digits.size(),master_id);
        if(ec!=std::errc{} || end!=digits.data()+digits.size() || !master_id ||
           source_id!="master:"+std::to_string(master_id))
            throw std::invalid_argument("Invalid Discogs master identity.");
        const bool verified=std::count_if(
            state.discogs_results.begin(),state.discogs_results.end(),
            [master_id](const auto& hit) {
                return hit.kind==EntityKind::Master && hit.id==master_id;
            })==1;
        if(!verified)
            throw std::invalid_argument("Discogs master was not in the current results.");
        const auto& entry=state.entries[state.selected_track_index];
        verify_snapshot(entry);
        verify_rules_snapshot(state.captured_rules);
        const auto url=from_utf8(canonical_url(EntityKind::Master,master_id));
        SetDlgItemTextW(dialog,IDC_METADATA_MB_QUERY,url.c_str());
        perform_discogs_search(dialog,state);
        return;
    }
    if(!source_id.starts_with("release:"))
        throw std::invalid_argument("Selected Discogs result is not a release.");
    const auto digits=std::string_view(source_id).substr(8);
    std::uint64_t id=0;
    const auto [end,ec]=std::from_chars(digits.data(),digits.data()+digits.size(),id);
    if(ec!=std::errc{} || end!=digits.data()+digits.size() || !id)
        throw std::invalid_argument("Discogs release identity is invalid.");
    const bool verified=std::count_if(
        state.discogs_results.begin(),state.discogs_results.end(),
        [id](const auto& hit) {
            return hit.kind==EntityKind::Release && hit.id==id;
        })==1;
    if(!verified)
        throw std::invalid_argument("Selected Discogs release was not in the current result set.");
    const auto& entry=state.entries[state.selected_track_index];
    verify_snapshot(entry);
    verify_rules_snapshot(state.captured_rules);
    std::string cue_before;
    if(state.discogs_search_was_cue) {
        const auto raw=read_cue_raw_on_demand(entry.handle,entry.input.source_path);
        const auto cue=djmeta::inspect_cue_metadata(raw.raw_text,raw.carrier);
        if(cue.status!=djmeta::CueSyntaxStatus::Parsed)
            throw std::invalid_argument("CUE changed or cannot be parsed.");
        cue_before=raw.raw_text;
    } else if(!entry.input.physical_source_qualified ||
              is_external_cue_locator(entry.input.source_path)) {
        throw std::invalid_argument("Discogs physical selection is unqualified.");
    }
    std::optional<ReleaseEdition> cached;
    if(state.discogs_direct_edition &&
       state.discogs_direct_edition->edition_id==std::to_string(id))
        cached=state.discogs_direct_edition;
    PendingDiscogsContext context;
    context.kind=PendingDiscogsContext::Kind::Release;
    context.source_index=state.selected_track_index;
    context.release_id=id;
    context.selected_release_key={
        state.candidate_rows[rowid].candidate.provider,
        state.candidate_rows[rowid].candidate.source_id,
        state.candidate_rows[rowid].field};
    context.cue_mode=state.discogs_search_was_cue;
    context.cue_before=std::move(cue_before);
    context.context_version=state.online_context_version.current();
    if(cached) {
        publish_discogs_release(dialog,state,context,*cached);
    } else {
        SetDlgItemTextW(dialog,IDC_BATCH_HINT,
            L"Retrieving Discogs edition asynchronously; foobar remains usable...");
        auto token=to_utf8(read_control(dialog,IDC_METADATA_DISCOGS_TOKEN));
        begin_discogs_network(dialog,state,release_path(id),std::move(token),
                              std::move(context));
    }
}

void publish_discogs_release(HWND dialog, PreviewState& state,
                             const PendingDiscogsContext& request,
                             const djmeta::online::ReleaseEdition& edition) {
    (void)dialog;
    if(!state.online_context_version.matches(request.context_version) ||
       state.stale || state.refreshing ||
       !state.show_candidate || !state.discogs_provider_selected ||
       !state.discogs_live_view || state.musicbrainz_release_loaded ||
       state.candidate_source_index!=request.source_index ||
       state.selected_track_index!=request.source_index ||
       request.source_index>=state.entries.size() ||
       edition.provider!="discogs" ||
       edition.edition_id!=std::to_string(request.release_id))
        throw std::runtime_error("Discogs edition discarded: source or release changed.");
    // The highlighted release can change while HTTPS runs even when the
    // local source and provider remain unchanged. Never present a response
    // under a different selected candidate's field provenance.
    const int selected=ListView_GetNextItem(
        state.metadata_list,-1,LVNI_SELECTED);
    if(selected<0 ||
       static_cast<std::size_t>(selected)>=state.candidate_view_order.size())
        throw std::runtime_error(
            "Discogs release selection changed during lookup.");
    const auto row=state.candidate_view_order[
        static_cast<std::size_t>(selected)];
    if(row>=state.candidate_rows.size() ||
       !djmeta::online::discogs::selected_exact_release_id(
           state.candidate_rows[row].candidate.source_id,
           request.release_id) ||
       !online_selected_release_verified(state,selected,
            &request.selected_release_key) ||
       request.selected_release_key[1]!=
           "release:"+std::to_string(request.release_id))
        throw std::runtime_error(
            "Discogs release selection changed during lookup.");
    const auto entry=state.entries[request.source_index];
    require_online_context_current(state,request.context_version);
    verify_online_source_snapshot(state, entry);
    verify_rules_snapshot(state.captured_rules);
    require_online_context_current(state,request.context_version);
    std::optional<djmeta::CueMetadataInventory> cue;
    djmeta::MetadataDocument originals;
    if(request.cue_mode) {
        const auto raw=read_cue_raw_on_demand(entry.handle,entry.input.source_path);
        if(raw.raw_text!=request.cue_before)
            throw std::runtime_error("CUE changed during Discogs release lookup.");
        cue=djmeta::inspect_cue_metadata(raw.raw_text,raw.carrier);
        if(cue->status!=djmeta::CueSyntaxStatus::Parsed)
            throw std::invalid_argument("CUE changed or cannot be parsed.");
    } else {
        if(!entry.input.physical_source_qualified ||
           is_external_cue_locator(entry.input.source_path))
            throw std::invalid_argument("Discogs physical selection unqualified.");
        const auto info=entry.handle->get_info_ref();
        originals=metadata_from_file_info(info->info());
    }
    std::int64_t physical_duration_ms=-1;
    if(!cue) {
        const auto info=entry.handle->get_info_ref();
        const double seconds=info->info().get_length();
        if(seconds>0.0 && seconds<=36000.0)
            physical_duration_ms=static_cast<std::int64_t>(
                seconds*1000.0+0.5);
    }
    auto flat=cue?discogs_cue_release_rows(*cue,edition):
        djmeta::online::review_discogs_physical_edition(
            originals,edition,physical_duration_ms);
    // Keep batch diagnostics OUT of the selected track's staging inventory.
    std::vector<djmeta::online::FieldEvidence> stageable;
    if(!cue && entry.input.physical_source_qualified &&
       entry.handle->get_subsong_index()==0)
        stageable=djmeta::online::physical_discogs_stageable_evidence(
            edition,originals,physical_duration_ms,flat);
    std::optional<std::pair<std::size_t,std::size_t>> batch_counts;
    require_online_context_current(state,request.context_version);
    if(!cue && state.entries.size()>1) {
        // A mixed physical/CUE/virtual or oversized album must explain WHY
        // the 2-128 physical match was skipped, never silently disappear.
        // No 54k-source enumeration for an oversized online selection.
        std::vector<djmeta::online::PhysicalAlbumBatchSourceScope> scope_sources;
        if(state.entries.size()<=128) {
            scope_sources.reserve(state.entries.size());
            for(std::size_t i=0;i<state.entries.size();++i) {
                const auto& source=state.entries[i];
                scope_sources.push_back({i,source.input.physical_source_qualified,
                    source.handle->get_subsong_index()==0,
                    is_external_cue_locator(source.input.source_path)});
            }
        }
        const auto scope=djmeta::online::review_physical_album_batch_scope(
            state.entries.size(),scope_sources,"discogs",edition.edition_id);
        if(!scope.eligible) {
            batch_counts=std::pair{std::size_t{0},state.entries.size()};
            flat.insert(flat.end(),scope.rows.begin(),scope.rows.end());
        } else {
            std::vector<djmeta::online::PhysicalBatchTrack> sources;
            sources.reserve(state.entries.size());
            for(std::size_t i=0;i<state.entries.size();++i) {
                const auto& source=state.entries[i];
                verify_online_source_snapshot(state,source);
                const auto observed=source.handle->get_info_ref();
                require_online_context_current(state,request.context_version);
                const double duration=observed->info().get_length();
                const std::int64_t ms=duration>0.0 && duration<=36000.0
                    ? static_cast<std::int64_t>(duration*1000.0+0.5):-1;
                sources.push_back({i,metadata_from_file_info(observed->info()),
                                   ms,true});
            }
            const auto batch=djmeta::online::review_discogs_physical_batch(
                sources,edition);
            batch_counts=std::pair{batch.matched,sources.size()};
            flat.insert(flat.end(),batch.rows.begin(),batch.rows.end());
            for(const auto& source:state.entries)
                verify_online_source_snapshot(state,source);
        }
    }
    // The exact official edition and original physical CUE text have both
    // passed the source recheck; create a detached in-memory field preview.
    std::optional<djmeta::online::CuePostimageReviewSnapshot> cue_preview;
    if(cue) {
        const auto source=read_cue_raw_on_demand(
            entry.handle,entry.input.source_path);
        if(source.raw_text!=request.cue_before)
            throw std::runtime_error("CUE changed before edition preview.");
        auto candidate=djmeta::online::capture_qualified_cue_edition_postimage(
            source.raw_text,source.carrier,edition);
        if(candidate.eligible) cue_preview.emplace(std::move(candidate));
    }
    auto grouped=group_musicbrainz_release_rows(flat);
    require_online_context_current(state,request.context_version);
    verify_online_source_snapshot(state, entry);
    verify_rules_snapshot(state.captured_rules);
    require_online_context_current(state,request.context_version);
    // Store verified immutable field evidence, but ONLY for qualified
    // physical sources. A Discogs CUE release still has full read-only
    // comparison, and can never use the physical online staging controls.
    std::optional<djmeta::online::OnlineFieldReviewSnapshot> physical_review;
    if(!cue && entry.input.physical_source_qualified &&
       entry.handle->get_subsong_index()==0) {
        if(!stageable.empty())
            physical_review=djmeta::online::capture_online_field_review(
                originals,stageable,true,true);
    }
    state.cue_value_preview.reset();
    state.cue_value_preview_indices.clear();
    state.cue_postimage_snapshot=std::move(cue_preview);
    state.cue_postimage_source=state.cue_postimage_snapshot
        ? request.source_index:(std::numeric_limits<std::size_t>::max)();
    state.cue_postimage_discogs=static_cast<bool>(state.cue_postimage_snapshot);
    state.online_physical_edition=physical_review
        ? std::optional<djmeta::online::ReleaseEdition>{edition}
        : std::nullopt;
    state.online_field_snapshot=std::move(physical_review);
    state.online_included_fields.clear();
    state.online_date_targets.clear();
    state.online_field_preview.reset();
    state.online_raw_route_valid=false;
    state.online_raw_route_before.clear();
    state.online_raw_route_after.clear();
    state.online_raw_target_observation.reset();
    state.online_edition_source=state.online_physical_edition
        ? request.source_index:(std::numeric_limits<std::size_t>::max)();
    state.candidate_rows=std::move(grouped.summary);
    state.musicbrainz_detail_groups=std::move(grouped.detail);
    state.musicbrainz_release_loaded=true;
    update_live_provider_controls(state); // no paging after exact edition
    if(!online_context_current(state,request.context_version)) return;
    state.search_attempt_notice=L"Exact Discogs edition "+
        std::to_wstring(request.release_id)+
        L" loaded. Unverified track fields remain blocked. Read-only.";
    if(batch_counts)
        state.search_attempt_notice+=L" Album selection: "+
            std::to_wstring(batch_counts->first)+L"/"+
            std::to_wstring(batch_counts->second)+
            L" uniquely matched; see Batch details (no bulk approval).";
    // This is an internal projection reset, not a new user selection.
    state.updating_musicbrainz_selection=true;
    ListView_SetItemState(state.metadata_list,-1,0,LVIS_SELECTED);
    state.updating_musicbrainz_selection=false;
    if(!online_context_current(state,request.context_version)) return;
    update_metadata_table(state);
    if(!online_context_current(state,request.context_version)) return;
    // Exact edition really loaded; optional master-year enrichment is not
    // another review step. Never label a CUE as a physical audio ordinal.
    record_preview_history(state,PreviewHistoryKind::DiscogsEdition,1,1,0,
        !cue && entry.input.physical_source_qualified &&
        entry.handle->get_subsong_index()==0
            ? request.source_index : static_cast<std::size_t>(-1));
    // Master lookup is a distinct official GET, initiated only as part of
    // this explicit exact-release Load action, never by browsing or focus.
    if(online_context_current(state,request.context_version) &&
       state.online_field_snapshot && !edition.master_id.empty()) {
        std::uint64_t id=0;
        const auto [end,ec]=std::from_chars(
            edition.master_id.data(),
            edition.master_id.data()+edition.master_id.size(),id);
        if(ec==std::errc{} &&
           end==edition.master_id.data()+edition.master_id.size() &&
           id>0 && id<=999999999999ULL) {
            auto token=to_utf8(read_control(dialog,IDC_METADATA_DISCOGS_TOKEN));
            if(!token.empty()) {
                PendingDiscogsContext ctx;
                ctx.kind=PendingDiscogsContext::Kind::MasterYear;
                ctx.source_index=request.source_index;
                ctx.release_id=request.release_id;
                ctx.master_id=id;
                begin_discogs_network(dialog,state, 
                    djmeta::online::discogs::master_detail_path(id),
                    std::move(token),std::move(ctx));
                SetDlgItemTextW(dialog,IDC_BATCH_HINT,
                    L"Exact edition qualified. Fetching its linked master year "
                    L"from the official API (read-only)...");
            }
        }
    }
}

void publish_discogs_master_year(
    HWND dialog,PreviewState& state,const PendingDiscogsContext& ctx,
    std::string_view json) {
    using namespace djmeta::online;
    using namespace djmeta::online::discogs;
    if(ctx.kind!=PendingDiscogsContext::Kind::MasterYear ||
       !state.online_context_version.matches(ctx.context_version) ||
       state.stale || state.refreshing || !state.show_candidate ||
       !state.discogs_provider_selected || !state.discogs_live_view ||
       !state.musicbrainz_release_loaded ||
       state.selected_track_index!=ctx.source_index ||
       state.candidate_source_index!=ctx.source_index ||
       state.online_edition_source!=ctx.source_index ||
       ctx.source_index>=state.entries.size() ||
       !state.online_physical_edition || !state.online_field_snapshot ||
       state.online_physical_edition->edition_id!=std::to_string(ctx.release_id) ||
       state.online_physical_edition->master_id!=std::to_string(ctx.master_id))
        throw std::invalid_argument("Stale or unqualified Discogs master-year response");
    const auto candidate=parse_master_year(json,ctx.master_id);
    if(!candidate) {
        update_metadata_table(state);
        if(!online_context_current(state,ctx.context_version)) return;
        SetDlgItemTextW(dialog,IDC_BATCH_HINT,
            L"Discogs master year unavailable. Existing tags unchanged; "
            L"the edition's separate date remains selectable.");
        return;
    }
    if(!verified_discogs_master_year(*state.online_physical_edition,*candidate))
        throw std::invalid_argument("Discogs master date provenance is unqualified");
    const auto entry=state.entries[ctx.source_index];
    require_online_context_current(state,ctx.context_version);
    verify_online_source_snapshot(state,entry);
    verify_rules_snapshot(state.captured_rules);
    require_online_context_current(state,ctx.context_version);
    if(!entry.input.physical_source_qualified ||
       entry.handle->get_subsong_index()!=0 ||
       is_external_cue_locator(entry.input.source_path))
        throw std::invalid_argument("Master-year stage requires physical audio");
    const auto info=entry.handle->get_info_ref();
    const auto current=metadata_from_file_info(info->info());
    require_online_context_current(state,ctx.context_version);
    if(!state.online_field_snapshot || !state.online_physical_edition ||
       current!=state.online_field_snapshot->physical_before)
        throw std::invalid_argument("Physical tag snapshot changed during master lookup");
    const double seconds=info->info().get_length();
    const auto duration=seconds>0 && seconds<=36000
        ? static_cast<std::int64_t>(seconds*1000.0+0.5)
        : std::int64_t{-1};
    if(!independently_verified_discogs_track(
           current,*state.online_physical_edition,duration))
        throw std::invalid_argument("Master-year physical recording no longer verified");
    auto evidence=state.online_field_snapshot->evidence;
    if(evidence.size()>=1024 ||
       std::find(evidence.begin(),evidence.end(),*candidate)!=evidence.end())
        throw std::invalid_argument("Duplicate or excessive master-year evidence");
    evidence.push_back(*candidate);
    auto snapshot=capture_online_field_review(current,evidence,true,true);
    auto reviewed=review_online_fields(current,{*candidate});
    if(reviewed.size()!=1 || reviewed.front().state==FieldReviewState::Blocked)
        throw std::invalid_argument("Master-year field review refused");
    reviewed.front().field="Discogs Master / DATE";
    reviewed.front().reason="discogs_live_master_year_verified_"+
                             reviewed.front().reason;
    auto grouped=group_musicbrainz_release_rows(reviewed);
    if(grouped.summary.size()!=1 || grouped.detail.size()!=1)
        throw std::invalid_argument("Master date review group ambiguous");
    std::optional<OnlineFieldStagedPreview> preserved;
    if(!state.online_included_fields.empty()) {
        require_online_field_policy(snapshot,state.online_included_fields,
            state.online_date_targets,state.provider_preferences);
        preserved=stage_selected_online_fields(
            snapshot,current,state.online_included_fields,
            state.online_date_targets);
    }
    state.online_field_snapshot=std::move(snapshot);
    state.online_field_preview=std::move(preserved);
    state.candidate_rows.push_back(std::move(grouped.summary.front()));
    state.musicbrainz_detail_groups.push_back(
        std::move(grouped.detail.front()));
    update_metadata_table(state);
    if(!online_context_current(state,ctx.context_version)) return;
    SetDlgItemTextW(dialog,IDC_BATCH_HINT,
        L"Master year and exact edition date are separate. "
        L"Select a destination tag for each (preview only, no writes).");
}

void consume_discogs_network(HWND dialog, PreviewState& state) {
    auto job=state.discogs_request;
    if(!job || !readonly_network_finished(*job)) return;
    if(job->worker.joinable()) job->worker.join();
    auto context=std::move(state.discogs_context);
    state.discogs_request.reset();
    state.discogs_context.reset();
    const auto completion_version=state.online_context_version.current();
    const auto completion_current=[&] {
        return online_context_current(state,completion_version);
    };
    const bool cancelled=state.online_user_cancel_requested;
    state.online_user_cancel_requested=false;
    if(state.online_close_requested) {
        DestroyWindow(dialog);
        return;
    }
    EnableWindow(GetDlgItem(dialog,IDC_METADATA_MB_SEARCH),
                 native_workspace_action_ready(state.stale,true)?TRUE:FALSE);
    try {
        update_live_provider_controls(state);
#ifdef MMS_DIALOG_DISPATCH_QA
        if(g_qa_provider_completion_hook) {
            auto hook=std::move(g_qa_provider_completion_hook);
            g_qa_provider_completion_hook={};
            hook(state);
        }
#endif
        if(!completion_current()) return;
        if(cancelled) {
            update_metadata_table(state);
            if(!completion_current()) return;
            SetDlgItemTextW(dialog,IDC_BATCH_HINT,
                L"Lookup cancelled. Existing comparisons and review decisions "
                L"were preserved; no files changed.");
            return;
        }
        if(context && !state.online_context_version.matches(context->context_version)) {
            // Context changes deliberately cancel this reply, without a popup.
            update_metadata_table(state);
            return;
        }
        if(!context)
            throw std::runtime_error("Discogs request lost its source context.");
        if(!job->error.empty())
            throw std::runtime_error(job->error);
        if(context->kind==PendingDiscogsContext::Kind::Search)
            publish_discogs_search(dialog,state,*context,job->response);
        else if(context->kind==PendingDiscogsContext::Kind::MasterYear)
            publish_discogs_master_year(dialog,state,*context,job->response);
        else
            publish_discogs_release(dialog,state,*context,
                djmeta::online::discogs::parse_release(
                    job->response,context->release_id));
    } catch(const std::exception& error) {
        if(!completion_current()) return; // Preserve newer requests and stale warning.
        if(context && !state.online_context_version.matches(context->context_version)) return;
        state.search_attempt_notice=L"Discogs read-only lookup failed: "+
            from_utf8(error.what())+L" No changes were made.";
        update_metadata_table(state);
        if(!completion_current()) return;
        update_live_provider_controls(state); // restore gated paging on recoverable error
        if(!completion_current()) return;
        SetDlgItemTextW(dialog,IDC_BATCH_HINT,state.search_attempt_notice.c_str());
    }
}

// MusicBrainz uses the same network-only joined worker as Discogs. Parsing,
// SDK access, local-CUE identity checks and presentation are main-thread only.
void begin_musicbrainz_network(HWND dialog, PreviewState& state,
                               std::string path, PendingMusicBrainzContext ctx) {
    if(state.cue_target_job) state.cue_target_job->request_stop();
    if(state.discogs_request || state.musicbrainz_request ||
       state.beatport_public_request)
        throw std::runtime_error("Another official provider request is active.");
    ctx.context_version=state.online_context_version.current();
    auto job=start_readonly_network(dialog,
        [route=std::move(path)](std::stop_token cancel) {
            return fetch_musicbrainz_json_readonly(route,cancel);
        });
    state.musicbrainz_context.emplace(std::move(ctx));
    state.musicbrainz_request=std::move(job);
    state.online_user_cancel_requested=false;
    update_live_provider_controls(state); // actual native button: Cancel lookup
    EnableWindow(GetDlgItem(dialog,IDC_METADATA_MB_LOAD_RELEASE),FALSE);
}

void publish_musicbrainz_search(
    PreviewState& state, const PendingMusicBrainzContext& request,
    const std::string& reply) {
    if(!state.online_context_version.matches(request.context_version) ||
       state.stale || state.refreshing || !state.show_candidate ||
       state.discogs_provider_selected ||
       state.selected_track_index!=request.source_index ||
       request.source_index>=state.entries.size())
        throw std::runtime_error("MusicBrainz search result discarded after source change.");
    const auto entry=state.entries[request.source_index];
    require_online_context_current(state,request.context_version);
    verify_online_source_snapshot(state, entry);
    verify_rules_snapshot(state.captured_rules);
    require_online_context_current(state,request.context_version);
    if(request.cue_mode && read_cue_raw_on_demand(
        entry.handle,entry.input.source_path).raw_text!=request.cue_before)
        throw std::runtime_error("CUE changed during online search. Retry.");
    if(request.exact_recording_mbid.empty() &&
       (request.plan_identity.empty() ||
        request.plan_identity!=state.search_plan_identity))
        throw std::runtime_error(
            "MusicBrainz search strategy no longer belongs to this source/query.");
    auto fresh=djmeta::online::musicbrainz::parse_search(
        reply,request.kind);
    if(!request.exact_recording_mbid.empty()) {
        if(request.kind!=djmeta::online::musicbrainz::SearchKind::Recording ||
           !djmeta::online::musicbrainz::valid_mbid(
               request.exact_recording_mbid))
            throw std::runtime_error("Exact recording URL context is invalid.");
        fresh.candidates.erase(std::remove_if(
            fresh.candidates.begin(),fresh.candidates.end(),
            [&](const auto& candidate) {
                return candidate.kind!=request.kind ||
                    candidate.mbid!=request.exact_recording_mbid;
            }),fresh.candidates.end());
    }
    const bool raw_stage_empty=fresh.candidates.empty();
    if(request.page>1) {
        if(request.page>djmeta::online::musicbrainz::max_search_page ||
           request.page!=state.musicbrainz_result_page+1 ||
           !state.musicbrainz_more_pages ||
           request.page_one_path!=state.musicbrainz_page_one_path ||
           request.plan_identity!=state.musicbrainz_page_identity ||
           request.attempt_index!=state.musicbrainz_published_attempt_index ||
           request.kind!=state.musicbrainz_kind ||
           !request.exact_recording_mbid.empty() ||
           fresh.offset!=static_cast<std::int64_t>(
               (request.page-1)*djmeta::online::musicbrainz::max_search_candidates))
            throw std::runtime_error(
                "MusicBrainz next page no longer matches the published search.");
    }
    const bool append_page=request.page>1 &&
        state.musicbrainz_live_view && !state.discogs_live_view &&
        !state.musicbrainz_release_loaded &&
        state.candidate_source_index==request.source_index;
    const bool append_previous=request.exact_recording_mbid.empty() &&
        request.attempt_index>0 &&
        state.musicbrainz_has_published_attempt &&
        state.musicbrainz_published_attempt_index+1==request.attempt_index &&
        state.musicbrainz_live_view && !state.discogs_live_view &&
        !state.musicbrainz_release_loaded &&
        state.musicbrainz_kind==request.kind &&
        state.candidate_source_index==request.source_index &&
        state.search_plan_identity==request.plan_identity;
    djmeta::online::musicbrainz::SearchResult previous;
    previous.kind=request.kind;
    if(append_previous || append_page)
        previous.candidates=state.musicbrainz_results;
    const auto merged=djmeta::online::musicbrainz::merge_search_stage_results(
        previous,fresh,request.strategy,append_previous || append_page);
    auto rows=musicbrainz_search_rows(
        merged.result,request.local_title,request.local_artist,request.originals);
    require_online_context_current(state,request.context_version);
    verify_online_source_snapshot(state, entry);
    verify_rules_snapshot(state.captured_rules);
    require_online_context_current(state,request.context_version);
    state.candidate_rows=std::move(rows.summary);
    state.musicbrainz_detail_groups=std::move(rows.detail);
    state.musicbrainz_original_title=request.local_title;
    state.musicbrainz_original_artist=request.local_artist;
    state.candidate_source_index=request.source_index;
    state.musicbrainz_results=merged.result.candidates;
    state.musicbrainz_has_published_attempt=true;
    state.musicbrainz_published_attempt_index=request.attempt_index;
    state.last_musicbrainz_stage_empty=raw_stage_empty;
    state.musicbrainz_page_one_path=request.page_one_path;
    state.musicbrainz_page_identity=request.plan_identity;
    state.musicbrainz_page_strategy=request.strategy;
    state.musicbrainz_result_page=request.page;
    state.musicbrainz_page_attempt_total=request.total;
    state.musicbrainz_page_cue_mode=request.cue_mode;
    state.musicbrainz_page_cue_before=request.cue_before;
    state.musicbrainz_page_originals=request.originals;
    state.musicbrainz_more_pages=
        djmeta::online::musicbrainz::musicbrainz_has_next_page(
            fresh,request.page) &&
        state.musicbrainz_results.size()<=
            djmeta::online::musicbrainz::max_search_candidates*7 &&
        !request.page_one_path.empty() &&
        request.exact_recording_mbid.empty();
    state.discogs_live_view=false;
    state.discogs_results.clear();
    state.discogs_master_id=0;
    state.discogs_master_page=state.discogs_master_pages=0;
    state.discogs_direct_edition.reset();
    state.musicbrainz_kind=request.kind;
    state.musicbrainz_live_view=true;
    state.musicbrainz_release_loaded=false;
    state.updating_musicbrainz_selection=true;
    ListView_SetItemState(state.metadata_list,-1,0,LVIS_SELECTED);
    state.updating_musicbrainz_selection=false;
    if(!online_context_current(state,request.context_version)) return;
    state.cue_inspection_mode=false;
    state.cue_candidate_comparison_mode=false;
    state.search_attempt_index=request.attempt_index;
    state.search_attempt_notice=
        L"MusicBrainz query "+std::to_wstring(request.attempt_index+1)+
        L"/"+std::to_wstring(request.total)+
        L", page "+std::to_wstring(request.page)+L" - "+
        from_utf8(request.strategy)+L": "+
        std::to_wstring(merged.added)+L" new, "+
        std::to_wstring(merged.repeated)+L" repeated; "+
        std::to_wstring(state.musicbrainz_results.size())+
        L" unique hits retained across stages. "+
        (merged.conflicting ? std::to_wstring(merged.conflicting)+
            L" conflicting repeated identities require review. " : L"")+
        (raw_stage_empty && request.attempt_index+1<request.total
            ? L"No hits in this stage; trying the next bounded strategy."
            : raw_stage_empty && state.musicbrainz_results.empty()
            ? L"No more search variants. Edit the title to retry."
            : request.attempt_index+1<request.total
            ? L"Compare identity evidence. Click Search for another strategy; no writes."
            : L"Compare retained identity evidence. Search restarts the plan; no writes.");
    update_metadata_table(state);
}

void publish_musicbrainz_release(
    PreviewState& state,const PendingMusicBrainzContext& request,
    const std::string& reply) {
    if(!state.online_context_version.matches(request.context_version) ||
       state.stale || state.refreshing || !state.show_candidate ||
       state.discogs_provider_selected ||
       (!request.direct_release &&
        (!state.musicbrainz_live_view || state.musicbrainz_release_loaded ||
         state.musicbrainz_kind!=
             djmeta::online::musicbrainz::SearchKind::Release ||
         state.candidate_source_index!=request.source_index)) ||
       state.selected_track_index!=request.source_index ||
       request.source_index>=state.entries.size() ||
       (request.direct_release &&
           !djmeta::online::musicbrainz::valid_mbid(request.release_mbid)))
        throw std::runtime_error("MusicBrainz release result discarded after source change.");
    const bool still_verified=std::any_of(
        state.musicbrainz_results.begin(),state.musicbrainz_results.end(),
        [&](const auto& result) {
            return result.kind==djmeta::online::musicbrainz::SearchKind::Release &&
                   result.mbid==request.release_mbid;
        });
    if(!request.direct_release && !still_verified)
        throw std::runtime_error("MusicBrainz release no longer belongs to the current search.");
    if(!request.direct_release) {
        const int selected=ListView_GetNextItem(state.metadata_list,-1,LVNI_SELECTED);
        if(!online_selected_release_verified(state,selected,
                &request.selected_release_key) ||
           request.selected_release_key[1]!=request.release_mbid)
            throw std::runtime_error("MusicBrainz release selection changed during lookup.");
    }
    const auto entry=state.entries[request.source_index];
    require_online_context_current(state,request.context_version);
    verify_online_source_snapshot(state, entry);
    verify_rules_snapshot(state.captured_rules);
    require_online_context_current(state,request.context_version);
    const auto release=djmeta::online::musicbrainz::parse_release_lookup(
        reply,request.release_mbid);
    std::vector<djmeta::online::FieldReviewRow> compared;
    std::optional<djmeta::online::CuePostimageReviewSnapshot> cue_preview;
    bool physical_batch_compared=false;
    if(request.cue_mode) {
        const auto raw=read_cue_raw_on_demand(
            entry.handle,entry.input.source_path);
        if(raw.raw_text!=request.cue_before)
            throw std::runtime_error(
                "CUE changed during lookup; discard stale results.");
        const auto cue=djmeta::inspect_cue_metadata(raw.raw_text,raw.carrier);
        if(cue.status!=djmeta::CueSyntaxStatus::Parsed)
            throw std::invalid_argument("MusicBrainz CUE became unqualified.");
        compared=musicbrainz_cue_release_rows(cue,release);
        auto candidate=djmeta::online::capture_qualified_cue_edition_postimage(
            raw.raw_text,raw.carrier,release);
        if(candidate.eligible) cue_preview.emplace(std::move(candidate));
    } else {
        if(!entry.input.physical_source_qualified ||
           entry.handle->get_subsong_index()!=0 ||
           is_external_cue_locator(entry.input.source_path))
            throw std::invalid_argument(
                "MusicBrainz release needs qualified physical audio or CUE.");
        const auto info=entry.handle->get_info_ref();
        const auto original=metadata_from_file_info(info->info());
        if(original!=request.originals)
            throw std::runtime_error(
                "Physical tags changed after MusicBrainz release search.");
        const double seconds=info->info().get_length();
        const std::int64_t ms=seconds>0.0 && seconds<=36000.0
            ? static_cast<std::int64_t>(seconds*1000.0+0.5) : -1;
        compared=djmeta::online::review_musicbrainz_physical_edition(
            original,release,ms);
        // An explicitly selected small album batch gets a whole-selection
        // exact-edition alignment, not one independent title-only guess per
        // file. Never bulk-scan a 54k library during an online lookup.
        require_online_context_current(state,request.context_version);
        if(state.entries.size()>1) {
            // One common explicit physical-selection scope contract for
            // MusicBrainz and Discogs; never infer host identity from tags.
            std::vector<djmeta::online::PhysicalAlbumBatchSourceScope> scope_sources;
            if(state.entries.size()<=128) {
                scope_sources.reserve(state.entries.size());
                for(std::size_t i=0;i<state.entries.size();++i) {
                    const auto& source=state.entries[i];
                    scope_sources.push_back({i,source.input.physical_source_qualified,
                        source.handle->get_subsong_index()==0,
                        is_external_cue_locator(source.input.source_path)});
                }
            }
            const auto scope=djmeta::online::review_physical_album_batch_scope(
                state.entries.size(),scope_sources,"musicbrainz",release.edition_id);
            if(!scope.eligible) {
                compared.insert(compared.end(),scope.rows.begin(),scope.rows.end());
            } else {
                std::vector<djmeta::online::PhysicalBatchTrack> sources;
                sources.reserve(state.entries.size());
                for(std::size_t i=0;i<state.entries.size();++i) {
                    const auto& source=state.entries[i];
                    verify_online_source_snapshot(state,source);
                    const auto observed=source.handle->get_info_ref();
                    require_online_context_current(state,request.context_version);
                    const double duration=observed->info().get_length();
                    const std::int64_t milliseconds=
                        duration>0.0 && duration<=36000.0
                        ? static_cast<std::int64_t>(duration*1000.0+0.5):-1;
                    sources.push_back({i,
                        metadata_from_file_info(observed->info()),
                        milliseconds,true});
                }
                const auto batch=djmeta::online::review_musicbrainz_physical_batch(
                    sources,release);
                compared.insert(compared.end(),
                    batch.rows.begin(),batch.rows.end());
                // A changed hidden source invalidates the entire audit.
                for(const auto& source:state.entries)
                    verify_online_source_snapshot(state,source);
                physical_batch_compared=true;
            }
        }
        if(metadata_from_file_info(entry.handle->get_info_ref()->info())!=
           request.originals)
            throw std::runtime_error(
                "Physical tags changed during MusicBrainz release comparison.");
    }
    auto grouped=group_musicbrainz_release_rows(compared);
    require_online_context_current(state,request.context_version);
    verify_online_source_snapshot(state, entry);
    verify_rules_snapshot(state.captured_rules);
    require_online_context_current(state,request.context_version);
    state.candidate_rows=std::move(grouped.summary);
    state.musicbrainz_detail_groups=std::move(grouped.detail);
    if(request.direct_release) {
        // A direct URL is an explicit edition lookup, NOT a synthetic search
        // result. Only the response's exact MBID and original CUE establish
        // evidence. No physical tag stage survives a direct CUE lookup.
        state.candidate_source_index=request.source_index;
        state.musicbrainz_original_title=request.local_title;
        state.musicbrainz_original_artist=request.local_artist;
        state.musicbrainz_results.clear();
        state.musicbrainz_kind=djmeta::online::musicbrainz::SearchKind::Release;
        state.musicbrainz_live_view=true;
        state.discogs_live_view=false;
        state.discogs_results.clear();
        state.discogs_direct_edition.reset();
        state.cue_inspection_mode=false;
        state.cue_candidate_comparison_mode=false;
        state.online_physical_edition.reset();
        state.online_field_snapshot.reset();
        state.online_field_preview.reset();
        state.online_raw_target_observation.reset();
        state.online_included_fields.clear();
        state.online_date_targets.clear();
        state.online_edition_source=(std::numeric_limits<std::size_t>::max)();
        state.search_attempt_notice=L"Exact MusicBrainz release URL "+
            from_utf8(request.release_mbid)+
            L" verified against official WS/2 response and original CUE. "
            L"Read-only; compare each track/edition field before staging.";
    }
    state.cue_value_preview.reset();
    state.cue_value_preview_indices.clear();
    state.cue_postimage_snapshot=std::move(cue_preview);
    // Physical MusicBrainz releases are comparison evidence only until
    // a separately qualified source-aware field-staging adapter exists.
    state.online_physical_edition.reset();
    state.online_field_snapshot.reset();
    state.online_field_preview.reset();
    state.online_raw_target_observation.reset();
    state.online_included_fields.clear();
    state.online_date_targets.clear();
    state.online_edition_source=(std::numeric_limits<std::size_t>::max)();
    state.cue_postimage_source=state.cue_postimage_snapshot
        ? request.source_index:(std::numeric_limits<std::size_t>::max)();
    state.cue_postimage_discogs=false;
    state.musicbrainz_page_cue_mode=request.cue_mode;
    state.musicbrainz_release_loaded=true;
    if(!request.cue_mode)
        state.search_attempt_notice=physical_batch_compared
            ? L"Exact MusicBrainz edition: physical batch match, individual "
              L"source tags and original vectors compared. Incomplete album "
              L"or disputed tracks remain blocked. No staging or writes."
            : L"Exact MusicBrainz edition and physical tracklist compared. "
              L"Unmatched or unverified fields are blocked; comparison only. "
              L"No tag selection or file writes.";
    // This is an internal projection reset, not a new user selection.
    state.updating_musicbrainz_selection=true;
    ListView_SetItemState(state.metadata_list,-1,0,LVIS_SELECTED);
    state.updating_musicbrainz_selection=false;
    if(!online_context_current(state,request.context_version)) return;
    update_metadata_table(state);
    if(!online_context_current(state,request.context_version)) return;
    record_preview_history(state,PreviewHistoryKind::MusicBrainzEdition,
        1,1,0,
        !request.cue_mode && entry.input.physical_source_qualified &&
        entry.handle->get_subsong_index()==0
            ? request.source_index : static_cast<std::size_t>(-1));
}

void consume_musicbrainz_network(HWND dialog, PreviewState& state) {
    auto job=state.musicbrainz_request;
    if(!job || !readonly_network_finished(*job)) return;
    if(job->worker.joinable()) job->worker.join();
    auto request=std::move(state.musicbrainz_context);
    state.musicbrainz_request.reset();
    state.musicbrainz_context.reset();
    const auto completion_version=state.online_context_version.current();
    const auto completion_current=[&] {
        return online_context_current(state,completion_version);
    };
    const bool cancelled=state.online_user_cancel_requested;
    state.online_user_cancel_requested=false;
    if(state.online_close_requested) {
        DestroyWindow(dialog);
        return;
    }
    EnableWindow(GetDlgItem(dialog,IDC_METADATA_MB_SEARCH),
                 native_workspace_action_ready(state.stale,true)?TRUE:FALSE);
    try {
        update_live_provider_controls(state);
#ifdef MMS_DIALOG_DISPATCH_QA
        if(g_qa_provider_completion_hook) {
            auto hook=std::move(g_qa_provider_completion_hook);
            g_qa_provider_completion_hook={};
            hook(state);
        }
#endif
        if(!completion_current()) return;
        if(cancelled) {
            update_metadata_table(state);
            if(!completion_current()) return;
            SetDlgItemTextW(dialog,IDC_BATCH_HINT,
                L"Lookup cancelled. Existing comparisons and review decisions "
                L"were preserved; no files changed.");
            return;
        }
        if(request && !state.online_context_version.matches(request->context_version)) {
            update_metadata_table(state); // stale responses cannot interrupt foobar
            return;
        }
        if(!request)
            throw std::runtime_error("MusicBrainz request lost its context.");
        if(!job->error.empty())throw std::runtime_error(job->error);
        if(request->operation==PendingMusicBrainzContext::Kind::Search) {
            publish_musicbrainz_search(state,*request,job->response);
            // One user-initiated Search may advance through its finite
            // already-reviewed strategy plan. Unlike ordinary track
            // selection, this is a continuation of the SAME explicit user
            // action and only while its source, kind and request generation
            // remain valid. No writer and no foobar UI-thread wait.
            const bool qualified =
                !state.retired && !state.stale && !state.refreshing && state.show_candidate &&
                !state.discogs_provider_selected && state.musicbrainz_live_view &&
                state.musicbrainz_kind==request->kind &&
                state.selected_track_index==request->source_index &&
                state.candidate_source_index==request->source_index &&
                state.online_context_version.matches(request->context_version) &&
                !state.musicbrainz_request && !state.discogs_request && !state.beatport_public_request;
            if(request->page==1 &&
               djmeta::online::musicbrainz::continue_empty_search_plan(
                    request->attempt_index,request->total,
                    state.last_musicbrainz_stage_empty,qualified))
                SendMessageW(dialog,WM_COMMAND,
                    MAKEWPARAM(IDC_METADATA_MB_SEARCH,BN_CLICKED),
                    reinterpret_cast<LPARAM>(
                        GetDlgItem(dialog,IDC_METADATA_MB_SEARCH)));
        } else {
            publish_musicbrainz_release(state,*request,job->response);
        }
    } catch(const std::exception& error) {
        if(!completion_current()) return; // Preserve newer requests and stale warning.
        if(request && !state.online_context_version.matches(request->context_version)) return;
        state.search_attempt_notice=L"MusicBrainz read-only lookup failed: "+
            from_utf8(error.what())+L" No files were changed.";
        update_metadata_table(state);
        if(!completion_current()) return;
        SetDlgItemTextW(dialog,IDC_BATCH_HINT,state.search_attempt_notice.c_str());
    }
}

void change_online_field_preview(PreviewState& state,int action) {
    const NativeWorkflowAuditFence fence(state);
    const auto source=state.selected_track_index;
    const auto require_field_current=[&] {
        if(!fence.current() || state.selected_track_index!=source ||
           state.candidate_source_index!=source || state.online_edition_source!=source ||
           !state.show_candidate || !state.online_field_snapshot || !state.online_physical_edition)
            throw std::invalid_argument("Online field review changed during validation; retry.");
    };
    if(!qualified_online_field_preview(state))
        throw std::invalid_argument(
            "Load a verified exact Discogs edition for a physical audio file first.");
    require_field_current();
    const auto entry=state.entries.at(source);
    verify_online_source_snapshot(state,entry);
#ifdef MMS_DIALOG_DISPATCH_QA
    if(g_qa_rebuild_during_online_field_check) {
        g_qa_rebuild_during_online_field_check=false;
        SendMessageW(state.dialog,WM_COMMAND,MAKEWPARAM(IDC_BATCH_LOCATION_FILTER,CBN_SELCHANGE),
            reinterpret_cast<LPARAM>(GetDlgItem(state.dialog,IDC_BATCH_LOCATION_FILTER)));
    }
#endif
    require_field_current();
    verify_rules_snapshot(state.captured_rules);
    const auto info=entry.handle->get_info_ref();
    require_field_current();
    const auto current=metadata_from_file_info(info->info());

    std::set<std::size_t> included(state.online_included_fields.begin(),
                                   state.online_included_fields.end());
    auto date_targets=state.online_date_targets;
    const int chosen_target=static_cast<int>(SendDlgItemMessageW(
        state.dialog,IDC_ONLINE_DATE_TARGET,CB_GETCURSEL,0,0));
    require_field_current();
    if(action==IDC_ONLINE_INCLUDE_FIELDS && (chosen_target<0 || chosen_target>7))
        throw std::invalid_argument("Choose a valid online date target.");
    std::optional<std::size_t> selected_group;
    std::vector<std::size_t> selected_fields;
    if(action==IDC_ONLINE_RESET_FIELDS) {
        included.clear();
        date_targets.clear();
    } else if(action==IDC_ONLINE_INCLUDE_FIELDS &&
              (chosen_target==6 || chosen_target==7)) {
        const auto pair=djmeta::online::discogs_dual_date_indices(
            *state.online_physical_edition,
            state.online_field_snapshot->evidence);
        if(!pair)
            throw std::invalid_argument(
                "The exact edition AND its official linked Discogs master "
                "must both provide a qualified date for paired staging.");
        // Atomic preset replaces only previous date choices, preserving
        // every independently selected nondate tag in the preview.
        for(auto it=included.begin();it!=included.end();) {
            if(*it<state.online_field_snapshot->evidence.size() &&
               state.online_field_snapshot->evidence[*it].date_meaning!=
                   djmeta::online::DateMeaning::NotDate) {
                date_targets.erase(*it);
                it=included.erase(it);
            } else ++it;
        }
        included.insert(pair->master_index);
        included.insert(pair->edition_index);
        date_targets[pair->master_index]=
            chosen_target==6?"ORIGINALDATE":"DATE";
        date_targets[pair->edition_index]="RELEASEDATE";
    } else {
        const auto group=native_online_selected_candidate_index(
            state.metadata_list,state.candidate_view_order,
            state.candidate_rows.size());
        if(!group || *group>=state.musicbrainz_detail_groups.size())
            throw std::invalid_argument(
                "Edition detail group or native selection expired.");
        require_field_current();
        selected_group=*group;
        const auto rows=state.musicbrainz_detail_groups[*group];
        int row=-1;
        std::size_t selected_count=0;
        while((row=ListView_GetNextItem(
                state.musicbrainz_details,row,LVNI_SELECTED))>=0) {
            const auto original=native_evidence_source_row(
                state.musicbrainz_details,row,rows.size());
            if(!original)
                throw std::invalid_argument("Visible edition field identity expired.");
            require_field_current();
            selected_fields.push_back(*original);
            const auto& detail=rows[*original];
            const bool is_date=djmeta::online::online_date_requires_explicit_target(
                detail.candidate);
            const int target_choice=chosen_target;
            static constexpr const char* target_names[]={
                "", "DATE", "RELEASEDATE", "ORIGINALDATE", "DATE_RAW", "PUBLISHDATE"};
            const bool target_chosen=target_choice>0 && target_choice<6;
            // Even an exact no-op date needs a named target for Include.
            // Ignore does not index the target array and remains independent.
            if(action==IDC_ONLINE_INCLUDE_FIELDS && is_date && !target_chosen)
                throw std::invalid_argument("Choose a named target for the selected date.");
            auto index=djmeta::online::physical_discogs_stageable_field_index(
                *state.online_physical_edition,
                state.online_field_snapshot->evidence,detail,
                is_date && (target_chosen || action==IDC_ONLINE_IGNORE_FIELDS));
            if(!index)
                index=djmeta::online::physical_discogs_master_field_index(
                    *state.online_physical_edition,
                    state.online_field_snapshot->evidence,detail,
                    is_date && (target_chosen || action==IDC_ONLINE_IGNORE_FIELDS));
            if(!index)
                throw std::invalid_argument(
                    "Only verified edition, independently linked master year "
                    "and matched release track fields are selectable. "
                    "CUE, search, blocked or local-only tags cannot be staged.");
            if(action==IDC_ONLINE_INCLUDE_FIELDS) {
                included.insert(*index);
                if(is_date) date_targets[*index]=target_names[target_choice];
            } else {
                included.erase(*index);
                date_targets.erase(*index);
            }
            ++selected_count;
        }
        if(!selected_count)
            throw std::invalid_argument(
                "Highlight one or more fields in the lower comparison table first.");
    }
    require_field_current();
    const std::vector<std::size_t> proposed(included.begin(),included.end());
    // Recompute the ENTIRE projection against the immutable physical snapshot
    // before committing any in-memory selection. An exception leaves all
    // previous selections and the original untouched.
    djmeta::online::require_online_field_policy(*state.online_field_snapshot,
        proposed,date_targets,state.provider_preferences);
    auto projected=djmeta::online::stage_selected_online_fields(
        *state.online_field_snapshot,current,proposed,date_targets);
    // Independent postimage safety boundary: preserve ALL original custom,
    // multi-value and embedded-CUE metadata. Changes must be exactly the
    // user-selected provider fields, and tied to host-observed physical ID.
    const auto latest=probe_host_file_readonly(entry.input.source_path);
    require_field_current();
    if(latest.state!=HostFileState::ExistingFile ||
       latest.host_physical_key!=entry.observed_physical_key ||
       latest.source_guard!=entry.observed_source_guard)
        throw std::runtime_error(
            "Physical audio changed during online tag postimage preview.");
    const djmeta::PhysicalTagSourceSnapshot physical{
        entry.input.physical_source_qualified,
        entry.handle->get_subsong_index()!=0,
        entry.observed_physical_key,entry.observed_source_guard,current
    };
    const auto qualified=djmeta::online::verify_online_physical_tag_postimage(
        physical,current,latest.host_physical_key,latest.source_guard,
        *state.online_field_snapshot,proposed,date_targets,projected);
    if(!qualified.eligible)
        throw std::invalid_argument(
            "Online physical tag postimage refused: "+qualified.rejection);
    // The exact same original tags underpin the already accepted local
    // normalizer decisions and this verified Discogs edition selection.
    // Produce ONE detached what-if postimage. Conflict blocks the selection
    // before the native UI commits it; no batch approval is granted here.
    djmeta::UnifiedReviewBatchReprobe unified;
    unified.normalizer.live.captured=physical;
    unified.normalizer.live.fresh_tags=current;
    unified.normalizer.live.live_physical_key=latest.host_physical_key;
    unified.normalizer.live.live_source_guard=latest.source_guard;
    unified.normalizer.captured_analysis=
        state.analyses[state.selected_track_index];
    unified.normalizer.active_ruleset_revision=
        state.analyses[state.selected_track_index].ruleset_revision;
    unified.normalizer.decisions=
        state.review_decisions[state.selected_track_index];
    unified.online_capture=*state.online_field_snapshot;
    unified.selected_online_indices=proposed;
    unified.explicit_date_targets=date_targets;
    const auto combined=djmeta::preview_unified_review_physical_tags(unified);
    if(!combined.physical.eligible)
        throw std::invalid_argument(
            "Selected online fields conflict with accepted local changes. "
            "Resolve conflicting tag before including it: "+
            combined.rejection);
    // Construct the actual detached foobar SDK file_info postimage using ONLY
    // verified edits. This is a copy/roundtrip integrity gate; no metadb_io,
    // input writer, filesystem or playlist metadata mutation is invoked.
    const auto approved_sdk_fields=djmeta::physical_sdk_changed_field_approvals(
        current,combined.physical.planned);
    file_info_impl sdk_postimage;
    const auto sdk_projection=djmeta::project_explicit_physical_sdk_postimage(
        info->info(),sdk_postimage,physical,latest.host_physical_key,
        latest.source_guard,approved_sdk_fields,combined.physical,
        [](const file_info& source) { return metadata_from_file_info(source); });
    if(sdk_projection.status==djmeta::PhysicalSdkPostimageStatus::Blocked ||
       (sdk_projection.status==djmeta::PhysicalSdkPostimageStatus::Detached)!=
           combined.physical.changed)
        throw std::runtime_error(
            "Native physical SDK postimage refused: "+sdk_projection.rejection);
    if(combined.physical.changed && !file_info::g_is_info_equal(
            info->info(),sdk_postimage))
        throw std::runtime_error(
            "SDK projection unexpectedly altered technical file information.");
    // Both values come from foobar's own Title Formatting runtime,
    // evaluated against the identical physical file_info. No file move,
    // target overwrite or tag write can occur via this preview.
    require_field_current();
    std::string raw_before,raw_after;
    bool raw_route_valid=false;
    try {
        const auto typed_route=read_choice(state.dialog);
        require_field_current();
        if(typed_route.display_name==state.current_choice.display_name &&
           typed_route.destination_root==state.current_choice.destination_root &&
           typed_route.titleformat_expression==state.current_choice.titleformat_expression &&
           entry.input.profile==typed_route.display_name &&
           entry.input.destination_root==typed_route.destination_root &&
           entry.route_expression==typed_route.titleformat_expression &&
           djmeta::raw_destination_root_lexically_safe(
                typed_route.destination_root)) {
            raw_before=evaluate_titleformat_against_canonical(
                entry.handle->get_location(),info->info(),current,
                typed_route.titleformat_expression);
            raw_after=evaluate_titleformat_against_canonical(
                entry.handle->get_location(),info->info(),combined.physical.planned,
                typed_route.titleformat_expression);
            raw_route_valid=raw_before.size()<=2048 && raw_after.size()<=2048 &&
                djmeta::raw_relative_path_lexically_safe(raw_before) &&
                djmeta::raw_relative_path_lexically_safe(raw_after);
        }
    } catch(const std::exception&) {
        // Unqualified expressions do not invalidate approved provider
        // evidence; they only suppress the optional naming what-if.
        raw_route_valid=false;
    }
    require_field_current();
    if(action!=IDC_ONLINE_RESET_FIELDS && SendDlgItemMessageW(
            state.dialog,IDC_ONLINE_DATE_TARGET,CB_GETCURSEL,0,0)!=chosen_target)
        throw std::invalid_argument("Online date target changed during validation; retry.");
    require_field_current();
    if(selected_group) {
        const auto group=native_online_selected_candidate_index(
            state.metadata_list,state.candidate_view_order,state.candidate_rows.size());
        require_field_current();
        if(group!=selected_group || *group>=state.musicbrainz_detail_groups.size())
            throw std::invalid_argument("Online field selection changed during validation; retry.");
        const auto size=state.musicbrainz_detail_groups[*group].size();
        std::vector<std::size_t> now;
        int row=-1;
        while((row=ListView_GetNextItem(state.musicbrainz_details,row,LVNI_SELECTED))>=0) {
            const auto original=native_evidence_source_row(state.musicbrainz_details,row,size);
            require_field_current();
            if(!original) throw std::invalid_argument("Online field identity expired.");
            now.push_back(*original);
        }
        if(now!=selected_fields)
            throw std::invalid_argument("Online field selection changed during validation; retry.");
    }
    require_field_current();
    ++state.workflow_revision;
    state.online_raw_route_valid=raw_route_valid;
    state.online_raw_route_before=raw_route_valid?std::move(raw_before):std::string{};
    state.online_raw_route_after=raw_route_valid?std::move(raw_after):std::string{};
    state.online_included_fields=proposed;
    state.online_date_targets=std::move(date_targets);
    state.online_field_preview=std::move(projected);
    state.online_raw_target_observation.reset();
    // The File Locations table consumes the SAME verified joint raw candidate.
    // This rebuild also checks collisions against every other batch source;
    // no target filesystem observation is trusted or performed here.
    const auto published_revision=state.workflow_revision+1;
    update_table(state);
    const NativeWorkflowAuditFence published(state);
    if(!published.current() || published.revision!=published_revision ||
       !state.online_context_version.matches(fence.context) ||
       state.selected_track_index!=source || !state.online_field_preview) return;
    refresh_musicbrainz_detail_rows(state);
    if(!published.current() || state.selected_track_index!=source || !state.online_field_preview) return;
    const auto& result=*state.online_field_preview;
    const bool year_only_date_target=std::any_of(
        state.online_date_targets.begin(),state.online_date_targets.end(),
        [](const auto& choice){return choice.second=="DATE";});
    const std::wstring notice=L"Online tag preview: "+
        std::to_wstring(state.online_included_fields.size())+
        L" selected, "+std::to_wstring(result.explicitly_changed)+
        L" proposed changes, "+std::to_wstring(result.exact_noops)+
        L" no-ops (memory only). Combined local + online postimage: "+
        std::to_wstring(combined.physical.explicitly_changed)+
        L" changed physical fields. No writes."+
        (year_only_date_target
            ? std::wstring(L" DATE uses YYYY; complete provider date preserved.")
            : std::wstring{})+
        (state.online_raw_route_valid
            ? (state.online_raw_route_before==state.online_raw_route_after
                ? std::wstring(L" Raw filename unchanged.")
                : std::wstring(L" Raw filename delta shown in comparison table."))
            : std::wstring(L" Naming what-if needs a qualified route."));
    SetDlgItemTextW(state.dialog,IDC_BATCH_HINT,notice.c_str());
}

const djmeta::MetadataDocument& current_original_tag_inventory(const PreviewState& state) {
    const auto source=state.selected_track_index;
    if(!state.tabs || TabCtrl_GetCurSel(state.tabs)!=1 || !state.show_metadata || state.show_candidate ||
       !state.existing_tags_view || state.stale || state.refreshing || state.checking_snapshot ||
       state.musicbrainz_request || state.discogs_request || state.beatport_public_request ||
       source>=state.entries.size() || state.existing_tag_source!=source || !state.metadata_list ||
       state.existing_tag_document.fields.size()>10000 ||
       state.existing_tag_rows.size()!=state.existing_tag_document.fields.size() ||
       state.existing_tag_view_order.size()>state.existing_tag_document.fields.size() ||
       to_utf8(read_control(state.dialog,IDC_METADATA_TAG_QUERY))!=state.original_tag_query ||
       ListView_GetItemCount(state.metadata_list)!=static_cast<int>(state.existing_tag_view_order.size()))
        throw std::invalid_argument("Choose a current original physical tag inventory first.");
    const auto& entry=state.entries[source];
    if(!entry.handle || !entry.input.physical_source_qualified || entry.handle->get_subsong_index()!=0 ||
       is_external_cue_locator(entry.input.source_path) || entry.observed_physical_key.empty() ||
       entry.observed_source_guard.empty() ||
       djmeta::fingerprint(state.existing_tag_document)!=entry.input_fingerprint ||
       djmeta::fingerprint(metadata_from_file_info(entry.handle->get_info_ref()->info()))!=entry.input_fingerprint)
        throw std::invalid_argument("Original physical tag source is stale or unqualified.");
    std::set<std::size_t> seen;
    for(std::size_t visible=0;visible<state.existing_tag_view_order.size();++visible) {
        const auto field=original_tag_field_at(state,visible);
        if(!field || !seen.insert(*field).second)
            throw std::invalid_argument("Original tag row identities changed.");
        const auto& original=state.existing_tag_document.fields[*field];
        const auto& label=state.existing_tag_rows[*field];
        if(label.first!=from_utf8(original.name) || label.second!=show_field_values(original.values))
            throw std::invalid_argument("Original tag display differs from its source.");
    }
    // A filtered view must contain EXACTLY the original field IDs matching
    // its live query. Sorting may reorder them; missing/extra rows cannot be
    // laundered into a clipboard inventory by merely changing the row count.
    std::set<std::size_t> expected;
    for(std::size_t field=0;field<state.existing_tag_document.fields.size();++field)
        if(djmeta::literal_name_contains(state.existing_tag_document.fields[field].name,state.original_tag_query))
            expected.insert(field);
    if(seen!=expected) throw std::invalid_argument("Original tag filter scope changed.");
    return state.existing_tag_document;
}

std::wstring capture_original_tag_receipt(const PreviewState& state) {
    const auto& document=current_original_tag_inventory(state);
    const int count=ListView_GetSelectedCount(state.metadata_list);
    if(count<1 || count>128) throw std::invalid_argument("Select 1-128 original tag fields to copy.");
    std::vector<NativeOriginalTagReceiptRow> rows;
    int selected=-1;
    while((selected=ListView_GetNextItem(state.metadata_list,selected,LVNI_SELECTED))>=0) {
        const auto field=original_tag_field_at(state,static_cast<std::size_t>(selected));
        if(!field) throw std::invalid_argument("Selected original tag identity changed.");
        NativeOriginalTagReceiptRow row;
        row.field_index=*field; row.field=from_utf8(document.fields[*field].name);
        for(const auto& value:document.fields[*field].values) row.values.push_back(from_utf8(value));
        rows.push_back(std::move(row));
    }
    if(rows.size()!=static_cast<std::size_t>(count)) throw std::invalid_argument("Original tag selection changed.");
    const auto receipt=native_render_original_tag_receipt(state.selected_track_index,rows);
    if(!receipt) throw std::invalid_argument("Original tag receipt is invalid or too large.");
    return *receipt;
}

void copy_original_tag_receipt(HWND dialog,PreviewState& state) {
    const auto source=state.selected_track_index;
    const auto generation=state.workspace_generation;
    const auto before=capture_original_tag_receipt(state);
    const auto handle=state.entries[source].handle;
    SetDlgItemTextW(dialog,IDC_BATCH_HINT,L"Checking the selected original physical tags before copying...");
    UpdateWindow(dialog); revalidate_workspace(state);
    if(state.retired) return;
    if(state.workspace_generation!=generation || state.selected_track_index!=source ||
       source>=state.entries.size() || state.entries[source].handle!=handle || before!=capture_original_tag_receipt(state))
        throw std::invalid_argument("Original tag source or selection changed during recheck.");
    native_copy_audit_text_to_clipboard(dialog,before);
    SetDlgItemTextW(dialog,IDC_BATCH_HINT,L"Original physical textual tags copied with separate ordered values. Read-only; no writes authorized.");
}

void select_original_tag_inventory(PreviewState& state) {
    const auto& document=current_original_tag_inventory(state);
    if(document.fields.empty()) throw std::invalid_argument("No original textual tag fields are displayed.");
    ListView_SetItemState(state.metadata_list,-1,LVIS_SELECTED,LVIS_SELECTED);
    if(ListView_GetNextItem(state.metadata_list,-1,LVNI_FOCUSED)<0)
        ListView_SetItemState(state.metadata_list,0,LVIS_FOCUSED,LVIS_FOCUSED);
    SetFocus(state.metadata_list);
    SetDlgItemTextW(state.dialog,IDC_BATCH_HINT,L"All displayed original tag fields selected. Ctrl+C copies a read-only receipt; no review decisions changed.");
}

HMENU create_original_tag_inventory_menu(bool copy_allowed,bool select_allowed) {
    const HMENU menu=CreatePopupMenu();
    if(menu && (!AppendMenuW(menu,MF_STRING|(copy_allowed?MF_ENABLED:MF_GRAYED),
                            kNativeOriginalTagCopyCommand,L"Copy selected original tags (Ctrl+C, read-only)") ||
                !AppendMenuW(menu,MF_STRING|(select_allowed?MF_ENABLED:MF_GRAYED),
                            kNativeOriginalTagSelectCommand,L"Select original tag fields (Ctrl+A, current track)"))) {
        DestroyMenu(menu); return nullptr;
    }
    return menu;
}

// Capture the original proposal coordinates behind the virtual Review rows.
// Header captions, displayed values and sorted row numbers are never IDs.
const djmeta::AnalysisResult& current_normalization_review_analysis(const PreviewState& state) {
    const auto source=state.selected_track_index;
    if(!state.tabs || TabCtrl_GetCurSel(state.tabs)!=1 || !state.show_metadata ||
       state.show_candidate || state.existing_tags_view || state.stale || state.refreshing ||
       state.checking_snapshot || state.musicbrainz_request || state.discogs_request ||
       state.beatport_public_request || source>=state.entries.size() ||
       source>=state.analyses.size() || source>=state.review_decisions.size() ||
       state.focused_track_index!=source || !state.metadata_list ||
       state.metadata_view_order.size()!=state.metadata_view_group.size() ||
       state.metadata_view_order.size()>static_cast<std::size_t>((std::numeric_limits<int>::max)()) ||
       ListView_GetItemCount(state.metadata_list)!=static_cast<int>(state.metadata_view_order.size()))
        throw std::invalid_argument("Select current normalizer proposals in Review first.");
    const auto& entry=state.entries[source];
    const auto& analysis=state.analyses[source];
    if(!entry.handle || !entry.input.physical_source_qualified ||
       entry.handle->get_subsong_index()!=0 || is_external_cue_locator(entry.input.source_path) ||
       entry.observed_physical_key.empty() || entry.observed_source_guard.empty() ||
       analysis.input_fingerprint!=entry.input_fingerprint ||
       state.review_decisions[source].size()!=analysis.proposals.size())
        throw std::invalid_argument("Review source or proposal snapshot is stale or unqualified.");
    return analysis;
}

const auto& normalization_review_proposal_at(const PreviewState& state,
    const djmeta::AnalysisResult& analysis,std::size_t visible) {
    if(visible>=state.metadata_view_order.size() || state.metadata_view_group[visible]!=-1 ||
       state.metadata_view_order[visible]>=state.focused_metadata_rows.size())
        throw std::invalid_argument("Selected Review row is a group or has changed; select proposal values only.");
    const auto& cached=state.focused_metadata_rows[state.metadata_view_order[visible]];
    if(cached.source_index!=state.selected_track_index || cached.proposal_index>=analysis.proposals.size())
        throw std::invalid_argument("Review proposal identity changed.");
    const auto& proposal=analysis.proposals[cached.proposal_index];
    if(cached.field_index!=proposal.field_index || cached.value_index!=proposal.value_index ||
       cached.field!=proposal.field || cached.original!=proposal.original_value ||
       cached.proposed!=proposal.proposed_value || cached.safety!=proposal.safety)
        throw std::invalid_argument("Review proposal differs from its captured analysis.");
    return proposal;
}

// Validate the full visible map before touching the original HWND selection.
// Hidden values and collapsed groups cannot become an implicit batch scope.
std::vector<int> capture_visible_normalization_review_rows(const PreviewState& state) {
    const auto& analysis=current_normalization_review_analysis(state);
    std::vector<int> rows;
    std::set<std::size_t> seen;
    for(std::size_t visible=0;visible<state.metadata_view_order.size();++visible) {
        const int group=state.metadata_view_group[visible];
        if(group>=0 && group<3) continue;
        (void)normalization_review_proposal_at(state,analysis,visible);
        const auto& cached=state.focused_metadata_rows[state.metadata_view_order[visible]];
        if(!seen.insert(cached.proposal_index).second)
            throw std::invalid_argument("Visible Review proposal is duplicated; refresh the view.");
        rows.push_back(static_cast<int>(visible));
    }
    if(rows.empty()) throw std::invalid_argument(state.review_pending_only
        ?"No pending proposals are visible; uncheck Show pending proposals only to see all decisions."
        :"Expand a group with visible proposals first.");
    return rows;
}

void select_visible_normalization_review_rows(PreviewState& state) {
    const auto rows=capture_visible_normalization_review_rows(state);
    int focused=ListView_GetNextItem(state.metadata_list,-1,LVNI_FOCUSED);
    if(std::find(rows.begin(),rows.end(),focused)==rows.end()) focused=rows.front();
    // Owner-data bulk selection avoids one notification per proposal.
    ListView_SetItemState(state.metadata_list,-1,LVIS_SELECTED,LVIS_SELECTED|LVIS_FOCUSED);
    for(std::size_t visible=0;visible<state.metadata_view_group.size();++visible)
        if(state.metadata_view_group[visible]>=0)
            ListView_SetItemState(state.metadata_list,static_cast<int>(visible),0,LVIS_SELECTED);
    ListView_SetItemState(state.metadata_list,focused,LVIS_FOCUSED,LVIS_FOCUSED);
    ListView_EnsureVisible(state.metadata_list,focused,FALSE);
    SetFocus(state.metadata_list);
    const auto hint=L"Selected "+std::to_wstring(rows.size())+L" visible proposals for source #"+
        std::to_wstring(state.selected_track_index+1)+
        L". Collapsed groups and filtered values were not selected. No proposals accepted or written.";
    SetDlgItemTextW(state.dialog,IDC_BATCH_HINT,hint.c_str());
}

std::wstring capture_normalization_review_receipt(const PreviewState& state) {
    const auto& analysis=current_normalization_review_analysis(state);
    const auto source=state.selected_track_index;
    const int count=ListView_GetSelectedCount(state.metadata_list);
    if(count<1 || count>128) throw std::invalid_argument("Select 1-128 proposal values; group headers are not proposals.");
    std::vector<NativeReviewReceiptRow> rows;
    std::set<std::size_t> seen;
    int selected=-1;
    while((selected=ListView_GetNextItem(state.metadata_list,selected,LVNI_SELECTED))>=0) {
        const auto visible=static_cast<std::size_t>(selected);
        const auto& proposal=normalization_review_proposal_at(state,analysis,visible);
        const auto& cached=state.focused_metadata_rows[state.metadata_view_order[visible]];
        if(!seen.insert(cached.proposal_index).second)
            throw std::invalid_argument("Review proposal identity changed.");
        const auto& decision=state.review_decisions[source][cached.proposal_index];
        NativeReviewReceiptRow row;
        row.proposal=cached.proposal_index; row.field_index=proposal.field_index; row.value_index=proposal.value_index;
        row.field=from_utf8(proposal.field); row.original=from_utf8(proposal.original_value);
        row.proposed=from_utf8(proposal.proposed_value); row.safety=proposal.safety; row.decision=decision.action;
        row.effective=from_utf8(djmeta::review_visible_value(proposal.original_value,proposal.proposed_value,&decision));
        for(const auto& rule:proposal.rule_ids) row.rules.push_back(from_utf8(rule));
        for(const auto& reason:proposal.rationales) row.reasons.push_back(from_utf8(reason));
        rows.push_back(std::move(row));
    }
    if(rows.size()!=static_cast<std::size_t>(count)) throw std::invalid_argument("Review selection changed.");
    const auto receipt=native_render_normalization_receipt(source,from_utf8(analysis.ruleset_revision),rows);
    if(!receipt) throw std::invalid_argument("Review receipt is invalid or too large.");
    return *receipt;
}

// Explicit draft only: neither rules_runtime nor review decisions are modified.
std::size_t selected_correction_proposal(const PreviewState& state) {
    const auto& analysis=current_normalization_review_analysis(state);
    if(state.entries.size()>128 || ListView_GetSelectedCount(state.metadata_list)!=1)
        throw std::invalid_argument("Select one manual scalar correction in a batch of at most 128 sources.");
    const auto selected=ListView_GetNextItem(state.metadata_list,-1,LVNI_SELECTED);
    if(selected<0) throw std::invalid_argument("Select one manual correction first.");
    (void)normalization_review_proposal_at(state,analysis,static_cast<std::size_t>(selected));
    return state.focused_metadata_rows[state.metadata_view_order[static_cast<std::size_t>(selected)]].proposal_index;
}

djmeta::Rule capture_correction_rule(const PreviewState& state,const std::vector<djmeta::Rule>& active) {
    const auto proposal=selected_correction_proposal(state);
    const auto source=state.selected_track_index;
    return djmeta::draft_rule_from_correction(
        metadata_from_file_info(state.entries[source].handle->get_info_ref()->info()),
        state.analyses[source],state.review_decisions[source],proposal,active);
}

std::wstring capture_correction_rule_impact_report(const PreviewState& state,
    const djmeta::Rule& draft,bool imported) {
    (void)current_normalization_review_analysis(state);
    if(state.entries.empty() || state.entries.size()>128)
        throw std::invalid_argument("Rule impact requires 1-128 captured sources.");
    const auto rules=djmeta::parse_ruleset_json(state.captured_rules.json);
    std::vector<djmeta::CorrectionRuleSample> samples;
    samples.reserve(state.entries.size());
    for(const auto& entry:state.entries) {
        const bool physical=entry.handle && entry.input.physical_source_qualified &&
            entry.handle->get_subsong_index()==0 && !is_external_cue_locator(entry.input.source_path) &&
            !entry.observed_physical_key.empty() && !entry.observed_source_guard.empty();
        auto original=physical?metadata_from_file_info(entry.handle->get_info_ref()->info()):djmeta::MetadataDocument{};
        if(physical && djmeta::fingerprint(original)!=entry.input_fingerprint)
            throw std::invalid_argument("A rule-impact source changed; refresh the workspace.");
        samples.push_back({std::move(original),physical});
    }
    const auto impact=djmeta::preview_correction_rule_impact(draft,rules.rules,samples);
    std::wstring out=L"Music Metadata Studio - detached correction rule draft\r\n";
    const auto line=[&](std::wstring_view label,std::wstring_view value) {
        out.append(label); out+=native_evidence_receipt_escape(value); out+=L"\r\n";
        if(out.size()>256u*1024u) throw std::length_error("Correction draft report too large.");
    };
    line(L"Rule ID: ",from_utf8(draft.id));
    line(L"Enabled: ",L"false (not installed)"); line(L"Safety: ",L"REVIEW");
    line(L"Field (case-insensitive name): ",from_utf8(draft.fields[0]));
    line(L"Match: ",L"Exact, case-sensitive original value");
    line(L"Original: ",from_utf8(draft.match_value));
    line(L"Replacement: ",from_utf8(draft.replacement));
    line(L"Priority (after active rules): ",std::to_wstring(draft.priority));
    line(L"Reason: ",from_utf8(draft.rationale));
    line(L"Source: ",imported
        ? L"Clipboard correction draft; origin unverified, not installed"
        : L"user_correction; explicitly requested in Studio");
    line(L"Origin reference (unverified): ",from_utf8(draft.source_reference));
    line(L"Active ruleset revision (unchanged): ",from_utf8(rules.revision));
    if(!imported) line(L"Correction source #: ",std::to_wstring(state.selected_track_index+1));
    line(L"Impact scope: ",L"All captured sources, including tracks hidden by display filters; scalar physical field only");
    line(L"Captured sources: ",std::to_wstring(samples.size()));
    line(L"Eligible scalar sources: ",std::to_wstring(impact.examined));
    line(L"Excluded missing/duplicate/multivalue/unsafe/nonphysical fields: ",std::to_wstring(impact.excluded));
    line(L"Exact original matches: ",std::to_wstring(impact.exact_matches));
    line(L"Effective changes versus current rules (not staged decisions): ",std::to_wstring(impact.effective_changes));
    line(L"Additional changes matched only after existing transformations: ",std::to_wstring(impact.indirect_matches));
    line(L"Matches not reaching replacement due to existing rule ordering: ",std::to_wstring(impact.shadowed));
    line(L"Second-pass changes with active rules: ",std::to_wstring(impact.active_non_idempotent));
    line(L"Second-pass changes with draft: ",std::to_wstring(impact.draft_non_idempotent));
    if(impact.active_non_idempotent || impact.draft_non_idempotent)
        line(L"Review required: ",L"Rules are not stable after one pass for some captured values. Check ordering and interactions; do not activate from this report.");
    for(const auto source:impact.matching_sources) line(L"Exact-match source #: ",std::to_wstring(source+1));
    for(const auto source:impact.affected_sources) line(L"Effective-change source #: ",std::to_wstring(source+1));
    line(L"Per-source comparison: ",L"Original -> active rules -> active rules plus temporary draft; never staged decisions");
    for(const auto& row:impact.rows) {
        out+=L"\r\n";
        line(L"Source #: ",std::to_wstring(row.source_index+1));
        line(L"Impact: ",from_utf8(djmeta::correction_rule_impact_status_label(row.status)));
        if(row.original && row.active_preview && row.draft_preview) {
            line(L"Original value: ",from_utf8(*row.original));
            line(L"Active rules: ",from_utf8(*row.active_preview));
            line(L"With draft: ",from_utf8(*row.draft_preview));
            if(row.active_second_pass && row.draft_second_pass) {
                line(L"Active rules, second pass: ",from_utf8(*row.active_second_pass));
                line(L"With draft, second pass: ",from_utf8(*row.draft_second_pass));
                line(L"Repeat result: ",row.active_preview!=row.active_second_pass ||
                    row.draft_preview!=row.draft_second_pass ? L"REVIEW - value changes again" : L"Same postimage");
                for(const auto& id:row.active_first_rules) line(L"Active pass 1 rule: ",from_utf8(id));
                for(const auto& id:row.active_second_rules) line(L"Active pass 2 rule: ",from_utf8(id));
                for(const auto& id:row.draft_first_rules) line(L"Draft pass 1 rule: ",from_utf8(id));
                for(const auto& id:row.draft_second_rules) line(L"Draft pass 2 rule: ",from_utf8(id));
            }
        } else line(L"Values: ",L"Not simulated; excluded values omitted, not deleted or flattened");
    }
    out+=L"\r\nThis is a human-readable draft, not an importable ruleset or approval. "
        L"Impact uses the shared engine with a temporary enabled copy after the active rules. "
        L"Existing rules may prevent an exact original match from reaching this alias. "
        L"Excluded sources are not covered. No rule was installed, no revision or review decision changed, "
        L"and no tags, CUE or files were written.\r\n";
    if(out.size()>256u*1024u) throw std::length_error("Correction draft report too large.");
    return out;
}

std::wstring capture_correction_rule_report(const PreviewState& state) {
    const auto rules=djmeta::parse_ruleset_json(state.captured_rules.json);
    const auto draft=capture_correction_rule(state,rules.rules);
    return capture_correction_rule_impact_report(state,draft,false);
}

void show_rule_report(HWND dialog,PreviewState& state,const std::wstring& report,
    const NativeWorkflowAuditFence& fence);

void show_rule_editor(HWND dialog,PreviewState& state,const djmeta::Rule& draft,
    bool imported,const std::wstring& report,const NativeWorkflowAuditFence& fence);

void copy_correction_rule_draft(HWND dialog,PreviewState& state,bool json_transfer=false,
    bool view=false,bool edit=false) {
    const NativeWorkflowAuditFence view_fence(state);
    if(view) view_fence.require_current();
    // Reject invalid selection before any expensive source work or clipboard mutation.
    (void)capture_correction_rule(state,{});
    const auto generation=state.workspace_generation;
    const auto source=state.selected_track_index;
    const auto proposal=selected_correction_proposal(state);
    const auto handle=state.entries[source].handle;
    SetDlgItemTextW(dialog,IDC_BATCH_HINT,L"Checking correction rule draft and captured-source impact...");
    UpdateWindow(dialog);
    revalidate_workspace(state,true);
    if(state.retired) return;
    const auto report=capture_correction_rule_report(state);
    const auto transfer=json_transfer?djmeta::serialize_correction_rule_draft(capture_correction_rule(
        state,djmeta::parse_ruleset_json(state.captured_rules.json).rules)):std::string{};
    revalidate_workspace(state,true);
    if(state.retired) return;
    if(state.workspace_generation!=generation || state.selected_track_index!=source ||
       source>=state.entries.size() || state.entries[source].handle!=handle ||
       selected_correction_proposal(state)!=proposal || report!=capture_correction_rule_report(state) ||
       (json_transfer && transfer!=djmeta::serialize_correction_rule_draft(capture_correction_rule(
            state,djmeta::parse_ruleset_json(state.captured_rules.json).rules))))
        throw std::invalid_argument("Correction, selection or impact scope changed during recheck.");
    if(view) {
        view_fence.require_current();
        if(edit) {
            const auto draft=capture_correction_rule(state,
                djmeta::parse_ruleset_json(state.captured_rules.json).rules);
            show_rule_editor(dialog,state,draft,false,report,view_fence);
        } else show_rule_report(dialog,state,report,view_fence);
        return;
    }
    native_copy_audit_text_to_clipboard(dialog,json_transfer?from_utf8(transfer):report);
    console::print(json_transfer
        ? "Music Metadata Studio: disabled REVIEW correction rule JSON copied; active rules and media unchanged."
        : "Music Metadata Studio: detached disabled REVIEW correction draft copied; no rule installed or media written.");
    SetDlgItemTextW(dialog,IDC_BATCH_HINT,json_transfer
        ? L"Disabled REVIEW rule JSON copied after source/impact checks. Transfer only; not installed, no active revision or decisions changed."
        : L"Disabled REVIEW rule draft and captured-batch impact copied. No rule installed; active rules and decisions unchanged.");
}

void copy_clipboard_rule_impact(HWND dialog,PreviewState& state,bool view=false,bool edit=false) {
    const NativeWorkflowAuditFence view_fence(state);
    if(view) view_fence.require_current();
    // This scope is the captured batch, independent of proposal selection or
    // Manual decisions. The clipboard is read only after an explicit command.
    (void)current_normalization_review_analysis(state);
    if(state.entries.empty() || state.entries.size()>128)
        throw std::invalid_argument("Clipboard rule impact requires 1-128 captured sources.");
    const auto input=read_manual_clipboard_text(dialog,65536);
    const auto draft=djmeta::parse_correction_rule_draft_transfer(input);
    const auto expected_text=from_utf8(input);
    const auto generation=state.workspace_generation;
    const auto source=state.selected_track_index;
    const auto handle=state.entries[source].handle;
    SetDlgItemTextW(dialog,IDC_BATCH_HINT,L"Checking clipboard draft and fresh captured-batch impact...");
    UpdateWindow(dialog);
    revalidate_workspace(state,true);
    if(state.retired) return;
    const auto report=capture_correction_rule_impact_report(state,draft,true);
    revalidate_workspace(state,true);
    if(state.retired) return;
    if(state.workspace_generation!=generation || state.selected_track_index!=source ||
       source>=state.entries.size() || state.entries[source].handle!=handle ||
       report!=capture_correction_rule_impact_report(state,draft,true) ||
       input!=read_manual_clipboard_text(dialog,65536))
        throw std::invalid_argument("Clipboard draft, review context or captured sources changed during recheck.");
    if(view) {
        view_fence.require_current();
        if(edit) show_rule_editor(dialog,state,draft,true,report,view_fence);
        else show_rule_report(dialog,state,report,view_fence);
        return;
    }
    native_copy_audit_text_to_clipboard(dialog,report,std::wstring_view(expected_text));
    console::print("Music Metadata Studio: clipboard draft impact copied; no rule installed, active rules and media unchanged.");
    SetDlgItemTextW(dialog,IDC_BATCH_HINT,
        L"Clipboard draft impact copied. Input JSON replaced by a read-only batch report; no rule installed or decisions changed.");
}

bool rule_inventory_context_current(const PreviewState& state) {
    return !state.retired && !state.stale && !state.refreshing && !state.checking_snapshot &&
        state.tabs && TabCtrl_GetCurSel(state.tabs)==1 && state.show_metadata &&
        !state.show_candidate && !state.existing_tags_view;
}

std::wstring capture_rule_inventory(const PreviewState& state,
    NativeRuleInventoryFilter filter=NativeRuleInventoryFilter::All,
    std::wstring_view query={},std::string_view selected_id={}) {
    if(!rule_inventory_context_current(state))
        throw std::invalid_argument("Open current Review before inspecting its rules.");
    const auto rules=djmeta::parse_ruleset_json(state.captured_rules.json);
    const auto inventory=native_render_rule_inventory(rules,
        [](const std::string& value) { return from_utf8(value); },filter,query,selected_id);
    if(!inventory) throw std::invalid_argument("Ruleset inventory is invalid or too large.");
    return *inventory;
}

std::wstring checked_rule_inventory(PreviewState& state,
    NativeRuleInventoryFilter filter=NativeRuleInventoryFilter::All,
    std::wstring_view query={},std::string_view selected_id={}) {
    if(!rule_inventory_context_current(state))
        throw std::invalid_argument("Open current Review before inspecting its rules.");
    const NativeWorkflowAuditFence fence(state);
    fence.require_current();
    const auto captured=state.captured_rules;
    verify_rules_snapshot(captured);
    fence.require_current();
    const auto report=capture_rule_inventory(state,filter,query,selected_id);
    verify_rules_snapshot(captured);
    fence.require_current();
    if(!rule_inventory_context_current(state) ||
       !djmeta::rules_snapshot_matches(captured,state.captured_rules.json,
                                      state.captured_rules.source_label))
        throw std::invalid_argument("Ruleset or Review context changed; refresh.");
    return report;
}

void copy_rule_inventory(HWND dialog,PreviewState& state) {
    const NativeWorkflowAuditFence fence(state);
    const auto report=checked_rule_inventory(state);
    fence.require_current();
    native_copy_audit_text_to_clipboard(dialog,report);
    if(fence.current() && rule_inventory_context_current(state))
        SetDlgItemTextW(dialog,IDC_BATCH_HINT,
            L"Captured normalization rules copied in execution order. No rule or review decision changed.");
}

// Reuse the existing modeless, resizable, read-only report pane. The
// underlying Review grids, selection, decisions and rules stay unchanged.
void show_rule_report(HWND dialog,PreviewState& state,const std::wstring& report,
    const NativeWorkflowAuditFence& fence) {
    fence.require_current();
    if(dialog!=state.dialog || !IsWindow(state.plan_review) ||
       state.plan_review_visible || !rule_inventory_context_current(state))
        throw std::invalid_argument("Open current Review before viewing its rules.");
    if(report.empty() || report.size()>256u*1024u)
        throw std::invalid_argument("Rule report is empty or too large.");
    std::vector<HWND> hidden;
    for(HWND child=GetWindow(dialog,GW_CHILD);child;
        child=GetWindow(child,GW_HWNDNEXT)) {
        if(child==state.plan_review || child==state.tabs) continue;
        const int id=GetDlgCtrlID(child);
        if(id==IDC_BATCH_AUDIT || id==IDC_BATCH_REFRESH ||
           id==IDC_BATCH_HELP || id==IDCANCEL) continue;
        if(GetWindowLongPtrW(child,GWL_STYLE)&WS_VISIBLE) hidden.push_back(child);
    }
    if(!SetWindowTextW(state.plan_review,report.c_str()) ||
       GetWindowTextLengthW(state.plan_review)!=static_cast<int>(report.size())) {
        SetWindowTextW(state.plan_review,L"");
        throw std::runtime_error("Cannot display complete normalization rule report.");
    }
    if(!fence.current() || !rule_inventory_context_current(state)) {
        if(!state.retired) SetWindowTextW(state.plan_review,L"");
        return;
    }
    native_workspace_pop_tooltips(state.help_tooltips,
        {state.metadata_track_list,state.metadata_list,state.musicbrainz_details,state.list});
    state.plan_review_hidden_controls=std::move(hidden);
    state.rule_report_visible=true;
    state.plan_review_visible=true;
    for(const HWND child:state.plan_review_hidden_controls) ShowWindow(child,SW_HIDE);
    SetDlgItemTextW(dialog,IDC_BATCH_AUDIT,L"Back to Review");
    EnableWindow(GetDlgItem(dialog,IDC_BATCH_AUDIT),TRUE);
    ShowWindow(GetDlgItem(dialog,IDC_BATCH_AUDIT),SW_SHOW);
    ShowWindow(state.plan_review,SW_SHOW);
    SendMessageW(state.plan_review,EM_SETSEL,0,0);
    SendMessageW(state.plan_review,EM_SCROLLCARET,0,0);
    SetFocus(state.plan_review);
}

bool rule_editor_current(const PreviewState& state) {
    return state.rule_editor && state.rule_report_visible && state.plan_review_visible &&
        rule_inventory_context_current(state) &&
        state.workspace_generation==state.rule_editor->generation &&
        state.workflow_revision==state.rule_editor->revision &&
        state.online_context_version.matches(state.rule_editor->context) &&
        state.selected_track_index==state.rule_editor->source;
}

void invalidate_rule_editor_report(PreviewState& state) {
    if(!state.rule_editor) return;
    state.rule_editor->validated_replacement.reset();
    EnableWindow(GetDlgItem(state.dialog,IDC_RULE_DRAFT_COPY),FALSE);
    SetWindowTextW(state.plan_review,
        L"Detached rule draft: replacement changed. Preview impact before copying JSON.\r\n"
        L"Field, original match, priority and REVIEW/disabled status remain fixed.");
}

void show_rule_editor(HWND dialog,PreviewState& state,const djmeta::Rule& draft,
    bool imported,const std::wstring& report,const NativeWorkflowAuditFence& fence) {
    fence.require_current();
    if(state.rule_editor_busy || state.rule_editor)
        throw std::invalid_argument("Finish the current detached draft first.");
    const auto rules=djmeta::parse_ruleset_json(state.captured_rules.json);
    (void)djmeta::revise_detached_correction_rule(draft,draft.replacement,rules.rules);
    show_rule_report(dialog,state,report,fence);
    if(!fence.current() || !state.rule_report_visible || !state.plan_review_visible) {
        if(!state.retired) hide_plan_review(state);
        return;
    }
    const auto text=from_utf8(draft.replacement);
    if(!SetDlgItemTextW(dialog,IDC_RULE_DRAFT_REPLACEMENT,text.c_str()) ||
       read_control(dialog,IDC_RULE_DRAFT_REPLACEMENT)!=text) {
        hide_plan_review(state);
        throw std::runtime_error("Cannot display complete detached replacement.");
    }
    if(!fence.current() || !state.rule_report_visible || !state.plan_review_visible) {
        if(!state.retired) hide_plan_review(state);
        return;
    }
    PreviewState::DetachedRuleEditor session;
    session.baseline=draft; session.imported=imported;
    session.generation=state.workspace_generation;
    session.revision=state.workflow_revision;
    session.context=state.online_context_version.current();
    session.source=state.selected_track_index;
    session.validated_replacement=draft.replacement;
    state.rule_editor=std::move(session);
    for(const int editor_id:{IDC_RULE_DRAFT_REPLACEMENT_LABEL,IDC_RULE_DRAFT_REPLACEMENT,
            IDC_RULE_DRAFT_PREVIEW,IDC_RULE_DRAFT_RESET,IDC_RULE_DRAFT_COPY}) {
        if(!rule_editor_current(state)) return;
        ShowWindow(GetDlgItem(dialog,editor_id),SW_SHOW);
    }
    if(!rule_editor_current(state)) return;
    EnableWindow(GetDlgItem(dialog,IDC_RULE_DRAFT_COPY),TRUE);
    SetFocus(GetDlgItem(dialog,IDC_RULE_DRAFT_REPLACEMENT));
}

// Recheck the whole source batch and exact input before displaying/exporting.
void update_rule_editor(HWND dialog,PreviewState& state,bool copy_json) {
    const NativeWorkflowAuditFence fence(state);
    fence.require_current();
    if(!rule_editor_current(state) || state.rule_editor_busy)
        throw std::invalid_argument("Detached rule context changed; reopen the draft.");
    struct EditorBusyScope {
        bool& active;
        explicit EditorBusyScope(bool& value):active(value) { active=true; }
        ~EditorBusyScope() { active=false; }
    } busy(state.rule_editor_busy);
    const auto session=*state.rule_editor;
    const auto input=to_utf8(read_control(dialog,IDC_RULE_DRAFT_REPLACEMENT));
    if(copy_json && session.validated_replacement!=std::optional<std::string>(input))
        throw std::invalid_argument("Preview the current replacement before copying JSON.");
    const auto require_current=[&] {
        fence.require_current();
        if(!rule_editor_current(state) ||
           state.rule_editor->baseline.id!=session.baseline.id ||
           to_utf8(read_control(dialog,IDC_RULE_DRAFT_REPLACEMENT))!=input)
            throw std::invalid_argument("Detached rule or replacement changed during validation.");
    };
    const auto capture=[&] {
        require_current();
        const auto rules=djmeta::parse_ruleset_json(state.captured_rules.json);
        const auto revised=djmeta::revise_detached_correction_rule(session.baseline,input,rules.rules);
        return std::pair{capture_correction_rule_impact_report(state,revised,session.imported),
                         djmeta::serialize_correction_rule_draft(revised)};
    };
    revalidate_workspace(state,true);
    const auto result=capture();
    revalidate_workspace(state,true);
    if(result!=capture()) throw std::invalid_argument("Detached rule impact changed during validation.");
    require_current();
    if(!SetWindowTextW(state.plan_review,result.first.c_str()) ||
       GetWindowTextLengthW(state.plan_review)!=static_cast<int>(result.first.size()))
        throw std::runtime_error("Cannot display complete detached rule impact.");
    require_current();
    state.rule_editor->validated_replacement=input;
    EnableWindow(GetDlgItem(dialog,IDC_RULE_DRAFT_COPY),TRUE);
    if(copy_json) {
        require_current();
        native_copy_audit_text_to_clipboard(dialog,from_utf8(result.second));
    }
}

void show_rule_inventory(HWND dialog,PreviewState& state,NativeRuleInventoryFilter filter) {
    const NativeWorkflowAuditFence fence(state);
    const auto report=checked_rule_inventory(state,filter);
    show_rule_report(dialog,state,report,fence);
}

constexpr std::array<NativeRuleInventoryFilter,6> kRuleBrowserFilters{
    NativeRuleInventoryFilter::All,NativeRuleInventoryFilter::Enabled,
    NativeRuleInventoryFilter::Disabled,NativeRuleInventoryFilter::Safe,
    NativeRuleInventoryFilter::Confident,NativeRuleInventoryFilter::Review};

bool rule_browser_current(const PreviewState& state) {
    return state.rule_browser && state.rule_report_visible && state.plan_review_visible &&
        rule_inventory_context_current(state) &&
        state.workspace_generation==state.rule_browser->generation &&
        state.workflow_revision==state.rule_browser->revision &&
        state.online_context_version.matches(state.rule_browser->context);
}
struct RuleBrowserBusy {
    bool& flag;
    explicit RuleBrowserBusy(bool& value):flag(value) { flag=true; }
    ~RuleBrowserBusy() { flag=false; }
};
void set_rule_browser_detail(PreviewState& state,const std::wstring& report) {
    const HWND detail=GetDlgItem(state.dialog,IDC_RULE_BROWSER_DETAIL);
    if(!SetWindowTextW(detail,report.c_str()) ||
       GetWindowTextLengthW(detail)!=static_cast<int>(report.size()))
        throw std::runtime_error("Cannot display complete rule detail.");
    SendMessageW(detail,EM_SETSEL,0,0);
    SendMessageW(detail,EM_SCROLLCARET,0,0);
}
void invalidate_rule_browser(PreviewState& state) {
    if(!state.rule_browser) return;
    RuleBrowserBusy busy(state.rule_browser_busy);
    state.rule_browser->applied=false;
    state.rule_browser->ids.clear();
    const HWND list=GetDlgItem(state.dialog,IDC_RULE_BROWSER_LIST);
    EnableWindow(list,FALSE);
    ListView_DeleteAllItems(list);
    set_rule_browser_detail(state,L"Filter changed. Choose Apply filter to inspect the captured rules.");
}
void populate_rule_browser(PreviewState& state) {
    const NativeWorkflowAuditFence fence(state);
    fence.require_current();
    if(!rule_browser_current(state) || state.rule_browser_busy)
        throw std::invalid_argument("Rule browser context changed; reopen.");
    RuleBrowserBusy busy(state.rule_browser_busy);
    const auto position=SendDlgItemMessageW(state.dialog,IDC_RULE_BROWSER_FILTER,CB_GETCURSEL,0,0);
    if(position<0 || static_cast<std::size_t>(position)>=kRuleBrowserFilters.size())
        throw std::invalid_argument("Select a rule filter.");
    const auto browser_filter=kRuleBrowserFilters[static_cast<std::size_t>(position)];
    const auto query=read_control(state.dialog,IDC_RULE_BROWSER_QUERY);
    if(!native_rule_browser_query_valid(query))
        throw std::invalid_argument("Rule search must contain at most 128 characters without control characters.");
    const auto report=checked_rule_inventory(state,browser_filter,query);
    fence.require_current();
    if(!rule_browser_current(state)) return;
    const auto rules=djmeta::parse_ruleset_json(state.captured_rules.json);
    const auto ordered=native_rule_inventory_order(rules);
    const auto wide=[](const std::string& value) { return from_utf8(value); };
    const HWND list=GetDlgItem(state.dialog,IDC_RULE_BROWSER_LIST);
    state.rule_browser->applied=false;
    state.rule_browser->ids.clear();
    EnableWindow(list,FALSE);
    ListView_DeleteAllItems(list);
    for(const auto* rule:ordered) {
        if(!native_rule_browser_matches(*rule,browser_filter,query,wide)) continue;
        if(!rule_browser_current(state)) return;
        const auto ordinal=static_cast<int>(state.rule_browser->ids.size());
        const auto name=native_evidence_receipt_escape(wide(rule->id));
        LVITEMW item{};
        item.mask=LVIF_TEXT|LVIF_PARAM;
        item.iItem=ordinal; item.pszText=const_cast<LPWSTR>(name.c_str());
        item.lParam=static_cast<LPARAM>(ordinal+1);
        if(ListView_InsertItem(list,&item)!=ordinal)
            throw std::runtime_error("Cannot display complete rule table.");
        const auto priority=std::to_wstring(rule->priority);
        const wchar_t* safety=rule->safety==djmeta::SafetyClass::Safe?L"SAFE":
            rule->safety==djmeta::SafetyClass::Confident?L"CONFIDENT":L"REVIEW";
        const wchar_t* cells[]{priority.c_str(),rule->enabled?L"Enabled":L"Disabled",safety};
        for(int column=1;column<=3;++column) {
            LVITEMW cell{};
            cell.mask=LVIF_TEXT; cell.iItem=ordinal; cell.iSubItem=column;
            cell.pszText=const_cast<LPWSTR>(cells[column-1]);
            // Use the ordinary stored-item contract, not the owner-data
            // callback path used by the main Review table.
            if(!SendMessageW(list,LVM_SETITEMW,0,reinterpret_cast<LPARAM>(&cell)))
                throw std::runtime_error("Cannot set rule table cell "+std::to_string(column)+
                    " at row "+std::to_string(ordinal)+".");
            wchar_t actual[64]{};
            LVITEMW readback{}; readback.iSubItem=column;
            readback.pszText=actual; readback.cchTextMax=64;
            const auto copied=SendMessageW(list,LVM_GETITEMTEXTW,
                static_cast<WPARAM>(ordinal),reinterpret_cast<LPARAM>(&readback));
            if(copied<0 || static_cast<std::size_t>(copied)!=std::wstring_view(cells[column-1]).size() ||
               std::wstring_view(actual)!=cells[column-1])
                throw std::runtime_error("Rule table cell readback differs at column "+
                    std::to_string(column)+".");
        }
        if(!rule_browser_current(state)) return;
        state.rule_browser->ids.push_back(rule->id);
    }
    fence.require_current();
    if(!rule_browser_current(state) ||
       ListView_GetItemCount(list)!=static_cast<int>(state.rule_browser->ids.size()) ||
       read_control(state.dialog,IDC_RULE_BROWSER_QUERY)!=query ||
       SendDlgItemMessageW(state.dialog,IDC_RULE_BROWSER_FILTER,CB_GETCURSEL,0,0)!=position)
        throw std::invalid_argument("Rule table or search changed during validation.");
    set_rule_browser_detail(state,report);
    fence.require_current();
    if(!rule_browser_current(state)) return;
    state.rule_browser->filter=browser_filter;
    state.rule_browser->query=query;
    state.rule_browser->applied=true;
    EnableWindow(list,TRUE);
}
void select_rule_browser_detail(PreviewState& state) {
    const NativeWorkflowAuditFence fence(state);
    fence.require_current();
    if(!rule_browser_current(state) || !state.rule_browser->applied || state.rule_browser_busy)
        return;
    RuleBrowserBusy busy(state.rule_browser_busy);
    const HWND list=GetDlgItem(state.dialog,IDC_RULE_BROWSER_LIST);
    const auto row=ListView_GetNextItem(list,-1,LVNI_SELECTED);
    std::string selected_id;
    const auto current_row=[&] {
        if(!rule_browser_current(state) || !state.rule_browser->applied ||
           ListView_GetItemCount(list)!=static_cast<int>(state.rule_browser->ids.size()) ||
           ListView_GetNextItem(list,-1,LVNI_SELECTED)!=row) return false;
        if(row<0) return true;
        if(static_cast<std::size_t>(row)>=state.rule_browser->ids.size()) return false;
        const auto& id=state.rule_browser->ids[static_cast<std::size_t>(row)];
        if(!selected_id.empty() && id!=selected_id) return false;
        const auto expected=native_evidence_receipt_escape(from_utf8(id));
        if(expected.size()>16384) return false;
        std::wstring actual(expected.size()+2,L'\0');
        LVITEMW item{}; item.mask=LVIF_PARAM|LVIF_TEXT; item.iItem=row;
        item.pszText=actual.data(); item.cchTextMax=static_cast<int>(actual.size());
        return SendMessageW(list,LVM_GETITEMW,0,reinterpret_cast<LPARAM>(&item))!=FALSE &&
            item.lParam==static_cast<LPARAM>(row+1) &&
            std::wstring_view(actual.c_str())==expected;
    };
    if(!current_row()) throw std::invalid_argument("Rule row identity changed.");
    if(row>=0) selected_id=state.rule_browser->ids[static_cast<std::size_t>(row)];
    const auto browser_filter=state.rule_browser->filter;
    const auto query=state.rule_browser->query;
    const auto report=checked_rule_inventory(state,browser_filter,query,selected_id);
    fence.require_current();
    const auto position=SendDlgItemMessageW(state.dialog,IDC_RULE_BROWSER_FILTER,CB_GETCURSEL,0,0);
    if(!current_row() || read_control(state.dialog,IDC_RULE_BROWSER_QUERY)!=query ||
       position<0 || static_cast<std::size_t>(position)>=kRuleBrowserFilters.size() ||
       kRuleBrowserFilters[static_cast<std::size_t>(position)]!=browser_filter)
        throw std::invalid_argument("Rule selection or filter changed during validation.");
    set_rule_browser_detail(state,report);
}
void show_rule_browser(HWND dialog,PreviewState& state) {
    const NativeWorkflowAuditFence fence(state);
    const auto report=checked_rule_inventory(state);
    show_rule_report(dialog,state,report,fence);
    fence.require_current();
    if(!state.rule_report_visible || !state.plan_review_visible) return;
    try {
        PreviewState::RuleBrowser browser;
        browser.generation=state.workspace_generation;
        browser.revision=state.workflow_revision;
        browser.context=state.online_context_version.current();
        state.rule_browser=std::move(browser);
        SendDlgItemMessageW(dialog,IDC_RULE_BROWSER_FILTER,CB_SETCURSEL,0,0);
        SetDlgItemTextW(dialog,IDC_RULE_BROWSER_QUERY,L"");
        populate_rule_browser(state);
        fence.require_current();
        if(!rule_browser_current(state)) return;
        // Publish the overview as one transition. Focusing a native
        // single-selection list may select a row implicitly; opening the
        // browser must instead leave the overview visible until explicit
        // list interaction. Suppress intermediate native notifications.
        {
            RuleBrowserBusy busy(state.rule_browser_busy);
            for(const int browser_id:{IDC_RULE_BROWSER_FILTER_LABEL,IDC_RULE_BROWSER_FILTER,
                    IDC_RULE_BROWSER_QUERY_LABEL,IDC_RULE_BROWSER_QUERY,IDC_RULE_BROWSER_SEARCH,
                    IDC_RULE_BROWSER_LIST,IDC_RULE_BROWSER_DETAIL}) {
                if(!rule_browser_current(state)) return;
                ShowWindow(GetDlgItem(dialog,browser_id),SW_SHOW);
            }
            if(!rule_browser_current(state)) return;
            layout_rule_browser(state);
            SetFocus(GetDlgItem(dialog,IDC_RULE_BROWSER_QUERY));
            if(!rule_browser_current(state)) return;
            ShowWindow(state.plan_review,SW_HIDE);
            const HWND list=GetDlgItem(dialog,IDC_RULE_BROWSER_LIST);
            ListView_SetItemState(list,-1,0,LVIS_SELECTED|LVIS_FOCUSED);
            if(!rule_browser_current(state)) return;
            set_rule_browser_detail(state,report);
            fence.require_current();
            if(!rule_browser_current(state) || !state.rule_browser->applied ||
               ListView_GetSelectedCount(list)!=0 ||
               ListView_GetItemCount(list)!=static_cast<int>(state.rule_browser->ids.size()))
                throw std::runtime_error("Incomplete native rule browser publication.");
        }
    } catch(...) {
        if(!state.retired) hide_plan_review(state);
        throw;
    }
}

HMENU create_rule_inventory_filter_menu() {
    const HMENU menu=CreatePopupMenu();
    if(!menu) return nullptr;
    for(const unsigned id:{kNativeRuleEnabledViewCommand,kNativeRuleDisabledViewCommand,
                           kNativeRuleSafeViewCommand,kNativeRuleConfidentViewCommand,
                           kNativeRuleReviewViewCommand}) {
        const auto filter=native_rule_inventory_view_filter(id);
        if(!filter || !AppendMenuW(menu,MF_STRING,id,native_rule_inventory_filter_label(*filter))) {
            DestroyMenu(menu); return nullptr;
        }
    }
    return menu;
}

HMENU create_normalization_review_copy_menu(bool allowed,bool select_allowed=false,
    bool pending_allowed=false,bool pending_only=false,bool draft_allowed=false,
    bool clipboard_impact_allowed=false,bool inventory_allowed=false) {
    const HMENU menu=CreatePopupMenu();
    if(menu && !AppendMenuW(menu,MF_STRING|(allowed?MF_ENABLED:MF_GRAYED),kNativeReviewReceiptCommand,
                            L"Copy selected normalization review (Ctrl+C, read-only)")) {
        DestroyMenu(menu); return nullptr;
    }
    if(menu && !AppendMenuW(menu,MF_STRING|(select_allowed?MF_ENABLED:MF_GRAYED),
                            kNativeReviewSelectVisibleCommand,L"Select visible proposals (Ctrl+A, current track)")) {
        DestroyMenu(menu); return nullptr;
    }
    if(menu && !AppendMenuW(menu,MF_STRING|(pending_allowed?MF_ENABLED:MF_GRAYED)|
                            (pending_only?MF_CHECKED:MF_UNCHECKED),kNativeReviewPendingFilterCommand,
                            L"Show pending proposals only (display filter)")) {
        DestroyMenu(menu); return nullptr;
    }
    if(menu && !AppendMenuW(menu,MF_STRING|(draft_allowed?MF_ENABLED:MF_GRAYED),
                            kNativeCorrectionRuleDraftCommand,
                            L"Create rule from my correction (copy disabled REVIEW draft + impact)")) {
        DestroyMenu(menu); return nullptr;
    }
    if(menu && !AppendMenuW(menu,MF_STRING|(draft_allowed?MF_ENABLED:MF_GRAYED),
                            kNativeCorrectionRuleJsonCommand,
                            L"Copy correction rule JSON (disabled REVIEW rule; transfer only)")) {
        DestroyMenu(menu); return nullptr;
    }
    if(menu && !AppendMenuW(menu,MF_STRING|(clipboard_impact_allowed?MF_ENABLED:MF_GRAYED),
                            kNativeClipboardRuleImpactCommand,
                            L"Copy impact of clipboard rule draft (replaces clipboard; read-only)")) {
        DestroyMenu(menu); return nullptr;
    }
    if(menu && !AppendMenuW(menu,MF_STRING|(inventory_allowed?MF_ENABLED:MF_GRAYED),
                            kNativeRuleInventoryCommand,L"Copy normalization rule inventory (read-only)")) {
        DestroyMenu(menu); return nullptr;
    }
    if(menu && !AppendMenuW(menu,MF_STRING|(inventory_allowed?MF_ENABLED:MF_GRAYED),
                            kNativeRuleInventoryViewCommand,L"View normalization rules (read-only)")) {
        DestroyMenu(menu); return nullptr;
    }
    if(menu && !AppendMenuW(menu,MF_STRING|(draft_allowed?MF_ENABLED:MF_GRAYED),
                            kNativeCorrectionRuleViewCommand,L"Preview my correction rule impact (read-only)")) {
        DestroyMenu(menu); return nullptr;
    }
    if(menu && !AppendMenuW(menu,MF_STRING|(clipboard_impact_allowed?MF_ENABLED:MF_GRAYED),
                            kNativeClipboardRuleViewCommand,L"Preview clipboard rule impact (keeps JSON)")) {
        DestroyMenu(menu); return nullptr;
    }
    if(!menu) return nullptr;
    const HMENU filters=create_rule_inventory_filter_menu();
    if(!filters || !AppendMenuW(menu,MF_POPUP|(inventory_allowed?MF_ENABLED:MF_GRAYED),
                               reinterpret_cast<UINT_PTR>(filters),L"View rules by filter (read-only)")) {
        if(filters) DestroyMenu(filters);
        DestroyMenu(menu); return nullptr;
    }
    if(!AppendMenuW(menu,MF_STRING|(draft_allowed?MF_ENABLED:MF_GRAYED),
                    kNativeCorrectionRuleEditCommand,L"Edit my correction rule draft (preview only)") ||
       !AppendMenuW(menu,MF_STRING|(clipboard_impact_allowed?MF_ENABLED:MF_GRAYED),
                    kNativeClipboardRuleEditCommand,L"Edit clipboard rule draft (preview only)") ||
       !AppendMenuW(menu,MF_STRING|(inventory_allowed?MF_ENABLED:MF_GRAYED),
                    kNativeRuleBrowserCommand,L"Browse normalization rules")) {
        DestroyMenu(menu); return nullptr;
    }
    return menu;
}

void toggle_review_pending_filter(PreviewState& state) {
    (void)current_normalization_review_analysis(state); // Empty views can still restore All.
    const bool before=state.review_pending_only;
    state.review_pending_only=!before;
    try {
        update_metadata_table(state);
        store_review_pending_only(state.review_pending_only);
    } catch(...) {
        state.review_pending_only=before;
        update_metadata_table(state);
        throw;
    }
}

void copy_normalization_review_receipt(HWND dialog,PreviewState& state) {
    const auto source=state.selected_track_index;
    const auto generation=state.workspace_generation;
    const auto before=capture_normalization_review_receipt(state);
    const auto handle=state.entries[source].handle;
    SetDlgItemTextW(dialog,IDC_BATCH_HINT,L"Checking the selected normalization review before copying...");
    UpdateWindow(dialog);
    revalidate_workspace(state);
    if(state.retired) return;
    if(state.workspace_generation!=generation || state.selected_track_index!=source ||
       source>=state.entries.size() || state.entries[source].handle!=handle ||
       before!=capture_normalization_review_receipt(state))
        throw std::invalid_argument("Review source, selection or decisions changed during recheck.");
    native_copy_audit_text_to_clipboard(dialog,before);
    SetDlgItemTextW(dialog,IDC_BATCH_HINT,
        L"Selected normalization review copied: original, rule proposal, current preview value and decision. Read-only; no writes authorized.");
}

// Read-only History receipt; a selected row maps to its original filtered
// event identity, never to a mutable ListView caption or a write approval.
void copy_session_preview_history(HWND dialog,PreviewState& state,
                                  bool selected_only) {
    if(!state.history_source_query.valid ||
       !state.tabs || TabCtrl_GetCurSel(state.tabs)!=3 ||
       !state.history_list || state.stale || state.refreshing ||
       state.checking_snapshot || state.entries.empty())
        throw std::invalid_argument("History requires a fresh visible workspace.");
    const auto visible=preview_history_visible_indices(
        state.preview_history,state.history_filter,state.history_source_query.source);
    if(visible.empty() || visible!=state.history_view_order ||
       !native_history_rows_match(state.history_list,state.history_visible_sequences))
        throw std::invalid_argument("History filter or native row identities changed; refresh.");
    std::optional<std::size_t> selected;
    std::optional<std::size_t> selected_sequence;
    if(selected_only) {
        if(ListView_GetSelectedCount(state.history_list)!=1)
            throw std::invalid_argument(
                "Select exactly one History row or copy the filtered view.");
        const int row=ListView_GetNextItem(state.history_list,-1,LVNI_SELECTED);
        if(row<0 || static_cast<std::size_t>(row)>=visible.size())
            throw std::invalid_argument("History selection is out of range.");
        LVITEMW native_row{};
        native_row.mask=LVIF_PARAM;
        native_row.iItem=row;
        if(!(::SendMessageW(state.history_list, LVM_GETITEMW, 0, reinterpret_cast<LPARAM>(&native_row)) != 0) ||
           !preview_history_row_identity_matches(
               state.preview_history,visible,static_cast<std::size_t>(row),
               static_cast<std::size_t>(native_row.lParam)))
            throw std::invalid_argument("History row identity changed; refresh.");
        selected=static_cast<std::size_t>(row);
        selected_sequence=static_cast<std::size_t>(native_row.lParam);
    }
    // Full captured-source and rule recheck before an exact-session receipt.
    revalidate_workspace(state,true);
    if(state.retired) return;
    if(state.stale || state.refreshing || state.checking_snapshot ||
       !native_history_rows_match(state.history_list,state.history_visible_sequences) ||
       state.history_view_order!=preview_history_visible_indices(
           state.preview_history,state.history_filter,
           state.history_source_query.source))
        throw std::invalid_argument("History source changed; refresh before copying.");
    if(selected) {
        if(ListView_GetSelectedCount(state.history_list)!=1 ||
           ListView_GetNextItem(state.history_list,-1,LVNI_SELECTED)!=
               static_cast<int>(*selected))
            throw std::invalid_argument(
                "History selection changed during source recheck.");
        LVITEMW native_row{};
        native_row.mask=LVIF_PARAM;
        native_row.iItem=static_cast<int>(*selected);
        if(!(::SendMessageW(state.history_list, LVM_GETITEMW, 0, reinterpret_cast<LPARAM>(&native_row)) != 0) ||
           static_cast<std::size_t>(native_row.lParam)!=*selected_sequence ||
           !preview_history_row_identity_matches(
               state.preview_history,state.history_view_order,*selected,
               *selected_sequence))
            throw std::invalid_argument("History row changed during recheck.");
    }
    const auto receipt=preview_history_export_tsv(
        state.preview_history,state.history_filter,selected,state.entries.size(),
        state.history_source_query.source);
    if(!receipt)
        throw std::invalid_argument("History receipt empty, invalid or too large.");
    native_copy_audit_text_to_clipboard(dialog,*receipt);
    SetDlgItemTextW(dialog,IDC_BATCH_HINT,selected_only
        ? L"Selected History action copied (preview only; no writes)."
        : L"Filtered session History copied (preview only; no writes).");
}

// One mark-only display refresh for single/all/range notifications.
void refresh_master_mark_caption(PreviewState& state,bool review_caption=true) {
    if(review_caption) update_local_review_hint(state);
    const auto gate=publish_marked_precision_cue_gate(state);
    if(state.show_candidate && !state.stale && !state.cue_target_job &&
       !state.discogs_request && !state.musicbrainz_request &&
       !state.beatport_public_request) {
        auto hint=read_control(state.dialog,IDC_BATCH_HINT);
        constexpr std::wstring_view marker=L" Precision CUE entry: ";
        if(const auto suffix=hint.rfind(marker); suffix!=std::wstring::npos)
            hint.resize(suffix);
        hint+=marker;
        hint+=gate.reason;
        SetDlgItemTextW(state.dialog,IDC_BATCH_HINT,hint.c_str());
    }
}

bool restore_protected_master_marks(PreviewState& state,int first,int last,
                                    UINT old_state,UINT new_state) {
    if(state.updating_track_selection ||
       (state.online_included_fields.empty() && !state.checking_snapshot))
        return false;
    state.updating_track_selection=true;
    const auto restored=native_restore_online_master_marks(
        state.metadata_track_list,state.track_view_order,state.selected_track_index,
        first,last,old_state,new_state);
    state.updating_track_selection=false;
    if(restored==NativeOnlineMarkRestore::Unchanged) return false;
    if(restored==NativeOnlineMarkRestore::Invalid) {
        mark_stale_workspace(state);
        return true;
    }
    refresh_master_mark_caption(state);
    SetDlgItemTextW(state.dialog,IDC_BATCH_HINT,
        state.checking_snapshot ? kSourceValidationPending :
        L"Included online fields belong to this source. "
        L"Double-click/Enter to switch with confirmation, or "
        L"Reset online preview. Nothing was discarded.");
    return true;
}

bool file_cue_navigation_ready(HWND dialog,const PreviewState& state,
                               std::uint64_t generation,bool before_discard=false) {
    if(!IsWindow(dialog) || g_workspace!=dialog || g_workspace_generation!=generation ||
       GetWindowLongPtrW(dialog,GWLP_USERDATA)!=reinterpret_cast<LONG_PTR>(&state))
        return false;
    if(state.stale || state.refreshing || state.checking_snapshot) return false;
    if(TabCtrl_GetCurSel(state.tabs)!=2 || state.show_metadata ||
       g_cue_target_job || (!before_discard && !state.online_included_fields.empty())) {
        SetDlgItemTextW(dialog,IDC_BATCH_HINT,
            L"CUE navigation context changed; retry from File locations after inspection finishes.");
        return false;
    }
    return true;
}

// The same exact HWND selection transaction is used by all three File
// locations -> CUE routes. Reject duplicate/stale source maps before marks
// change; suppress the intermediate owner-data notifications.
bool select_cue_navigation_target(PreviewState& state,std::size_t source) {
    const bool was_updating=state.updating_track_selection;
    state.updating_track_selection=true;
    std::optional<int> focused;
    try {
        focused=native_focus_verified_physical_source(
            state.metadata_track_list,state.track_view_order,source,state.entries.size());
    } catch(...) {
        state.updating_track_selection=was_updating;
        throw;
    }
    state.updating_track_selection=was_updating;
    if(!focused) return false;
    state.selected_track_index=source;
    return true;
}

bool open_cue_navigation_target(HWND dialog,PreviewState& state,std::size_t source) {
    clear_track_name_query(state);
    state.track_discovery=djmeta::TrackDiscovery::All;
    state.metadata_focus=djmeta::MetadataFocus::All;
    SendDlgItemMessageW(dialog,IDC_METADATA_TRACK_FILTER,CB_SETCURSEL,0,0);
    SendDlgItemMessageW(dialog,IDC_METADATA_FILTER,CB_SETCURSEL,2,0);
    state.selected_track_index=source;
    update_master_table(state);
    if(!select_cue_navigation_target(state,source)) {
        mark_stale_workspace(state);
        return false;
    }
    // Find & compare is tab 0. Publish the final selected marks and detail
    // through the normal page repaint, not a Review tab with Find controls.
    TabCtrl_SetCurSel(state.tabs,0);
    show_preview_page(dialog,state,true,true);
    if(!IsWindowEnabled(GetDlgItem(dialog,IDC_METADATA_INSPECT_CUE))) {
        SetDlgItemTextW(dialog,IDC_BATCH_HINT,L"CUE source is not inspectable; refresh.");
        return false;
    }
    return true;
}

INT_PTR CALLBACK batch_dialog_proc(HWND dialog, UINT message, WPARAM wp, LPARAM lp) {
    if (message == WM_INITDIALOG) {
        auto owner=std::move(g_pending_state);
        auto* state=owner.get();
        if(!state || state!=reinterpret_cast<PreviewState*>(lp)) return FALSE;
        g_workspace_owner=owner;
        g_workspace=dialog;
        state->workspace_generation=++g_workspace_generation;
        state->dialog=dialog;
        SetWindowLongPtrW(dialog, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(state));
        try {
        state->dark.AddDialogWithControls(dialog);
        state->list = GetDlgItem(dialog, IDC_BATCH_LIST);
        state->plan_review = GetDlgItem(dialog, IDC_BATCH_PLAN_REVIEW);
        if(!state->plan_review ||
           !(GetWindowLongPtrW(state->plan_review,GWL_STYLE)&ES_READONLY))
            throw std::runtime_error("Required read-only plan review missing.");
        ShowWindow(state->plan_review,SW_HIDE);
        for(const int editor_id:{IDC_RULE_DRAFT_REPLACEMENT_LABEL,IDC_RULE_DRAFT_REPLACEMENT,
                IDC_RULE_DRAFT_PREVIEW,IDC_RULE_DRAFT_RESET,IDC_RULE_DRAFT_COPY}) {
            if(!GetDlgItem(dialog,editor_id))
                throw std::runtime_error("Required detached rule editor control missing.");
            ShowWindow(GetDlgItem(dialog,editor_id),SW_HIDE);
        }
        SendDlgItemMessageW(dialog,IDC_RULE_DRAFT_REPLACEMENT,EM_SETLIMITTEXT,512,0);
        for(const int browser_id:{IDC_RULE_BROWSER_FILTER_LABEL,IDC_RULE_BROWSER_FILTER,
                IDC_RULE_BROWSER_QUERY_LABEL,IDC_RULE_BROWSER_QUERY,IDC_RULE_BROWSER_SEARCH,
                IDC_RULE_BROWSER_LIST,IDC_RULE_BROWSER_DETAIL}) {
            if(!GetDlgItem(dialog,browser_id))
                throw std::runtime_error("Required rule browser control missing.");
            ShowWindow(GetDlgItem(dialog,browser_id),SW_HIDE);
        }
        SendDlgItemMessageW(dialog,IDC_RULE_BROWSER_QUERY,EM_SETLIMITTEXT,128,0);
        // Reuse the native IME-aware edit routing, with separate composition
        // state for each input. Neither rule edit can launch a provider job.
        if(!SetWindowSubclass(GetDlgItem(dialog,IDC_RULE_BROWSER_QUERY),
              native_query_edit_keyboard_proc,1,
              reinterpret_cast<DWORD_PTR>(&state->rule_browser_keyboard)) ||
           !SetWindowSubclass(GetDlgItem(dialog,IDC_RULE_DRAFT_REPLACEMENT),
              native_query_edit_keyboard_proc,1,
              reinterpret_cast<DWORD_PTR>(&state->rule_draft_keyboard)))
            throw std::runtime_error("Unable to attach rule keyboard actions.");
        for(const auto browser_filter:kRuleBrowserFilters) {
            const auto result=SendDlgItemMessageW(dialog,IDC_RULE_BROWSER_FILTER,CB_ADDSTRING,0,
                reinterpret_cast<LPARAM>(native_rule_inventory_filter_label(browser_filter)));
            if(result==CB_ERR || result==CB_ERRSPACE)
                throw std::runtime_error("Cannot populate rule browser filters.");
        }
        const HWND rule_list=GetDlgItem(dialog,IDC_RULE_BROWSER_LIST);
        const auto rule_list_style=GetWindowLongPtrW(rule_list,GWL_STYLE);
        if((rule_list_style&LVS_TYPEMASK)!=LVS_REPORT || (rule_list_style&LVS_OWNERDATA))
            throw std::runtime_error("Rule browser requires a stored-item report list.");
        SendMessageW(rule_list,CCM_SETUNICODEFORMAT,TRUE,0);
        ListView_SetExtendedListViewStyle(rule_list,LVS_EX_FULLROWSELECT|LVS_EX_DOUBLEBUFFER);
        add_column(rule_list,0,L"Rule ID",220);
        add_column(rule_list,1,L"Priority",65);
        add_column(rule_list,2,L"State",75);
        add_column(rule_list,3,L"Safety",90);
        state->history_list = GetDlgItem(dialog, IDC_BATCH_HISTORY_LIST);
        state->metadata_list = GetDlgItem(dialog, IDC_METADATA_LIST);
        state->musicbrainz_details = GetDlgItem(dialog, IDC_METADATA_MB_DETAILS);
        state->musicbrainz_details_label = GetDlgItem(dialog, IDC_METADATA_MB_DETAIL_LABEL);
        state->metadata_track_list = GetDlgItem(dialog, IDC_METADATA_TRACK_LIST);
        state->metadata_filter = GetDlgItem(dialog, IDC_METADATA_FILTER);
        state->metadata_track_filter = GetDlgItem(dialog, IDC_METADATA_TRACK_FILTER);
        state->metadata_scope = GetDlgItem(dialog, IDC_METADATA_REVIEW_SCOPE);
        state->tabs = GetDlgItem(dialog, IDC_BATCH_TABS);
        if (!state->list || !state->history_list ||
            !GetDlgItem(dialog,IDC_BATCH_HISTORY_FILTER) ||
            !GetDlgItem(dialog,IDC_BATCH_HISTORY_SOURCE) ||
            !state->metadata_list || !state->musicbrainz_details ||
            !state->musicbrainz_details_label || !state->metadata_track_list ||
            !state->metadata_filter || !state->metadata_track_filter ||
            !state->metadata_scope || !state->tabs)
            throw std::runtime_error("Required native dialog controls missing.");
        for (const wchar_t* name : {L"1. Find & compare", L"2. Review proposals",
                                    L"3. Plan file locations", L"4. History", L"Precision CUE"}) {
            TCITEMW tab{};
            tab.mask = TCIF_TEXT;
            tab.pszText = const_cast<wchar_t*>(name);
            TabCtrl_InsertItem(state->tabs, TabCtrl_GetItemCount(state->tabs), &tab);
        }
        const auto workspace_defaults = load_workspace_defaults();
        TabCtrl_SetCurSel(state->tabs, workspace_defaults.opening_tab);
        ListView_SetExtendedListViewStyle(state->history_list,
            LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER);
        if(!native_setup_history_columns(state->history_list))
            throw std::runtime_error("Cannot initialize native History columns.");
        for(const wchar_t* choice:{L"All actions",L"Review decisions",
            L"Route previews",L"Undo actions",L"Provider lookups",
            L"Discogs editions",L"MusicBrainz editions",L"Beatport tracks",L"Precision CUE previews"})
            SendDlgItemMessageW(dialog,IDC_BATCH_HISTORY_FILTER,CB_ADDSTRING,
                0,reinterpret_cast<LPARAM>(choice));
        SendDlgItemMessageW(dialog,IDC_BATCH_HISTORY_FILTER,CB_SETCURSEL,0,0);
        SendDlgItemMessageW(dialog,IDC_BATCH_HISTORY_SOURCE,EM_LIMITTEXT,7,0);
        ListView_SetExtendedListViewStyle(state->metadata_track_list,
            LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER | LVS_EX_INFOTIP |
            LVS_EX_HEADERDRAGDROP);
        add_column(state->metadata_track_list, 0, L"Track", 173);
        add_column(state->metadata_track_list, 1, L"Music", 40);
        add_column(state->metadata_track_list, 2, L"Other", 40);
        add_column(state->metadata_track_list, 3, L"Review", 45);
        state->track_grid = load_track_grid_layout();
        apply_review_grid_controls(state->metadata_track_list, state->track_grid,
                                   current_dpi(state->metadata_track_list));
        ListView_SetExtendedListViewStyle(state->metadata_list,
            LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER | LVS_EX_INFOTIP |
            LVS_EX_HEADERDRAGDROP);
        ListView_SetExtendedListViewStyle(state->musicbrainz_details,
            LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER | LVS_EX_INFOTIP | LVS_EX_HEADERDRAGDROP);
        add_column(state->musicbrainz_details, 0, L"Field", 92);
        add_column(state->musicbrainz_details, 1, L"Original", 75);
        add_column(state->musicbrainz_details, 2, L"Suggested", 88);
        add_column(state->musicbrainz_details, 3, L"Status", 65);
        state->online_detail_grid=load_online_detail_grid_layout();
        state->online_detail_has_saved=has_saved_online_detail_grid_layout();
        add_column(state->metadata_list, 0, L"Field", 78);
        add_column(state->metadata_list, 1, L"Original", 95);
        add_column(state->metadata_list, 2, L"Proposed", 95);
        add_column(state->metadata_list, 3, L"Safety", 57);
        add_column(state->metadata_list, 4, L"Decision", 68);
        state->detail_grid = load_detail_grid_layout();
        state->review_pending_only=load_review_pending_only();
        state->candidate_track_grid = load_candidate_track_grid_layout();
        state->candidate_detail_grid = load_candidate_detail_grid_layout();
        apply_review_grid_controls(state->metadata_list, state->detail_grid,
                                   current_dpi(state->metadata_list));
        for (const wchar_t* focus : {L"Music proposals", L"Extended proposals",
                                      L"All proposals", L"All current tags (read-only)"})
            SendDlgItemMessageW(dialog, IDC_METADATA_FILTER, CB_ADDSTRING,
                0, reinterpret_cast<LPARAM>(focus));
        SendDlgItemMessageW(dialog, IDC_METADATA_FILTER, CB_SETCURSEL, 0, 0);
        for (const wchar_t* status : {L"All tracks", L"With proposals",
                                      L"Pending REVIEW", L"Pending any",
                                      L"Staged edits", L"Review completed",
                                      L"No proposals"})
            SendDlgItemMessageW(dialog, IDC_METADATA_TRACK_FILTER, CB_ADDSTRING,
                0, reinterpret_cast<LPARAM>(status));
        SendDlgItemMessageW(dialog, IDC_METADATA_TRACK_FILTER, CB_SETCURSEL, 0, 0);
        for (const wchar_t* scope : {L"Selected changes", L"Selected tracks",
                                     L"All tracks", L"Visible queue",
                                      L"Field: visible", L"Field: all"})
            SendDlgItemMessageW(dialog, IDC_METADATA_REVIEW_SCOPE, CB_ADDSTRING,
                0, reinterpret_cast<LPARAM>(scope));
        SendDlgItemMessageW(dialog, IDC_METADATA_REVIEW_SCOPE, CB_SETDROPPEDWIDTH, 175, 0);
        SendDlgItemMessageW(dialog, IDC_METADATA_REVIEW_SCOPE, CB_SETCURSEL, 0, 0);
        SendDlgItemMessageW(dialog, IDC_METADATA_MANUAL_INPUT, EM_LIMITTEXT, 16384, 0);
        // Do not truncate long, valid Beatport track slugs at the old MB text cap.
        SendDlgItemMessageW(dialog, IDC_METADATA_TAG_QUERY, EM_LIMITTEXT,128,0);
        SendDlgItemMessageW(dialog, IDC_METADATA_TAG_QUERY, EM_SETCUEBANNER,TRUE,
            reinterpret_cast<LPARAM>(L"Filter original field names (literal text)"));
        SendDlgItemMessageW(dialog, IDC_METADATA_NAME_QUERY, EM_LIMITTEXT,128,0);
        SendDlgItemMessageW(dialog, IDC_METADATA_NAME_QUERY, EM_SETCUEBANNER,TRUE,
            reinterpret_cast<LPARAM>(L"Filter captured filenames (literal text)"));
        SendDlgItemMessageW(dialog, IDC_METADATA_MB_QUERY, EM_LIMITTEXT,
            djmeta::online::maximum_public_beatport_url_length, 0);
        // Real EDIT subclass: Enter is an explicit user Search; Escape
        // cancels a pending lookup without discarding the workspace.
        if(!SetWindowSubclass(GetDlgItem(dialog,IDC_METADATA_MB_QUERY),
              native_query_edit_keyboard_proc,1,
              reinterpret_cast<DWORD_PTR>(&state->query_keyboard)))
            throw std::runtime_error("Unable to attach search keyboard actions.");
        SendDlgItemMessageW(dialog, IDC_METADATA_DISCOGS_TOKEN, EM_LIMITTEXT, 256, 0);
        for(const wchar_t* target:{
                L"Keep original date",L"DATE (year YYYY; explicit replace)",
                L"RELEASEDATE",L"ORIGINALDATE",L"DATE_RAW",L"PUBLISHDATE",
                L"PAIR: Master -> ORIGINALDATE, edition -> RELEASEDATE",
                L"PAIR: Master -> DATE, edition -> RELEASEDATE"})
            SendDlgItemMessageW(dialog,IDC_ONLINE_DATE_TARGET,CB_ADDSTRING,
                0,reinterpret_cast<LPARAM>(target));
        const int remembered_date=load_online_date_target_preference();
        SendDlgItemMessageW(dialog,IDC_ONLINE_DATE_TARGET,
            CB_SETCURSEL,remembered_date,0);
        SetDlgItemTextW(dialog,IDC_ONLINE_INCLUDE_FIELDS,
            remembered_date>=6 ? L"Preview both dates" :
                                 L"Include fields (preview)");
        SendDlgItemMessageW(dialog,IDC_ONLINE_DATE_TARGET,
            CB_SETDROPPEDWIDTH,360,0);
        for(const wchar_t* name:{L"MusicBrainz",L"Discogs (token)",
                                 L"Beatport + Crates"})
            SendDlgItemMessageW(dialog,IDC_METADATA_ONLINE_PROVIDER,CB_ADDSTRING,
                0,reinterpret_cast<LPARAM>(name));
        // Workspace 'first available' honors the profile's ranking while
        // preserving the existing explicit-only provider search workflow.
        // Deezer has no native lookup yet and is never auto-selected here.
        state->provider_preferences=load_online_provider_preferences();
        const int search_mode=workspace_defaults.online_provider == 3
            ? djmeta::online::first_supported_search_mode(
                state->provider_preferences)
            : workspace_defaults.online_provider;
        SendDlgItemMessageW(dialog,IDC_METADATA_ONLINE_PROVIDER,
            CB_SETCURSEL,search_mode,0);
        state->discogs_provider_selected = search_mode == 1;
        state->beatport_offline_selected = search_mode == 2;
        SendDlgItemMessageW(dialog, IDC_METADATA_MB_QUERY, EM_SETCUEBANNER,
            FALSE, reinterpret_cast<LPARAM>(
                state->beatport_offline_selected
                    ? L"Exact Beatport URL (or paste from clipboard)"
                    : state->discogs_provider_selected
                        ? L"Title or Discogs release/master URL"
                        : L"TITLE, album: NAME or MusicBrainz URL"));
        state->show_whitespace = workspace_defaults.show_whitespace;
        SendDlgItemMessageW(dialog, IDC_METADATA_VISIBLE_WHITESPACE,
            BM_SETCHECK, state->show_whitespace ? BST_CHECKED : BST_UNCHECKED, 0);

        ListView_SetExtendedListViewStyle(state->list,
            LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER |
            LVS_EX_INFOTIP | LVS_EX_HEADERDRAGDROP);
        add_column(state->list, 0, L"Source file", 170);
        add_column(state->list, 1, L"Profile", 82);
        add_column(state->list, 2, L"Proposed path (unverified)", 275);
        add_column(state->list, 3, L"Status", 160);
        for(const wchar_t* choice:{L"All file rows",L"Raw collisions",
            L"Unsafe / unqualified raw",L"Existing raw target",
            L"Raw target not inspected",L"Missing raw target",
            L"Pending metadata",L"No raw findings (NOT approved)",
            L"File action: BLOCKED",L"File action: RAW ONLY",
            L"File action: SKIP",L"CUE: all carriers",
            L"CUE: inspect / blocked",L"CUE: RAW only",
            L"CUE: original kept"})
            SendDlgItemMessageW(dialog,IDC_BATCH_LOCATION_FILTER,CB_ADDSTRING,
                0,reinterpret_cast<LPARAM>(choice));
        SendDlgItemMessageW(dialog,IDC_BATCH_LOCATION_FILTER,CB_SETCURSEL,0,0);
        for(const wchar_t* action:{L"Move",L"Copy",L"Rename",L"No file action"})
            SendDlgItemMessageW(dialog,IDC_BATCH_FILE_ACTION,CB_ADDSTRING,
                0,reinterpret_cast<LPARAM>(action));
        SendDlgItemMessageW(dialog,IDC_BATCH_FILE_ACTION,CB_SETCURSEL,0,0);
        state->layout = load_batch_table_layout();
        apply_column_layout(*state);
        const HWND batch_header = ListView_GetHeader(state->list);
        if (batch_header &&
            !SetWindowSubclass(batch_header, batch_header_proc, 1,
                reinterpret_cast<DWORD_PTR>(state)))
            throw std::runtime_error("Unable to attach batch column menu.");
        for (const HWND grid : {state->metadata_track_list, state->metadata_list}) {
            const HWND header = ListView_GetHeader(grid);
            if (!header || !SetWindowSubclass(header, batch_header_proc, 1,
                     reinterpret_cast<DWORD_PTR>(state)))
                throw std::runtime_error("Unable to attach review column menu.");
            if(!SetWindowSubclass(grid,native_review_split_keyboard_proc,1,0))
                throw std::runtime_error("Unable to attach accessible divider keys.");
        }
        // Provider detail is another native pane on the same right-hand side.
        if(!SetWindowSubclass(state->musicbrainz_details,
                native_review_split_keyboard_proc,1,0))
            throw std::runtime_error("Unable to attach online detail divider keys.");
        for (const int id : {IDC_BATCH_DESTINATION, IDC_BATCH_PATTERN})
            SendDlgItemMessageW(dialog, id, EM_LIMITTEXT, 16384, 0);
        SendDlgItemMessageW(dialog, IDC_BATCH_PROFILE_PICKER, CB_LIMITTEXT, 16384, 0);
        rebuild_route_picker(dialog,from_utf8(state->current_choice.display_name));
        int initial_profile = -1;
        for (std::size_t i = 0; i < legacy_move_route_count; ++i) {
            const auto& profile = legacy_move_routes[i];
            if (state->current_choice.display_name == profile.name &&
                state->current_choice.destination_root == profile.destination_root &&
                state->current_choice.titleformat_expression == profile.foobar_titleformat) {
                initial_profile = static_cast<int>(i);
                break;
            }
        }
        SendDlgItemMessageW(dialog, IDC_BATCH_PROFILE_PICKER, CB_SETCURSEL,
                            static_cast<WPARAM>(initial_profile), 0);
        SetDlgItemTextW(dialog, IDC_BATCH_PROFILE_PICKER,
                        from_utf8(state->current_choice.display_name).c_str());
        SetDlgItemTextW(dialog, IDC_BATCH_DESTINATION,
                        from_utf8(state->current_choice.destination_root).c_str());
        SetDlgItemTextW(dialog, IDC_BATCH_PATTERN,
                        from_utf8(state->current_choice.titleformat_expression).c_str());
        state->dialog = dialog;
        state->active_dpi = current_dpi(dialog);
        install_workspace_tooltips(*state);
        update_table(*state);
        update_master_table(*state);
        update_metadata_table(*state);
        state->review_split_offset_96=load_review_split_offset();
        show_preview_page(dialog, *state,
            workspace_defaults.opening_tab != 2,
            workspace_defaults.opening_tab == 0);
        if (workspace_defaults.opening_tab == 0)
            prefill_musicbrainz_query(*state,true);
        align_native_preview_form(dialog);
        capture_resize_layout(*state);
        restore_batch_dialog_window_size(*state);
        RECT initial_screen{};
        if(native_capture_normal_screen_bounds(dialog,initial_screen)) {
            state->last_normal_screen_bounds=initial_screen;
            state->has_last_normal_screen_bounds=true;
        }
        // Fit first-open headers to a bounded sample of real Unicode titles,
        // only while the profile still uses untouched factory widths.
        // Never recompute these during selection, sorting or tab navigation.
        const int native_dpi=current_dpi(state->metadata_track_list);
        const int ideal_title=fit_initial_track_title_column(
            state->metadata_track_list,state->cached_track_names,native_dpi);
        const auto track_defaults=default_track_grid_layout();
        if (state->track_grid.widths==track_defaults.widths)
            state->track_grid.widths[0]=ideal_title;
        if (state->candidate_track_grid.widths==
                (std::array<int,4>{280,75,90,85}))
            state->candidate_track_grid.widths[0]=ideal_title;
        apply_review_grid_controls(state->metadata_track_list,
            state->show_candidate ? state->candidate_track_grid:state->track_grid,
            native_dpi);
        modeless_dialog_manager::g_add(dialog);
        state->modeless_registered=true;
        return TRUE;
        } catch (...) {
            // WM_INITDIALOG returning FALSE does not abort creation. Always
            // destroy to release HWND and heap state on partial initialization.
            DestroyWindow(dialog);
            return TRUE;
        }
    }

    const auto dispatch_lease=g_workspace_owner;
    auto* state = reinterpret_cast<PreviewState*>(
        GetWindowLongPtrW(dialog, GWLP_USERDATA));
    if (!state || dispatch_lease.get()!=state || state->retired) return FALSE;

    if (message == WM_NCDESTROY) {
        // Fence nested dispatch before any teardown call can reenter.
        state->retired=true;
        state->stale=true;
        // The SDK owns the CUE worker lifetime; it contains no live HWND/state.
        if(state->cue_target_job) state->cue_target_job->request_stop();
        // A retained callback has already finished; unlike a still-running
        // SDK worker it will not arrive again to release the occupied slot.
        if(state->deferred_cue_completion &&
           g_cue_target_job==state->deferred_cue_completion->job->cancel)
            g_cue_target_job.reset();
        state->deferred_cue_completion.reset();
        // Network workers are joined before their native workspace is destroyed.
        // WinHTTP timeouts bound the shutdown join; workers never detach.
        // Forced host teardown can bypass Close; stop before joining.
        if(state->musicbrainz_request)
            request_readonly_network_stop(*state->musicbrainz_request);
        if(state->discogs_request)
            request_readonly_network_stop(*state->discogs_request);
        if(state->beatport_public_request)
            request_readonly_network_stop(*state->beatport_public_request);
        state->beatport_public_request.reset();
        state->beatport_public_context.reset();
        state->musicbrainz_request.reset();
        state->musicbrainz_context.reset();
        state->discogs_request.reset();
        state->discogs_context.reset();
        if (state->help_tooltips && IsWindow(state->help_tooltips)) {
            DestroyWindow(state->help_tooltips);
            state->help_tooltips=nullptr;
        }
        if (state->modeless_registered) {
            modeless_dialog_manager::g_remove(dialog);
            state->modeless_registered=false;
        }
        if (g_workspace == dialog) g_workspace=nullptr;
        SetWindowLongPtrW(dialog,GWLP_USERDATA,0);
        if(g_workspace_owner==dispatch_lease) g_workspace_owner.reset();
        // Outstanding dispatch leases release the retired state on unwind.
        return FALSE;
    }
    if (message == kPrecisionCueBackToStudio) {
        const HWND pane=studio_precision_cue_view(dialog);
        if(wp!=0 || !pane || reinterpret_cast<HWND>(lp)!=pane ||
           !state->precision_page_visible || TabCtrl_GetCurSel(state->tabs)!=4 ||
           !IsWindowVisible(pane)) return TRUE;
        if(state->checking_snapshot) {
            SetDlgItemTextW(dialog,IDC_BATCH_HINT,kSourceValidationPending);
            return TRUE;
        }
        const auto context=state->online_context_version.current();
        dismiss_workspace_tooltips(*state);
        if(state->retired || g_workspace_owner!=dispatch_lease || g_workspace!=dialog ||
           studio_precision_cue_view(dialog)!=pane || !state->precision_page_visible ||
           TabCtrl_GetCurSel(state->tabs)!=4 || !IsWindowVisible(pane) ||
           !state->online_context_version.matches(context)) return TRUE;
        TabCtrl_SetCurSel(state->tabs,0);
        show_preview_page(dialog,*state,true,true);
        if(!state->retired && g_workspace_owner==dispatch_lease && g_workspace==dialog &&
           TabCtrl_GetCurSel(state->tabs)==0)
            SetFocus(state->metadata_track_list);
        return TRUE;
    }
    if (message == kDeferredCueTargetDoneMessage) {
        state->cue_completion_posted=false;
        if(state->checking_snapshot || !state->deferred_cue_completion) return TRUE;
        auto completion=std::move(*state->deferred_cue_completion);
        state->deferred_cue_completion.reset();
        consume_external_cue_target_job(dialog,completion.generation,
            completion.context_version,completion.job,completion.host_aborted);
        return TRUE;
    }
    if (message == kReadOnlyNetworkDoneMessage) {
        if(state->checking_snapshot || state->provider_completion_active) {
            // Coalesce any number of duplicate notifications. The original
            // job/context remain owned by this workspace until real dispatch.
            state->provider_completion_deferred=true;
            return TRUE;
        }
        state->provider_completion_deferred=false;
        state->provider_completion_active=true;
        struct ProviderCompletionScope {
            PreviewState& state;
            ~ProviderCompletionScope() {
                state.provider_completion_active=false;
                if(!state.discogs_request && !state.musicbrainz_request && !state.beatport_public_request)
                    state.provider_completion_deferred=false;
                repost_deferred_workspace_completions(state);
            }
        } completion_scope{*state};
        // One active official provider worker at a time. A completion may
        // destroy the HWND when Close was requested: never touch state after.
        if(state->discogs_request &&
           readonly_network_finished(*state->discogs_request))
            consume_discogs_network(dialog,*state);
        else if(state->musicbrainz_request &&
                readonly_network_finished(*state->musicbrainz_request))
            consume_musicbrainz_network(dialog,*state);
        else if(state->beatport_public_request &&
                readonly_network_finished(*state->beatport_public_request))
            consume_beatport_public_network(dialog,*state);
        return TRUE;
    }
    if (native_workspace_dismisses_tooltip(message,wp)) {
        dismiss_workspace_tooltips(*state);
        if(state->retired || g_workspace_owner!=dispatch_lease || g_workspace!=dialog)
            return TRUE;
    }
    if(message==WM_WINDOWPOSCHANGED) {
        RECT normal_screen{};
        if(native_capture_normal_screen_bounds(dialog,normal_screen)) {
            state->last_normal_screen_bounds=normal_screen;
            state->has_last_normal_screen_bounds=true;
        }
        return FALSE; // Let the real dialog procedure emit WM_SIZE/WM_MOVE.
    }
    if (message == WM_CLOSE) {
        // The synchronous validator may still own references into entries.
        // Do not destroy the HWND/state underneath a nested UI Close.
        // An ordinary Close after the check still follows the existing
        // asynchronous network cancellation and teardown lifecycle.
        if(state->checking_snapshot) {
            SetDlgItemTextW(dialog,IDC_BATCH_HINT,
                L"Source validation still running; close again after it completes.");
            return TRUE;
        }
        if(state->cue_target_job) state->cue_target_job->request_stop();
        close_studio_precision_cue_generator(dialog);
        // Closing the modeless workspace must not freeze foobar while an
        // in-flight HTTPS request finishes. Hide, then destroy on completion.
        if((state->discogs_request &&
            !readonly_network_finished(*state->discogs_request)) ||
           (state->musicbrainz_request &&
            !readonly_network_finished(*state->musicbrainz_request)) ||
           (state->beatport_public_request &&
            !readonly_network_finished(*state->beatport_public_request))) {
            state->online_close_requested=true;
            if(state->discogs_request)
                request_readonly_network_stop(*state->discogs_request);
            if(state->musicbrainz_request)
                request_readonly_network_stop(*state->musicbrainz_request);
            if(state->beatport_public_request)
                request_readonly_network_stop(*state->beatport_public_request);
            // Keep HWND alive for the worker's completion notification;
            // a blocking WinHTTP call still observes its fixed timeouts.
            ShowWindow(dialog,SW_HIDE);
            return TRUE;
        }
        DestroyWindow(dialog);
        return TRUE;
    }
    if (message == WM_ACTIVATE && LOWORD(wp)!=WA_INACTIVE) {
        // The owned modal wrapper revalidates the full receipt on return.
        if(state->receipt_modal_active) return FALSE;
        // Do not present an old receipt as live after another application
        // or foobar window had a chance to change the underlying files.
        hide_plan_review(*state);
        revalidate_workspace(*state);
        return FALSE;
    }

    if (message == WM_GETMINMAXINFO && state->initial_window_width > 0) {
        auto* limits = reinterpret_cast<MINMAXINFO*>(lp);
        limits->ptMinTrackSize.x = state->initial_window_width;
        limits->ptMinTrackSize.y = state->initial_window_height;
        return TRUE;
    }
    if (message == WM_SIZE && state->initial_client_width > 0) {
        if(wp==SIZE_MAXIMIZED) state->last_nonminimized_maximized=true;
        else if(wp==SIZE_RESTORED)
            state->last_nonminimized_maximized=false;
        const auto width=static_cast<unsigned>(LOWORD(lp));
        const auto height=static_cast<unsigned>(HIWORD(lp));
        if (!native_workspace_should_relayout_on_size(wp,width,height))
            return TRUE; // Do not realign against an iconic/empty client.
        resize_batch_dialog(*state,static_cast<int>(width),
                           static_cast<int>(height));
        align_native_preview_form(dialog);
        return TRUE;
    }
    if (message == WM_SETCURSOR &&
        reinterpret_cast<HWND>(wp)==dialog && LOWORD(lp)==HTCLIENT &&
        state->show_metadata) {
        POINT cursor{};
        RECT master{},detail{};
        if(GetCursorPos(&cursor) && ScreenToClient(dialog,&cursor) &&
           current_review_split_rects(*state,master,detail) &&
           review_split_gap_hit(master,detail,cursor.x,cursor.y)) {
            SetCursor(LoadCursorW(nullptr,IDC_SIZEWE));
            return TRUE;
        }
    }
    if (message == WM_LBUTTONDOWN && state->show_metadata) {
        RECT master{},detail{};
        const int x=static_cast<short>(LOWORD(lp));
        const int y=static_cast<short>(HIWORD(lp));
        if(current_review_split_rects(*state,master,detail) &&
           review_split_gap_hit(master,detail,x,y)) {
            state->split_dragging=true;
            state->split_drag_start_x=x;
            state->split_drag_start_offset_96=state->review_split_offset_96;
            SetCapture(dialog);
            return TRUE;
        }
    }
    if (message == WM_MOUSEMOVE && state->split_dragging) {
        const int x=static_cast<short>(LOWORD(lp));
        const int wanted_96=state->split_drag_start_offset_96+
            MulDiv(x-state->split_drag_start_x,96,state->active_dpi);
        apply_review_split_offset(*state,wanted_96);
        return TRUE;
    }
    if (message == WM_LBUTTONUP && state->split_dragging) {
        state->split_dragging=false;
        if(GetCapture()==dialog) ReleaseCapture();
        return TRUE;
    }
    if (message == WM_CAPTURECHANGED && state->split_dragging) {
        state->split_dragging=false;
        return FALSE;
    }
    if (message == WM_EXITSIZEMOVE) {
        // Native buttons and hidden tab siblings must not leave paint ghosts
        // when a user stops dragging the window edge.
        RedrawWindow(dialog, nullptr, nullptr,
                     RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN | RDW_UPDATENOW);
        return TRUE;
    }

    if(message==kNativeQueryKeyMessage) {
        const HWND input=reinterpret_cast<HWND>(lp);
        const HWND browser_input=GetDlgItem(dialog,IDC_RULE_BROWSER_QUERY);
        const HWND draft_input=GetDlgItem(dialog,IDC_RULE_DRAFT_REPLACEMENT);
        if(input && (input==browser_input || input==draft_input)) {
            const bool browser=input==browser_input;
            const auto& keyboard=browser?state->rule_browser_keyboard:state->rule_draft_keyboard;
            const bool current=browser?rule_browser_current(*state):rule_editor_current(*state);
            if(!current || keyboard.ime_composing ||
               state->rule_browser_busy || state->rule_editor_busy ||
               GetFocus()!=input || !IsWindowVisible(input) || !IsWindowEnabled(input))
                return TRUE;
            const int action_id=browser?IDC_RULE_BROWSER_SEARCH:IDC_RULE_DRAFT_PREVIEW;
            const HWND action_button=GetDlgItem(dialog,action_id);
            const auto action=native_query_key_action(static_cast<UINT>(wp),
                (GetKeyState(VK_CONTROL)&0x8000)!=0,
                (GetKeyState(VK_SHIFT)&0x8000)!=0,
                (GetKeyState(VK_MENU)&0x8000)!=0,true,false,false,
                action_button && IsWindowVisible(action_button) && IsWindowEnabled(action_button));
            if(action==NativeQueryKeyAction::Search)
                SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(action_id,BN_CLICKED),
                    reinterpret_cast<LPARAM>(action_button));
            else if(action==NativeQueryKeyAction::Close) {
                const HWND back=GetDlgItem(dialog,IDC_BATCH_AUDIT);
                if(back && IsWindowVisible(back) && IsWindowEnabled(back))
                    SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(IDC_BATCH_AUDIT,BN_CLICKED),
                        reinterpret_cast<LPARAM>(back));
            }
            return TRUE;
        }
        // The EDIT never executes a provider action itself. Recheck the
        // currently focused native HWND, tab, request and button after the
        // synchronous notification; no implicit network on tab switches.
        const HWND query=GetDlgItem(dialog,IDC_METADATA_MB_QUERY);
        if(reinterpret_cast<HWND>(lp)!=query || !IsWindow(query))
            return TRUE;
        const HWND button=GetDlgItem(dialog,IDC_METADATA_MB_SEARCH);
        const bool pending=state->musicbrainz_request ||
            state->discogs_request || state->beatport_public_request;
        const auto action=native_query_key_action(
            static_cast<UINT>(wp),
            (GetKeyState(VK_CONTROL)&0x8000)!=0,
            (GetKeyState(VK_SHIFT)&0x8000)!=0,
            (GetKeyState(VK_MENU)&0x8000)!=0,
            TabCtrl_GetCurSel(state->tabs)==0 &&
                IsWindowVisible(query)!=FALSE,
            pending,state->online_user_cancel_requested,
            button && IsWindowEnabled(button)!=FALSE);
        if(action==NativeQueryKeyAction::Search ||
           action==NativeQueryKeyAction::Cancel)
            SendMessageW(dialog,WM_COMMAND,
                MAKEWPARAM(IDC_METADATA_MB_SEARCH,BN_CLICKED),
                reinterpret_cast<LPARAM>(button));
        else if(action==NativeQueryKeyAction::Close)
            SendMessageW(dialog,WM_CLOSE,0,0);
        return TRUE;
    }
    if(message==kNativeReviewSplitMessage) {
        // HWND-only view geometry. No metadata/rule/provider state changes.
        const auto action=static_cast<NativeReviewSplitAction>(wp);
        if(state->show_metadata && !state->split_dragging &&
           native_review_split_valid_action(action)) {
            const int next=native_review_split_next_offset(
                state->review_split_offset_96,action);
            const bool changed=apply_review_split_offset(*state,next);
            if(changed || action==NativeReviewSplitAction::Reset)
                SetDlgItemTextW(dialog,IDC_BATCH_HINT,
                    L"Source/detail divider adjusted (read-only). "
                    L"Ctrl+Shift+Left/Right resizes; Ctrl+Shift+Home resets. "
                    L"Pane geometry is saved with this foobar profile.");
        }
        return TRUE;
    }
    if (message == WM_NOTIFY) {
        const auto* header = reinterpret_cast<const NMHDR*>(lp);
        // Owned Help/Refresh pumps native notifications as well as commands.
        // Veto a real tab activation before it can retire the review or
        // invalidate the online context. Recover a late selection change
        // without publishing a new page or replacing the current hint.
        if(header && state->receipt_modal_active &&
           header->idFrom==IDC_BATCH_TABS && header->hwndFrom==state->tabs &&
           (header->code==TCN_SELCHANGING || header->code==TCN_SELCHANGE)) {
            if(header->code==TCN_SELCHANGE && state->receipt_modal_tab>=0)
                TabCtrl_SetCurSel(state->tabs,state->receipt_modal_tab);
            SetWindowLongPtrW(dialog,DWLP_MSGRESULT,header->code==TCN_SELCHANGING?TRUE:FALSE);
            return TRUE;
        }
        if(header && header->idFrom==IDC_RULE_BROWSER_LIST &&
           header->hwndFrom==GetDlgItem(dialog,IDC_RULE_BROWSER_LIST)) {
            if(state->rule_browser && !state->rule_browser_busy && !state->checking_snapshot &&
               header->code==LVN_ITEMCHANGED) {
                const auto* change=reinterpret_cast<const NMLISTVIEW*>(lp);
                if((change->uChanged&LVIF_STATE) &&
                   ((change->uOldState^change->uNewState)&LVIS_SELECTED)) {
                    try { select_rule_browser_detail(*state); }
                    catch(...) {
                        if(!state->retired) {
                            hide_plan_review(*state);
                            SetDlgItemTextW(dialog,IDC_BATCH_HINT,L"Rule selection blocked; reopen the captured rules.");
                        }
                    }
                }
            }
            // A dialog procedure handles WM_NOTIFY via DWLP_MSGRESULT.
            // Zero explicitly permits stored-item changes (LVN_ITEMCHANGING);
            // never leave a previous notification's veto/result in this slot.
            SetWindowLongPtrW(dialog,DWLP_MSGRESULT,0);
            return TRUE;
        }
        // Keep owner-data display/tooltip callbacks live, but do not allow
        // nested native activations to borrow an incomplete source check.
        if(header && state->checking_snapshot) {
            if(header->idFrom==IDC_BATCH_TABS && header->hwndFrom==state->tabs &&
               (header->code==TCN_SELCHANGING || header->code==TCN_SELCHANGE)) {
                if(header->code==TCN_SELCHANGE && state->validation_tab>=0)
                    TabCtrl_SetCurSel(state->tabs,state->validation_tab);
                SetDlgItemTextW(dialog,IDC_BATCH_HINT,kSourceValidationPending);
                // Any nested message from updating the hint may reset the
                // dialog result. Publish the veto immediately before return.
                if(header->code==TCN_SELCHANGING)
                    SetWindowLongPtrW(dialog,DWLP_MSGRESULT,TRUE);
                return TRUE;
            }
            const bool source_grid=header->hwndFrom==state->metadata_track_list ||
                header->hwndFrom==state->metadata_list ||
                header->hwndFrom==state->history_list ||
                header->hwndFrom==state->list ||
                header->hwndFrom==state->musicbrainz_details;
            if(source_grid && (header->code==NM_DBLCLK ||
               header->code==LVN_COLUMNCLICK ||
               (header->code==LVN_KEYDOWN &&
                reinterpret_cast<const NMLVKEYDOWN*>(lp)->wVKey==VK_RETURN))) {
                SetDlgItemTextW(dialog,IDC_BATCH_HINT,kSourceValidationPending);
                return TRUE;
            }
        }
        if (header && header->idFrom == IDC_BATCH_TABS &&
            header->code == TCN_SELCHANGE) {
            if(header->hwndFrom!=state->tabs || !IsWindow(state->tabs)) return TRUE;
            const int selected_tab = TabCtrl_GetCurSel(state->tabs);
            if(selected_tab<0 || selected_tab>4) {
                // No valid selection: restore the currently projected page,
                // without retiring evidence or cancelling provider work.
                const int shown=state->precision_page_visible?4:
                    (state->history_list && (GetWindowLongPtrW(state->history_list,GWL_STYLE)&WS_VISIBLE))?3:
                    !state->show_metadata?2:state->show_candidate?0:1;
                TabCtrl_SetCurSel(state->tabs,shown);
                return TRUE;
            }
            const auto context=state->online_context_version.current();
            dismiss_workspace_tooltips(*state);
            if(state->retired || g_workspace_owner!=dispatch_lease || g_workspace!=dialog ||
               TabCtrl_GetCurSel(state->tabs)!=selected_tab ||
               !state->online_context_version.matches(context)) return TRUE;
            invalidate_online_request(*state);
            if(state->retired || g_workspace_owner!=dispatch_lease || g_workspace!=dialog ||
               TabCtrl_GetCurSel(state->tabs)!=selected_tab) return TRUE;
            if(selected_tab==4) {
                revalidate_workspace(*state,true);
                if(state->retired) return TRUE;
                if(g_workspace_owner!=dispatch_lease || g_workspace!=dialog ||
                   TabCtrl_GetCurSel(state->tabs)!=selected_tab) return TRUE;
                if(show_precision_page(*state)) return TRUE;
                TabCtrl_SetCurSel(state->tabs,0);
                show_preview_page(dialog,*state,true,true);
                SetDlgItemTextW(dialog,IDC_BATCH_HINT,
                    state->stale ? kNativeStaleWorkspaceHint :
                    L"Precision CUE: mark 1-8 physical MP3s in Find, then click Preview CUE. No files are created.");
                return TRUE;
            }
            if(selected_tab==3) show_history_page(dialog,*state);
            else show_preview_page(dialog, *state,
                selected_tab != 2, selected_tab == 0);
            return TRUE;
        }
        if(header && header->idFrom==IDC_METADATA_LIST && header->code==LVN_KEYDOWN &&
           state->tabs && TabCtrl_GetCurSel(state->tabs)==1) {
            const auto* key=reinterpret_cast<const NMLVKEYDOWN*>(lp);
            if(key && header->hwndFrom==state->metadata_list && !state->show_candidate && key->wVKey=='A' &&
               (GetKeyState(VK_CONTROL)&0x8000)!=0 && (GetKeyState(VK_MENU)&0x8000)==0 &&
               (GetKeyState(VK_SHIFT)&0x8000)==0) {
                SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(state->existing_tags_view
                    ?kNativeOriginalTagSelectCommand:kNativeReviewSelectVisibleCommand,0),0);
                return TRUE;
            }
            if(key && header->hwndFrom==state->metadata_list && native_evidence_copy_hotkey(key->wVKey,
                (GetKeyState(VK_CONTROL)&0x8000)!=0,(GetKeyState(VK_MENU)&0x8000)!=0,
                (GetKeyState(VK_SHIFT)&0x8000)!=0)) {
                SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(state->existing_tags_view
                    ?kNativeOriginalTagCopyCommand:kNativeReviewReceiptCommand,0),0);
                return TRUE;
            }
        }
        if(header && header->idFrom==IDC_BATCH_HISTORY_LIST &&
           header->code==LVN_KEYDOWN) {
            const auto* key=reinterpret_cast<const NMLVKEYDOWN*>(lp);
            if(key && preview_history_copy_hotkey(
                  key->wVKey,(GetKeyState(VK_CONTROL)&0x8000)!=0,
                  (GetKeyState(VK_MENU)&0x8000)!=0,
                  (GetKeyState(VK_SHIFT)&0x8000)!=0,
                  TabCtrl_GetCurSel(state->tabs)==3)) {
                SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(41540u,0),0);
                return TRUE;
            }
        }
        if(header && header->idFrom==IDC_BATCH_HISTORY_LIST &&
           (header->code==NM_DBLCLK || header->code==LVN_KEYDOWN)) {
            int clicked_row=-1;
            unsigned key_code=0;
            if(header->code==NM_DBLCLK) {
                const auto* click=reinterpret_cast<const NMITEMACTIVATE*>(lp);
                if(click) clicked_row=click->iItem;
            } else {
                const auto* key=reinterpret_cast<const NMLVKEYDOWN*>(lp);
                if(key) key_code=key->wVKey;
            }
            const int row=native_history_activation_row(
                state->history_list,state->history_visible_sequences,
                header->code,clicked_row,key_code);
            if(row<0) return TRUE;
            // Source/rules/route exceptions must not escape unmanaged
            // WM_NOTIFY. An aborted navigation cannot replay an action.
            try {
                navigate_preview_history(dialog,*state,row);
            } catch (...) {
                mark_stale_workspace(*state);
                SetDlgItemTextW(dialog,IDC_BATCH_HINT,
                    L"History navigation aborted: stale source or route. "
                    L"Refresh; nothing was replayed.");
            }
            return TRUE;
        }
        if (header && header->idFrom == IDC_METADATA_TRACK_LIST &&
            (header->code == NM_DBLCLK || header->code == LVN_KEYDOWN)) {
            if(header->hwndFrom!=state->metadata_track_list ||
               state->stale || state->refreshing || state->updating_track_selection ||
               !IsWindowVisible(state->metadata_track_list)) return TRUE;
            // Owner-data ListView reliably emits NM_DBLCLK for mouse and
            // LVN_KEYDOWN for Return; LVN_ITEMACTIVATE varies by host style.
            // Do not also process ITEMACTIVATE: one gesture must issue only
            // one MusicBrainz request.
            int row=-1;
            if(header->code==NM_DBLCLK) {
                const auto* clicked=reinterpret_cast<const NMITEMACTIVATE*>(lp);
                if(clicked) row=clicked->iItem;
            } else {
                const auto* key=reinterpret_cast<const NMLVKEYDOWN*>(lp);
                if(!key || key->wVKey!=VK_RETURN) return FALSE;
                row=ListView_GetNextItem(state->metadata_track_list,-1,LVNI_FOCUSED);
                if(row<0) row=ListView_GetNextItem(
                    state->metadata_track_list,-1,LVNI_SELECTED);
            }
            if (row<0 || static_cast<std::size_t>(row)>=state->track_view_order.size())
                return TRUE;
            // The original tab is the user's gesture context. Capture it
            // before switching the visible page to Find & compare.
            const int originating_tab=TabCtrl_GetCurSel(state->tabs);
            const auto next_source=state->track_view_order[
                static_cast<std::size_t>(row)];
            const auto exact_row=native_verified_physical_source_row(
                state->metadata_track_list,state->track_view_order,
                next_source,state->entries.size());
            if(!exact_row || *exact_row!=row) {
                SetDlgItemTextW(dialog,IDC_BATCH_HINT,
                    L"Physical source mapping changed; refresh before "
                    L"opening a track. No online request was made.");
                return TRUE;
            }
            // Reopening the exact same source with explicit Includes is
            // navigation only, not a fresh provider request. Invalidation
            // would retire its approved-in-preview route without consent.
            if(next_source==state->selected_track_index &&
               !state->online_included_fields.empty()) {
                if(originating_tab!=0) {
                    TabCtrl_SetCurSel(state->tabs,0);
                    show_preview_page(dialog,*state,true,true,true);
                }
                SetDlgItemTextW(dialog,IDC_BATCH_HINT,
                    L"Current online field choices and raw preview preserved. "
                    L"Reset online preview before starting a new lookup.");
                return TRUE;
            }
            const bool switching_included=next_source!=state->selected_track_index &&
                !state->online_included_fields.empty();
            const auto target_handle=state->entries[next_source].handle;
            const auto target_fingerprint=state->entries[next_source].input_fingerprint;
            if(!confirm_online_preview_navigation(dialog,*state,next_source))
                return TRUE;
            // Confirmation may pump messages and rebuild the native grid.
            // Resolve the exact target again; the old click row is not a
            // durable source identity.
            const auto current_row=native_verified_physical_source_row(
                state->metadata_track_list,state->track_view_order,
                next_source,state->entries.size());
            if(!current_row || state->stale || state->refreshing ||
               state->entries[next_source].handle!=target_handle ||
               state->entries[next_source].input_fingerprint!=target_fingerprint) {
                SetDlgItemTextW(dialog,IDC_BATCH_HINT,
                    L"Track activation target changed; select it again. No lookup started.");
                return TRUE;
            }
            // The post-change selection fence had restored the old source's
            // marks. After explicit consent, replace them with the verified
            // target before publishing a new detail/Precision CUE scope.
            if(switching_included) {
                state->updating_track_selection=true;
                const auto focused=native_focus_verified_physical_source(
                    state->metadata_track_list,state->track_view_order,
                    next_source,state->entries.size());
                state->updating_track_selection=false;
                if(!focused) {
                    mark_stale_workspace(*state);
                    return TRUE;
                }
            } else {
                invalidate_online_request(*state);
            }
            state->selected_track_index=next_source;
            TabCtrl_SetCurSel(state->tabs,0);
            show_preview_page(dialog,*state,true,true);
            if(originating_tab != 0) {
                // A review/file-planning gesture navigates, but NEVER
                // authorizes an implicit provider call or overwrites manual
                // search text. A later explicit Search click is required.
                SetFocus(GetDlgItem(dialog,IDC_METADATA_MB_QUERY));
                SetDlgItemTextW(dialog,IDC_BATCH_HINT,
                    native_workspace_display_hint(state->stale,
                        L"Selected track opened in Find & compare. Review the "
                        L"search text and click Search or Load Beatport URL "
                        L"explicitly; no network request was made."));
                return TRUE;
            }
            prefill_musicbrainz_query(*state,true);
            if(state->beatport_offline_selected) {
                // A Find-tab activation explicitly asks for discovery. Use
                // the existing guarded Crates browser hand-off, which copies
                // ARTIST + full TITLE for the user's own browser search. Never
                // call a gated Beatport catalog API or read arbitrary clipboard
                // content. Other tabs only navigate here without side effects.
                if(native_track_activation_starts_crates_handoff(
                       originating_tab,state->beatport_offline_selected)) {
                    SendMessageW(dialog,WM_COMMAND,
                        MAKEWPARAM(IDC_METADATA_DISCOGS_NEXT_PAGE,BN_CLICKED),
                        reinterpret_cast<LPARAM>(GetDlgItem(
                            dialog,IDC_METADATA_DISCOGS_NEXT_PAGE)));
                }
                return TRUE;
            }
            // Only a Find-tab track gesture may authorize a single provider
            // request. The shared policy is also exercised by native HWND tests.
            if(native_track_activation_starts_online_search(
                    originating_tab,state->beatport_offline_selected)) {
                SendMessageW(dialog,WM_COMMAND,
                    MAKEWPARAM(IDC_METADATA_MB_SEARCH,BN_CLICKED),
                    reinterpret_cast<LPARAM>(GetDlgItem(dialog,IDC_METADATA_MB_SEARCH)));
            }
            return TRUE;
        }
        if (header && header->idFrom == IDC_METADATA_TRACK_LIST &&
            header->code == LVN_GETDISPINFOW) {
            auto* info = reinterpret_cast<NMLVDISPINFOW*>(lp);
            if ((info->item.mask & LVIF_TEXT) != 0 && info->item.iItem >= 0) {
                state->cell_buffer = track_master_cell(*state,
                    static_cast<std::size_t>(info->item.iItem), info->item.iSubItem);
                info->item.pszText = state->cell_buffer.data();
            }
            return TRUE;
        }
        if (header && header->idFrom == IDC_METADATA_TRACK_LIST &&
            header->code == LVN_ODFINDITEMW) {
            const auto* find = reinterpret_cast<const NMLVFINDITEMW*>(lp);
            int row = -1;
            if ((find->lvfi.flags & (LVFI_STRING | LVFI_PARTIAL)) != 0 &&
                find->lvfi.psz != nullptr) {
                row = find_native_track_prefix(
                    state->track_view_order, state->cached_track_names,
                    find->lvfi.psz, find->iStart,
                    (find->lvfi.flags & LVFI_WRAP) != 0);
            }
            SetWindowLongPtrW(dialog, DWLP_MSGRESULT, row);
            return TRUE;
        }
        if (header && header->idFrom == IDC_METADATA_TRACK_LIST &&
            header->code == LVN_COLUMNCLICK) {
            const auto* click = reinterpret_cast<const NMLISTVIEW*>(lp);
            if (click->iSubItem >= 0 && click->iSubItem < 4) {
                if (click->iSubItem == state->track_grid.sort_column)
                    state->track_grid.sort_descending = !state->track_grid.sort_descending;
                else {
                    state->track_grid.sort_column = click->iSubItem;
                    state->track_grid.sort_descending = false;
                }
                update_master_table(*state);
                update_metadata_table(*state);
                show_review_grid_sort_arrow(state->metadata_track_list, state->track_grid);
            }
            return TRUE;
        }
        if (header && header->idFrom == IDC_METADATA_TRACK_LIST &&
            header->code == LVN_ITEMCHANGING) {
            const auto* changing=reinterpret_cast<const NMLISTVIEW*>(lp);
            if(changing && native_online_source_selection_veto(
                *changing,state->track_view_order,state->selected_track_index,
                !state->online_included_fields.empty() || state->checking_snapshot,
                state->updating_track_selection)) {
                SetDlgItemTextW(dialog,IDC_BATCH_HINT,
                    state->checking_snapshot ? kSourceValidationPending :
                    L"Included online fields belong to this source. "
                    L"Double-click/Enter to switch with confirmation, or "
                    L"Reset online preview. Nothing was discarded.");
                SetWindowLongPtrW(dialog,DWLP_MSGRESULT,TRUE);
                return TRUE; // veto BEFORE owner-data selection changes
            }
        }
        if (header && header->idFrom == IDC_METADATA_TRACK_LIST &&
            header->hwndFrom==state->metadata_track_list &&
            header->code==LVN_ODSTATECHANGED) {
            const auto* changed=reinterpret_cast<const NMLVODSTATECHANGE*>(lp);
            if(!state->updating_track_selection &&
               ((changed->uOldState^changed->uNewState)&LVIS_SELECTED)!=0) {
                if(restore_protected_master_marks(*state,changed->iFrom,changed->iTo,
                       changed->uOldState,changed->uNewState))
                    return TRUE;
                // A range mark is a batch scope change, not an instruction
                // to choose an arbitrary new current detail/provider source.
                refresh_master_mark_caption(*state);
            }
            return TRUE;
        }
        if (header && header->idFrom == IDC_METADATA_TRACK_LIST &&
            header->code == LVN_ITEMCHANGED) {
            if(header->hwndFrom!=state->metadata_track_list ||
               state->updating_track_selection) return TRUE;
            const auto* changed = reinterpret_cast<const NMLISTVIEW*>(lp);
            if((changed->uChanged&LVIF_STATE)!=0 &&
               ((changed->uOldState^changed->uNewState)&LVIS_SELECTED)!=0) {
                const int first=changed->iItem==-1?0:changed->iItem;
                const int last=changed->iItem==-1
                    ?ListView_GetItemCount(state->metadata_track_list)-1:changed->iItem;
                if(restore_protected_master_marks(*state,first,last,
                       changed->uOldState,changed->uNewState))
                    return TRUE;
                if(changed->iItem==-1) {
                    refresh_master_mark_caption(*state);
                    return TRUE;
                }
            }
            if(state->checking_snapshot) {
                refresh_master_mark_caption(*state);
                return TRUE;
            }
            const auto track = native_selected_track_change(
                    *changed, state->track_view_order, state->updating_track_selection);
            if (track) {
                const bool selected_source_changed =
                    *track != state->selected_track_index;
                if (selected_source_changed) {
                    // The old selected edition may have changed a raw
                    // destination and collision/CUE plan. Capture that fact
                    // before invalidate_online_request clears its evidence.
                    const bool had_projection=
                        state->online_field_snapshot.has_value() &&
                        !state->online_included_fields.empty();
                    try {
                        native_refresh_online_candidate_selection(
                            state->selected_track_index,*track,had_projection,
                            [&](std::size_t next_source) {
                                invalidate_online_request(*state);
                                state->online_included_fields.clear();
                                state->online_date_targets.clear();
                                state->online_field_preview.reset();
                                state->online_physical_edition.reset();
                                state->online_field_snapshot.reset();
                                state->online_edition_source=
                                    (std::numeric_limits<std::size_t>::max)();
                                // An old provider hit must not reappear if
                                // the user later returns to its source row.
                                state->candidate_source_index=
                                    (std::numeric_limits<std::size_t>::max)();
                                state->candidate_rows.clear();
                                state->candidate_view_order.clear();
                                state->musicbrainz_detail_groups.clear();
                                state->musicbrainz_results.clear();
                                state->discogs_results.clear();
                                state->discogs_direct_edition.reset();
                                state->musicbrainz_live_view=false;
                                state->musicbrainz_release_loaded=false;
                                state->discogs_live_view=false;
                                state->cue_inspection_mode=false;
                                state->cue_candidate_comparison_mode=false;
                                state->cue_return.reset();
                                state->search_plan_identity.clear();
                                state->musicbrainz_has_published_attempt=false;
                                state->search_attempt_notice.clear();
                                state->selected_track_index=next_source;
                            },
                            [&] { update_table(*state); });
                    } catch (...) {
                        mark_stale_workspace(*state);
                        SetDlgItemTextW(dialog,IDC_BATCH_HINT,
                            L"Candidate switch aborted: stale File/CUE route. "
                            L"Refresh snapshot; no result was applied.");
                        return TRUE;
                    }
                }
                state->selected_track_index = *track;
                // Ordinary selection must not override manually typed terms.
                // Only a deliberate track activation (double-click/Enter)
                // is allowed to force a new query and issue a request.
                prefill_musicbrainz_query(*state);
                update_metadata_table(*state);
                if (selected_source_changed) {
                    // The newly visible source needs its own tag/file guard.
                    // Do not re-read every background row; any subsequent
                    // search, edit or file-plan action still checks the batch.
                    revalidate_workspace(*state);
                    if(state->retired) return TRUE;
                }
            } else if (native_master_track_deselected(
                           *changed,state->updating_track_selection)) {
                // The marked set shrank but the focused source did not change.
                // Do not rerender/sort the detail grid or probe every track.
                update_local_review_hint(*state);
            }
            // A selected-track repaint already checked the gate. Mark-only
            // changes must also refresh it, without a second full audit or
            // repeated audits during programmatic owner-data selection restore.
            if(!track && !state->updating_track_selection)
                refresh_master_mark_caption(*state,false);
            return TRUE;
        }
        if (header && header->idFrom == IDC_METADATA_TRACK_LIST &&
            header->code == LVN_GETINFOTIPW) {
            auto* tip = reinterpret_cast<NMLVGETINFOTIPW*>(lp);
            if (tip->iItem >= 0 && tip->pszText && tip->cchTextMax > 0) {
                const auto row = static_cast<std::size_t>(tip->iItem);
                if (row < state->track_view_order.size()) {
                    const auto index = state->track_view_order[row];
                    if (index < state->source_labels.size()) {
                        std::wstring text = from_utf8(
                            display_file_path(state->source_labels[index]));
                        if(index<state->track_summaries.size()) {
                            const auto& progress=state->track_summaries[index];
                            text+=L"\nStaged edits: "+
                                  std::to_wstring(progress.staged_changes)+
                                  L" | Pending proposals: "+
                                  std::to_wstring(progress.pending_proposals)+
                                  L" | Pending REVIEW: "+
                                  std::to_wstring(progress.review_required);
                        }
                        lstrcpynW(tip->pszText, text.c_str(), tip->cchTextMax);
                    }
                }
            }
            return TRUE;
        }
        if(header && header->idFrom==IDC_METADATA_LIST &&
           !state->show_candidate && !state->existing_tags_view &&
           (header->code==NM_DBLCLK ||
            (header->code==LVN_KEYDOWN &&
             reinterpret_cast<const NMLVKEYDOWN*>(lp)->wVKey==VK_RETURN))) {
            const int row=header->code==NM_DBLCLK
                ? reinterpret_cast<const NMITEMACTIVATE*>(lp)->iItem
                : ListView_GetNextItem(state->metadata_list,-1,LVNI_FOCUSED);
            if(row>=0 && static_cast<std::size_t>(row)<state->metadata_view_group.size()) {
                const int group=state->metadata_view_group[static_cast<std::size_t>(row)];
                if(group>=0 && group<3) {
                    state->review_group_expanded[group]=!state->review_group_expanded[group];
                    update_metadata_table(*state);
                    return TRUE;
                }
            }
        }
        // The read-only CUE inventory connects one observed FILE dependency
        // directly to the selected physical File locations source. Interpret
        // only our bounded ID, never a CUE filename or tooltip/path text.
        if(header && header->idFrom==IDC_METADATA_LIST &&
           (header->code==NM_DBLCLK ||
            (header->code==LVN_KEYDOWN &&
             reinterpret_cast<const NMLVKEYDOWN*>(lp)->wVKey==VK_RETURN)) &&
           state->cue_inspection_mode && state->show_candidate &&
           !state->stale && !state->refreshing &&
           !state->musicbrainz_request && !state->discogs_request &&
           !state->beatport_public_request &&
           state->candidate_source_index==state->selected_track_index &&
           state->selected_track_index<state->entries.size()) {
            const int clicked=header->code==NM_DBLCLK
                ? reinterpret_cast<const NMITEMACTIVATE*>(lp)->iItem : -1;
            const int focused=ListView_GetNextItem(
                state->metadata_list,-1,LVNI_FOCUSED);
            const int clicked_selected=clicked>=0 &&
                (ListView_GetItemState(state->metadata_list,clicked,
                                      LVIS_SELECTED)&LVIS_SELECTED)!=0;
            const int focused_selected=focused>=0 &&
                (ListView_GetItemState(state->metadata_list,focused,
                                      LVIS_SELECTED)&LVIS_SELECTED)!=0;
            const int activated=native_selected_release_activation_row(
                header->code,clicked,focused,clicked_selected!=0,
                focused_selected!=0,
                header->code==LVN_KEYDOWN?VK_RETURN:0);
            const auto candidate=native_verified_online_activation_source(
                state->metadata_list,state->candidate_view_order,
                state->candidate_rows.size(),activated);
            if(!candidate) {
                SetDlgItemTextW(dialog,IDC_BATCH_HINT,
                    L"CUE candidate selection changed; select one current "
                    L"source and retry. No navigation or writes occurred.");
                return TRUE;
            }
            const auto& row=state->candidate_rows[*candidate];
            if(row.reason!="cue_raw_routing_impact_not_final_approval" &&
               row.reason!="cue_carrier_action_not_final_approval")
                return TRUE;
            const auto target=djmeta::resolve_cue_file_navigation(
                row.candidate.source_id,state->selected_track_index,
                state->entries.size());
            if(!target) {
                SetDlgItemTextW(dialog,IDC_BATCH_HINT,
                    L"This CUE FILE reference has no qualified selected physical audio. "
                    L"Inspect the missing source before planning relocation; no writes.");
                return TRUE;
            }
            if(!confirm_online_preview_navigation(
                   dialog,*state,target->source_index)) return TRUE;
            const auto& cue=state->entries.at(state->selected_track_index);
            verify_snapshot(cue);
            verify_rules_snapshot(state->captured_rules);
            const auto& physical=state->entries.at(target->source_index);
            if(!target->carrier &&
               (!physical.input.physical_source_qualified ||
                physical.handle->get_subsong_index()!=0 ||
                is_external_cue_locator(physical.input.source_path)))
                throw std::runtime_error(
                    "CUE reference no longer maps to qualified physical audio. Refresh.");
            verify_snapshot(physical);
            revalidate_workspace(*state,true);
            if(state->retired) return TRUE;
            if(state->stale)
                throw std::runtime_error(
                    "CUE linked source changed; refresh the read-only workspace.");
            // Re-evaluate the full batch AFTER re-probing, preserving all
            // mixed Move/Copy/Skip intents and whole-batch raw collisions.
            state->cue_return=PreviewState::CueReturnIdentity{
                state->selected_track_index,cue.observed_physical_key,
                cue.observed_source_guard};
            state->location_queue=djmeta::BatchLocationQueue::All;
            SendDlgItemMessageW(dialog,IDC_BATCH_LOCATION_FILTER,CB_SETCURSEL,0,0);
            update_table(*state);
            TabCtrl_SetCurSel(state->tabs,2);
            show_preview_page(dialog,*state,false,false);
            // CUE FILE navigation validates the entire physical queue and
            // restores prior selection/focus if the native transition fails.
            const auto cue_focused_row=native_focus_verified_physical_source(
                state->list,state->view_order,target->source_index,
                state->entries.size());
            if(!cue_focused_row)
                throw std::runtime_error(
                    "CUE linked source is stale or cannot be focused in File locations.");
            SetFocus(state->list);
            const std::wstring hint=target->carrier
                ? L"CUE carrier opened in File locations. Stage an explicit "
                  L"sidecar action; no final FileOps/CUE approval."
                : L"CUE FILE #"+std::to_wstring(target->file_index+1)+
                  L" linked physical source #"+
                  std::to_wstring(target->source_index+1)+
                  L" opened. RAW routes only; no final FileOps/CUE approval.";
            SetDlgItemTextW(dialog,IDC_BATCH_HINT,hint.c_str());
            return TRUE;
        }
        // Exact-edition album source drill-down: authoritative captured
        // physical source identity, never a sorted candidate ListView row,
        // user tag, external provider label or bulk approval.
        if(header && header->idFrom==IDC_METADATA_LIST &&
           (header->code==NM_DBLCLK ||
            (header->code==LVN_KEYDOWN &&
             reinterpret_cast<const NMLVKEYDOWN*>(lp)->wVKey==VK_RETURN)) &&
           state->show_candidate && state->musicbrainz_live_view &&
           state->musicbrainz_release_loaded &&
           (state->discogs_live_view ||
            state->musicbrainz_kind==
                djmeta::online::musicbrainz::SearchKind::Release) &&
           !state->stale && !state->refreshing &&
           !state->musicbrainz_request && !state->discogs_request &&
           !state->beatport_public_request &&
           state->candidate_source_index==state->selected_track_index) {
            const int clicked=header->code==NM_DBLCLK
                ? reinterpret_cast<const NMITEMACTIVATE*>(lp)->iItem:-1;
            const int focused=ListView_GetNextItem(
                state->metadata_list,-1,LVNI_FOCUSED);
            const bool click_selected=clicked>=0 &&
                (ListView_GetItemState(state->metadata_list,clicked,
                    LVIS_SELECTED)&LVIS_SELECTED)!=0;
            const bool focus_selected=focused>=0 &&
                (ListView_GetItemState(state->metadata_list,focused,
                    LVIS_SELECTED)&LVIS_SELECTED)!=0;
            const int activated=native_selected_release_activation_row(
                header->code,clicked,focused,click_selected,
                focus_selected,header->code==LVN_KEYDOWN?VK_RETURN:0);
            if(activated>=0 &&
               static_cast<std::size_t>(activated)<state->candidate_view_order.size()) {
                const auto row_id=native_verified_online_activation_source(
                    state->metadata_list,state->candidate_view_order,
                    state->candidate_rows.size(),activated);
                if(row_id) {
                    const auto& row=state->candidate_rows[*row_id];
                    const auto target=native_verified_album_source_target(
                        row.field,row.reason,true,true,state->entries.size());
                    if(target) {
                        try {
                        if(!confirm_online_preview_navigation(
                               dialog,*state,*target)) return TRUE;
                        // All selected sources, including hidden rows,
                        // still require independent host/rules freshness.
                        revalidate_workspace(*state,true);
                        if(state->retired) return TRUE;
                        if(state->stale) return TRUE;
                        for(const auto& source:state->entries)
                            verify_online_source_snapshot(*state,source);
                        verify_rules_snapshot(state->captured_rules);
                        const auto& physical=state->entries.at(*target);
                        if(!physical.input.physical_source_qualified ||
                           physical.handle->get_subsong_index()!=0 ||
                           is_external_cue_locator(physical.input.source_path))
                            throw std::runtime_error(
                                "Album row no longer targets qualified physical audio.");
                        invalidate_online_request(*state);
                        state->selected_track_index=*target;
                        clear_track_name_query(*state);
                        state->track_discovery=djmeta::TrackDiscovery::All;
                        state->focused_track_index=
                            (std::numeric_limits<std::size_t>::max)();
                        SendDlgItemMessageW(dialog,IDC_METADATA_TRACK_FILTER,
                            CB_SETCURSEL,0,0);
                        update_master_table(*state);
                        TabCtrl_SetCurSel(state->tabs,1);
                        show_preview_page(dialog,*state,true,false);
                        const auto position=native_verified_physical_source_row(
                            state->metadata_track_list,state->track_view_order,
                            *target,state->entries.size());
                        if(!position)
                            throw std::runtime_error(
                                "Exact album physical source mapping is stale.");
                        // Reuse the existing read-only History navigation
                        // transaction: reject duplicate/stale row identities,
                        // verify native selection and restore it on failure.
                        state->updating_track_selection=true;
                        const auto album_focused_row=native_focus_history_source(
                            state->metadata_track_list,state->track_view_order,*target);
                        state->updating_track_selection=false;
                        if(!album_focused_row || *album_focused_row!=*position)
                            throw std::runtime_error(
                                "Exact album source could not be focused.");
                        SetFocus(state->metadata_track_list);
                        const std::wstring hint=L"Physical album source #"+
                            std::to_wstring(*target+1)+
                            L" opened in Review. Read-only; no bulk field "
                            L"approval or network request.";
                        SetDlgItemTextW(dialog,IDC_BATCH_HINT,hint.c_str());
                        return TRUE;
                        } catch (...) {
                            // Host source, rules, allocation or UI mapping
                            // failure cannot unwind through Win32 WndProc or
                            // leave a partially retargeted usable workspace.
                            state->updating_track_selection=false;
                            mark_stale_workspace(*state);
                            SetDlgItemTextW(dialog,IDC_BATCH_HINT,
                                L"Exact album source changed or could not be "
                                L"revalidated. Refresh the read-only workspace; "
                                L"no choices or media were written.");
                            return TRUE;
                        }
                    }
                }
            }
        }
        const bool release_activation=header &&
            header->idFrom==IDC_METADATA_LIST &&
            (header->code==NM_DBLCLK ||
             (header->code==LVN_KEYDOWN &&
              reinterpret_cast<const NMLVKEYDOWN*>(lp)->wVKey==VK_RETURN));
        // The native Load release command consumes the FIRST selected row,
        // but a mouse/Return gesture can target ANOTHER selected row. Bind
        // the command to that exact activated identity, never a preceding
        // multi-selection or the item behind a blank-space double-click.
        const int release_focused_row=release_activation
            ? ListView_GetNextItem(state->metadata_list,-1,LVNI_FOCUSED) : -1;
        const int release_clicked_row=release_activation &&
            header->code==NM_DBLCLK
            ? reinterpret_cast<const NMITEMACTIVATE*>(lp)->iItem : -1;
        const bool clicked_selected=release_clicked_row>=0 &&
            (ListView_GetItemState(state->metadata_list,release_clicked_row,
                                  LVIS_SELECTED)&LVIS_SELECTED)!=0;
        const bool focused_selected=release_focused_row>=0 &&
            (ListView_GetItemState(state->metadata_list,release_focused_row,
                                  LVIS_SELECTED)&LVIS_SELECTED)!=0;
        const int activated_release_row=release_activation
            ? native_selected_release_activation_row(header->code,
                release_clicked_row,release_focused_row,
                clicked_selected,focused_selected,
                header->code==LVN_KEYDOWN?VK_RETURN:0) : -1;
        const bool activation_current=activated_release_row>=0 &&
            static_cast<std::size_t>(activated_release_row)<
                state->candidate_view_order.size() &&
            !state->stale && state->show_candidate &&
            // Pasted comparison groups are not provider release hits. A
            // double-click may inspect them but must not collapse a user's
            // multi-selection into a fake Load release action.
            !pasted_comparison_group_view(*state) &&
            state->candidate_source_index==state->selected_track_index &&
            !state->discogs_request && !state->musicbrainz_request &&
            !state->beatport_public_request &&
            ((state->discogs_live_view && !state->musicbrainz_release_loaded) ||
             (state->musicbrainz_live_view &&
              state->musicbrainz_kind==
                  djmeta::online::musicbrainz::SearchKind::Release &&
              !state->musicbrainz_release_loaded));
        bool exact_release_activation=false;
        if(activation_current) {
            // Suppress intermediate selection-change callbacks while changing
            // the active row; refresh controls after the atomic retarget.
            state->updating_musicbrainz_selection=true;
            exact_release_activation=native_focus_exact_release_row(
                state->metadata_list,activated_release_row);
            state->updating_musicbrainz_selection=false;
            if(exact_release_activation) {
                refresh_musicbrainz_detail_rows(*state);
                update_online_release_load_button(*state);
            }
        }
        const bool discogs_activation=exact_release_activation &&
            state->discogs_live_view &&
            !state->musicbrainz_release_loaded;
        if (exact_release_activation &&
            IsWindowEnabled(GetDlgItem(dialog,IDC_METADATA_MB_LOAD_RELEASE)) &&
            (discogs_activation || may_activate_musicbrainz_release(header->code,
                state->show_candidate && state->musicbrainz_live_view,
                state->musicbrainz_kind==
                    djmeta::online::musicbrainz::SearchKind::Release,
                state->musicbrainz_release_loaded,
                state->candidate_source_index==state->selected_track_index,
                header->code==LVN_KEYDOWN?VK_RETURN:0))) {
            // A native ListView double-click or Enter is equivalent to
            // clicking Load release. Both providers verify selected identities;
            // a Discogs master navigates to editions, never to tag fields.
            SendMessageW(dialog,WM_COMMAND,
                MAKEWPARAM(IDC_METADATA_MB_LOAD_RELEASE,BN_CLICKED),
                reinterpret_cast<LPARAM>(GetDlgItem(dialog,
                                                    IDC_METADATA_MB_LOAD_RELEASE)));
            return TRUE;
        }
        if (header && header->idFrom == IDC_METADATA_LIST &&
            header->code == LVN_ITEMCHANGED && state->show_candidate &&
            state->musicbrainz_live_view) {
            if (!state->updating_musicbrainz_selection) {
                const auto* changed=reinterpret_cast<const NMLISTVIEW*>(lp);
                if (changed && (changed->uChanged & LVIF_STATE) &&
                    ((changed->uNewState & LVIS_SELECTED) !=
                     (changed->uOldState & LVIS_SELECTED))) {
                    invalidate_online_request(*state);
                    refresh_musicbrainz_detail_rows(*state);
                    update_online_release_load_button(*state);
                }
            }
            return TRUE;
        }
        if(header && header->idFrom==IDC_METADATA_MB_DETAILS &&
           header->code==LVN_COLUMNCLICK) {
            const auto* click=reinterpret_cast<const NMLISTVIEW*>(lp);
            if(click && click->iSubItem>=0 && click->iSubItem<4) {
                const int column=click->iSubItem;
                if(state->online_detail_grid.sort_column==column)
                    state->online_detail_grid.sort_descending=
                        !state->online_detail_grid.sort_descending;
                else {
                    state->online_detail_grid.sort_column=column;
                    state->online_detail_grid.sort_descending=false;
                }
                if(!native_sort_evidence_details(state->musicbrainz_details,
                       state->online_detail_grid.sort_column,
                       state->online_detail_grid.sort_descending))
                    throw std::runtime_error(
                        "Evidence sort refused ambiguous source-row identity.");
                show_review_grid_sort_arrow(state->musicbrainz_details,
                                             state->online_detail_grid);
            }
            return TRUE;
        }
        if(header && header->idFrom==IDC_METADATA_MB_DETAILS &&
           header->code==LVN_KEYDOWN) {
            const auto* key=reinterpret_cast<const NMLVKEYDOWN*>(lp);
            if(key && native_evidence_copy_hotkey(
                  key->wVKey,(GetKeyState(VK_CONTROL)&0x8000)!=0,
                  (GetKeyState(VK_MENU)&0x8000)!=0,
                  (GetKeyState(VK_SHIFT)&0x8000)!=0)) {
                SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(41411u,0),0);
                return TRUE;
            }
        }
        // Field-level source identity, evidence scope and date meaning are
        // available on the real lower native ListView, not just the summary.
        if (header && header->idFrom == IDC_METADATA_MB_DETAILS &&
            header->code == LVN_GETINFOTIPW) {
            auto* tip=reinterpret_cast<NMLVGETINFOTIPW*>(lp);
            if (tip->iItem>=0 && tip->pszText && tip->cchTextMax>0 &&
                state->show_candidate && state->musicbrainz_live_view &&
                state->candidate_source_index==state->selected_track_index) {
                const auto idx=native_online_selected_candidate_index(
                    state->metadata_list,state->candidate_view_order,
                    state->candidate_rows.size());
                if (idx && *idx<state->musicbrainz_detail_groups.size()) {
                        const auto& rows=state->musicbrainz_detail_groups[*idx];
                        const auto row=native_evidence_source_row(
                            state->musicbrainz_details,tip->iItem,rows.size());
                        if (row) {
                            const auto& item=rows[*row];
                            const bool physical_source=
                                djmeta::online::is_local_physical_original(item);
                            const bool cue_source=
                                djmeta::online::is_local_cue_inventory(item);
                            const auto preference=physical_source || cue_source
                                ? std::string{} : djmeta::online::online_field_preference_note(
                                    item,state->provider_preferences);
                            const auto comparison=manual_source_comparison_group(*state,*idx)
                                ? djmeta::online::manual_source_comparison_note(rows,*row):std::string{};
                            const auto label=
                                L"Source: "+(cue_source
                                    ? from_utf8(item.candidate.provider)
                                    : from_utf8(djmeta::online::online_evidence_origin_label(item)))+
                                L"\nSource line / provider ID: "+(physical_source
                                    ? std::wstring(L"(not supplied; original local tag)")
                                    : from_utf8(item.candidate.source_id))+
                                L"\nScope: "+(physical_source
                                    ? std::wstring(L"physical audio metadata")
                                    : cue_source
                                    ? std::wstring(L"original CUE album/track/structure")
                                    : from_utf8(djmeta::online::online_evidence_scope_label(
                                        item.candidate.scope)))+
                                L"\nDate meaning: "+from_utf8(
                                    djmeta::online::online_evidence_date_label(
                                        item.candidate.date_meaning))+
                                L"\nReason: "+from_utf8(item.reason)+
                                (preference.empty()?std::wstring{}:L"\n"+from_utf8(preference))+
                                (comparison.empty()?std::wstring{}:L"\n"+from_utf8(comparison))+
                                L"\nOriginal: "+show_field_values(item.original_values)+
                                L"\nEvidence: "+show_field_values(item.candidate.values)+
                                L"\nRead-only; no tag or CUE write authorization.";
                            lstrcpynW(tip->pszText,label.c_str(),tip->cchTextMax);
                        }
                }
            }
            return TRUE;
        }
        if (header && header->idFrom == IDC_METADATA_LIST &&
            header->code == LVN_GETINFOTIPW) {
            auto* tip = reinterpret_cast<NMLVGETINFOTIPW*>(lp);
            if (tip->iItem >= 0 && tip->pszText && tip->cchTextMax > 0) {
                const auto row = static_cast<std::size_t>(tip->iItem);
                if (state->show_candidate) {
                    if (state->candidate_source_index == state->selected_track_index &&
                        row < state->candidate_view_order.size()) {
                        const auto idx = state->candidate_view_order[row];
                        if (idx < state->candidate_rows.size()) {
                            const auto& item = state->candidate_rows[idx];
                            const auto album_target=native_verified_album_source_target(
                                item.field,item.reason,state->musicbrainz_release_loaded,
                                state->candidate_source_index==state->selected_track_index,
                                state->entries.size());
                            if(album_target && state->musicbrainz_live_view) {
                                const std::wstring guidance=
                                    L"Verified read-only physical album source #"+
                                    std::to_wstring(*album_target+1)+
                                    L". Double-click or Enter to inspect this "
                                    L"captured source in Review. Included online "
                                    L"fields must be reset before switching. "
                                    L"No bulk approval.";
                                lstrcpynW(tip->pszText,guidance.c_str(),
                                    tip->cchTextMax);
                                return TRUE;
                            }
                            const bool is_cue_inventory =
                                item.reason == "cue_inventory_read_only" ||
                                item.reason == "cue_inventory_unqualified";
                            const auto official_source=
                                djmeta::online::online_evidence_origin_label(item);
                            const bool browse_result =
                                item.reason.starts_with("musicbrainz_live_candidate_rank_");
                            const std::wstring label = browse_result
                                ? (L"Source: official MusicBrainz HTTPS search"
                                   L"\nTitle: " + from_utf8(item.field) +
                                   L"\nArtist: " + show_field_values(item.original_values) +
                                   L"\nEdition date: " +
                                       show_field_values(item.candidate.values) +
                                   L"\nMusicBrainz ID: " +
                                       from_utf8(item.candidate.source_id) +
                                   L"\nRank is only API search relevance, NOT match confidence.")
                                : std::wstring(is_cue_inventory
                                    ? L"Source: actual local CUE carrier"
                                    : official_source=="Discogs API"
                                    ? L"Source: official Discogs HTTPS API (read-only)"
                                    : official_source=="MusicBrainz API"
                                    ? L"Source: official MusicBrainz HTTPS API (read-only)"
                                    : L"Source: manual paste, provider unverified") +
                                L"\nDeclared provider: " + from_utf8(item.candidate.provider) +
                                L"\nSource ID: " + from_utf8(item.candidate.source_id) +
                                L"\nField: " + from_utf8(item.field) +
                                L"\nReason: " + from_utf8(item.reason) +
                                L"\nOriginal: " + show_field_values(item.original_values) +
                                L"\nProposal: " + show_field_values(item.candidate.values);
                            lstrcpynW(tip->pszText, label.c_str(), tip->cchTextMax);
                        }
                    }
                    return TRUE; // never show stale normalization rule details
                }
                if (state->existing_tags_view) {
                    if (const auto field=original_tag_field_at(*state,row)) {
                        const auto& original=state->existing_tag_rows[*field];
                        const std::wstring label=original.first+L": "+
                            original.second+L"\nOriginal physical tag. "+
                            L"Missing online evidence never deletes this physical tag. Ctrl+A selects original fields; "
                            L"Ctrl+C or right-click copies the original field number and separate ordered values.";
                        lstrcpynW(tip->pszText,label.c_str(),tip->cchTextMax);
                    }
                    return TRUE; // never leak an unrelated proposal tooltip
                }
                if (row < state->metadata_view_group.size() &&
                    state->metadata_view_group[row]>=0) {
                    lstrcpynW(tip->pszText,
                        L"Display group only. Double-click or press Enter to show its "
                        L"proposals. Select individual proposal rows for field actions; "
                        L"the group itself never approves a change.",tip->cchTextMax);
                    return TRUE;
                }
                if (row < state->metadata_view_order.size()) {
                    const auto index = state->metadata_view_order[row];
                    if (index < state->focused_metadata_rows.size()) {
                        const auto& entry = state->focused_metadata_rows[index];
                        std::string manual_info;
                        if (const auto* decision = decision_for_row(*state, entry);
                            decision && decision->action == djmeta::ReviewAction::ManualValue)
                            manual_info = "\nManual staged value: " + decision->manual_value;
                        const auto label = from_utf8(
                            "Rules: " + entry.rule_ids + "\nWhy: " +
                            entry.rationales + "\nOriginal: " + entry.original +
                            "\nRule proposal: " + entry.proposed + manual_info+
                            "\nRight-click Show pending proposals only to hide decided fields; track/batch action scopes still include all their proposals. "
                            "For one Manual scalar correction, Create rule from my correction copies a disabled REVIEW draft with per-source original/active/draft values and exclusion reasons; never installs rules. "
                            "Copy correction rule JSON transfers one disabled rule in the shared schema; never installs it or replaces active rules. "
                            "Preview my correction rule impact or Preview clipboard rule impact displays the fresh batch comparison without changing the clipboard. "
                            "Copy impact of clipboard rule draft reads one disabled JSON rule and replaces the clipboard with fresh batch impact; no local Manual decision or installation. "
                            "View normalization rules displays the captured rules in Studio; Copy normalization rule inventory copies the same read-only evidence. "
                            "Ctrl+A selects visible proposals for this track, excluding group headers and collapsed values. "
                            "Ctrl+C or right-click copies "
                            "normalization review evidence. Copy never accepts or writes metadata.");
                        lstrcpynW(tip->pszText, label.c_str(), tip->cchTextMax);
                    }
                }
            }
            return TRUE;
        }
        if (header && header->idFrom == IDC_METADATA_LIST &&
            header->code == LVN_COLUMNCLICK) {
            const auto* click = reinterpret_cast<const NMLISTVIEW*>(lp);
            if (click->iSubItem >= 0 && click->iSubItem < 5) {
                if (state->show_candidate) {
                    if (click->iSubItem == state->candidate_sort_column)
                        state->candidate_sort_descending = !state->candidate_sort_descending;
                    else {
                        state->candidate_sort_column = click->iSubItem;
                        state->candidate_sort_descending = false;
                    }
                    update_metadata_table(*state);
                    auto sort_view = state->detail_grid;
                    sort_view.sort_column = state->candidate_sort_column;
                    sort_view.sort_descending = state->candidate_sort_descending;
                    show_review_grid_sort_arrow(state->metadata_list, sort_view);
                } else {
                    if (click->iSubItem == state->detail_grid.sort_column)
                        state->detail_grid.sort_descending = !state->detail_grid.sort_descending;
                    else {
                        state->detail_grid.sort_column = click->iSubItem;
                        state->detail_grid.sort_descending = false;
                    }
                    update_metadata_table(*state);
                    show_review_grid_sort_arrow(state->metadata_list, state->detail_grid);
                }
            }
            return TRUE;
        }
        if (header && header->idFrom == IDC_METADATA_LIST &&
            header->code == LVN_GETDISPINFOW) {
            auto* info = reinterpret_cast<NMLVDISPINFOW*>(lp);
            if ((info->item.mask & LVIF_TEXT) != 0 && info->item.iItem >= 0) {
                state->cell_buffer = metadata_cell_text(*state,
                    static_cast<std::size_t>(info->item.iItem), info->item.iSubItem);
                info->item.pszText = state->cell_buffer.data();
            }
            return TRUE;
        }
        if (header && header->idFrom == IDC_BATCH_LIST &&
            header->hwndFrom==state->list &&
            (header->code==LVN_ITEMCHANGED || header->code==LVN_ODSTATECHANGED)) {
            // Native single-row and owner-data range selection share the
            // cheap display projection; neither grants approval or audits
            // the batch again. The command handler still rechecks the IDs.
            const bool selection_changed=header->code==LVN_ITEMCHANGED
                ? ((reinterpret_cast<const NMLISTVIEW*>(lp)->uNewState ^
                    reinterpret_cast<const NMLISTVIEW*>(lp)->uOldState)&LVIS_SELECTED)!=0
                : ((reinterpret_cast<const NMLVODSTATECHANGE*>(lp)->uNewState ^
                    reinterpret_cast<const NMLVODSTATECHANGE*>(lp)->uOldState)&LVIS_SELECTED)!=0;
            if(selection_changed) update_file_preview_scope_controls(*state);
            return TRUE;
        }
        if (header && header->idFrom == IDC_BATCH_LIST &&
            header->code == LVN_GETINFOTIPW) {
            auto* tip = reinterpret_cast<NMLVGETINFOTIPW*>(lp);
            if (tip->iItem >= 0 && tip->pszText && tip->cchTextMax > 0) {
                const auto view_row = static_cast<std::size_t>(tip->iItem);
                if (view_row < state->view_order.size()) {
                    const auto source_row = state->view_order[view_row];
                    if (source_row < state->entries.size()) {
                        const auto& entry = state->entries[source_row];
                        std::string detail="Selected file action: "+
                            std::string(djmeta::file_action_label(entry.file_action))+
                            " (preview only)";
                        if(source_row < state->table.rows.size())
                            detail+="; "+std::string(djmeta::inspect_file_action_intent(
                                entry.file_action,entry.input,state->table.rows[source_row]).reason);
                        detail+="\n";
                        if (source_row < state->table.rows.size()) {
                            const auto& issues = state->table.rows[source_row].issues;
                            if (!issues.empty()) detail = "Safety findings:";
                            for (const auto& issue : issues) {
                                detail += "\n- ";
                                detail += issue_status_text(issue);
                                detail += " [";
                                detail += issue;
                                detail += "]";
                            }
                        }
                        // Put safety first: long source/target paths must not
                        // truncate a secondary warning in the native infotip.
                        if (!detail.empty()) detail += "\n";
                        detail += "Physical source: " + entry.source_probe_detail +
                            "\nRaw candidate: " +
                            (entry.raw_target_probe_detail.empty()
                                ? std::string("not inspected") : entry.raw_target_probe_detail) +
                            "\nFinal foobar destination and CUE links remain unqualified.";
                        const std::wstring wide_detail = from_utf8(detail);
                        lstrcpynW(tip->pszText, wide_detail.c_str(), tip->cchTextMax);
                    }
                }
            }
            return TRUE;
        }
        if (header && header->idFrom == IDC_BATCH_LIST &&
            header->code == LVN_COLUMNCLICK) {
            const auto* click = reinterpret_cast<const NMLISTVIEW*>(lp);
            if (click->iSubItem >= 0 &&
                click->iSubItem < djmeta::kBatchPreviewColumnCount) {
                if (state->layout.sort_column == click->iSubItem)
                    state->layout.sort_descending = !state->layout.sort_descending;
                else {
                    state->layout.sort_column = click->iSubItem;
                    state->layout.sort_descending = false;
                }
                update_table(*state); // preserves selected underlying row IDs
                show_sort_arrow(*state);
            }
            return TRUE;
        }
        if (header && header->idFrom == IDC_BATCH_LIST &&
            header->code == LVN_GETDISPINFOW) {
            auto* info = reinterpret_cast<NMLVDISPINFOW*>(lp);
            if ((info->item.mask & LVIF_TEXT) != 0 && info->item.iItem >= 0) {
                const auto view_index = static_cast<std::size_t>(info->item.iItem);
                if (view_index < state->view_order.size())
                    state->cell_buffer = cell_text(*state,
                        state->view_order[view_index], info->item.iSubItem);
                else
                    state->cell_buffer.clear();
                info->item.pszText = state->cell_buffer.data();
            }
            return TRUE;
        }
    }

    if (message == WM_CONTEXTMENU) {
        // Fallback for dialog-forwarded header notifications; the subclass
        // handles native keyboard and right-click delivery directly.
        const HWND requested = reinterpret_cast<HWND>(wp);
        if(requested==state->metadata_list && state->tabs && TabCtrl_GetCurSel(state->tabs)==1 &&
           state->existing_tags_view && !state->show_candidate) {
            bool copy_allowed=false,select_allowed=false;
            try { select_allowed=!current_original_tag_inventory(*state).fields.empty(); } catch(...) {}
            try { (void)capture_original_tag_receipt(*state); copy_allowed=true; } catch(...) {}
            const HMENU menu=create_original_tag_inventory_menu(copy_allowed,select_allowed);
            if(!menu) return TRUE;
            POINT point{};
            if(lp==static_cast<LPARAM>(-1)) {
                RECT rect{}; GetWindowRect(state->metadata_list,&rect); point={rect.left+16,rect.top+16};
            } else point={static_cast<short>(LOWORD(lp)),static_cast<short>(HIWORD(lp))};
            const auto command=TrackPopupMenu(menu,TPM_RETURNCMD|TPM_RIGHTBUTTON|TPM_NONOTIFY,
                point.x,point.y,0,dialog,nullptr);
            DestroyMenu(menu);
            if(command==kNativeOriginalTagCopyCommand || command==kNativeOriginalTagSelectCommand)
                SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(command,0),0);
            return TRUE;
        }
        if(requested==state->metadata_list && state->tabs && TabCtrl_GetCurSel(state->tabs)==1 &&
           !state->show_candidate && !state->existing_tags_view) {
            bool allowed=false;
            try { (void)capture_normalization_review_receipt(*state); allowed=true; } catch(...) {}
            bool select_allowed=false;
            try { (void)capture_visible_normalization_review_rows(*state); select_allowed=true; } catch(...) {}
            bool pending_allowed=false;
            try { (void)current_normalization_review_analysis(*state); pending_allowed=true; } catch(...) {}
            bool draft_allowed=false;
            try { (void)capture_correction_rule(*state,{}); draft_allowed=true; } catch(...) {}
            const HMENU menu=create_normalization_review_copy_menu(allowed,select_allowed,
                pending_allowed,state->review_pending_only,draft_allowed,
                pending_allowed && !state->entries.empty() && state->entries.size()<=128,
                rule_inventory_context_current(*state));
            if(!menu) return TRUE;
            POINT point{};
            if(lp==static_cast<LPARAM>(-1)) {
                RECT rect{}; GetWindowRect(state->metadata_list,&rect); point={rect.left+16,rect.top+16};
            } else point={static_cast<short>(LOWORD(lp)),static_cast<short>(HIWORD(lp))};
            const auto command=TrackPopupMenu(menu,TPM_RETURNCMD|TPM_RIGHTBUTTON|TPM_NONOTIFY,
                point.x,point.y,0,dialog,nullptr);
            DestroyMenu(menu);
            if(command==kNativeReviewReceiptCommand || command==kNativeReviewSelectVisibleCommand ||
               command==kNativeReviewPendingFilterCommand || command==kNativeCorrectionRuleDraftCommand ||
               command==kNativeCorrectionRuleJsonCommand || command==kNativeClipboardRuleImpactCommand ||
               command==kNativeRuleInventoryCommand || native_rule_inventory_view_filter(command) ||
               command==kNativeCorrectionRuleViewCommand || command==kNativeClipboardRuleViewCommand ||
               command==kNativeCorrectionRuleEditCommand || command==kNativeClipboardRuleEditCommand ||
               command==kNativeRuleBrowserCommand)
                SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(command,0),0);
            return TRUE;
        }
        if(requested==state->history_list &&
           state->tabs && TabCtrl_GetCurSel(state->tabs)==3) {
            const HMENU menu=CreatePopupMenu();
            if(!menu) return TRUE;
            const bool has_rows=!state->stale && !state->refreshing &&
                !state->history_view_order.empty();
            const bool one=has_rows &&
                ListView_GetSelectedCount(state->history_list)==1;
            AppendMenuW(menu,MF_STRING|(one?MF_ENABLED:MF_GRAYED),
                        41540u,L"Copy selected History action (Ctrl+C)");
            AppendMenuW(menu,MF_STRING|(has_rows?MF_ENABLED:MF_GRAYED),
                        41541u,L"Copy filtered History (read-only)");
            POINT point{};
            if(lp==static_cast<LPARAM>(-1)) {
                RECT rect{};
                GetWindowRect(state->history_list,&rect);
                point={rect.left+16,rect.top+16};
            } else {
                point={static_cast<short>(LOWORD(lp)),
                       static_cast<short>(HIWORD(lp))};
            }
            const UINT command=TrackPopupMenu(menu,
                TPM_RETURNCMD|TPM_RIGHTBUTTON|TPM_NONOTIFY,
                point.x,point.y,0,dialog,nullptr);
            DestroyMenu(menu);
            if(command==41540u || command==41541u)
                SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(command,0),0);
            return TRUE;
        }
        if(requested==dialog && state->show_metadata) {
            // Right-click only the actual gap; ordinary list/header menus
            // and keyboard context menus keep their existing semantics.
            RECT master{},detail{};
            POINT point{};
            if(lp==static_cast<LPARAM>(-1)) {
                if(current_review_split_rects(*state,master,detail)) {
                    point.x=(master.right+detail.left)/2;
                    point.y=(std::max)(master.top,detail.top)+12;
                    ClientToScreen(dialog,&point);
                }
            } else {
                point.x=static_cast<short>(LOWORD(lp));
                point.y=static_cast<short>(HIWORD(lp));
            }
            POINT hit=point;
            if(ScreenToClient(dialog,&hit) &&
               current_review_split_rects(*state,master,detail) &&
               review_split_gap_hit(master,detail,hit.x,hit.y)) {
                const HMENU menu=CreatePopupMenu();
                if(!menu) return TRUE;
                constexpr UINT narrow=41520u,widen=41521u,reset=41522u;
                AppendMenuW(menu,MF_STRING,narrow,
                            L"Narrow source pane (Ctrl+Shift+Left)");
                AppendMenuW(menu,MF_STRING,widen,
                            L"Widen source pane (Ctrl+Shift+Right)");
                AppendMenuW(menu,MF_SEPARATOR,0,nullptr);
                AppendMenuW(menu,MF_STRING,reset,
                            L"Reset divider (Ctrl+Shift+Home)");
                const UINT selected=TrackPopupMenu(menu,
                    TPM_RIGHTBUTTON|TPM_RETURNCMD|TPM_NONOTIFY,
                    point.x,point.y,0,dialog,nullptr);
                DestroyMenu(menu);
                const auto action=selected==narrow
                    ? NativeReviewSplitAction::NarrowSource
                    : selected==widen
                    ? NativeReviewSplitAction::WidenSource
                    : selected==reset
                    ? NativeReviewSplitAction::Reset
                    : NativeReviewSplitAction::None;
                if(native_review_split_valid_action(action))
                    SendMessageW(dialog,kNativeReviewSplitMessage,
                                 static_cast<WPARAM>(action),0);
                return TRUE;
            }
        }
        if (requested == state->list) {
            const HMENU menu = CreatePopupMenu();
            if (!menu) return TRUE;
            constexpr UINT inspectCommand = 41300u;
            AppendMenuW(menu, MF_STRING |
                (ListView_GetSelectedCount(state->list) ? MF_ENABLED : MF_GRAYED),
                inspectCommand, L"Inspect selected raw targets (read-only)");
            // A reverse link exists only after Inspect CUE produced a
            // current physical FILE graph. Ambiguous multiple CUE carriers
            // cannot be chosen by sorting or by a guessed basename.
            constexpr UINT relatedCueCommand = 41301u;
            std::size_t related_count=0;
            try { related_count=related_cues_for_selected_file(*state).size(); }
            catch(const std::exception&) { related_count=0; }
            AppendMenuW(menu, MF_STRING |
                (related_count==1 ? MF_ENABLED : MF_GRAYED),
                relatedCueCommand,
                related_count>1
                    ? L"Multiple related CUEs (inspect CUE queue)"
                    : L"Inspect related CUE (read-only)");
            POINT point{};
            if (lp == static_cast<LPARAM>(-1)) {
                RECT rect{};
                GetWindowRect(state->list, &rect);
                point.x = rect.left + 12;
                point.y = rect.top + 12;
            } else {
                point.x = static_cast<short>(LOWORD(lp));
                point.y = static_cast<short>(HIWORD(lp));
            }
            const UINT command = TrackPopupMenu(menu,
                TPM_RETURNCMD | TPM_RIGHTBUTTON, point.x, point.y,
                0, dialog, nullptr);
            DestroyMenu(menu);
            if (command == inspectCommand || command == relatedCueCommand)
                SendMessageW(dialog, WM_COMMAND, MAKEWPARAM(command, 0), 0);
            return TRUE;
        }
        if (requested == state->metadata_track_list) {
            if (show_active_track_grid_column_menu(dialog,*state,lp)) {
                update_master_table(*state);
                update_metadata_table(*state);
            }
            return TRUE;
        }
        if (requested == state->metadata_list) {
            if (show_active_detail_grid_column_menu(dialog,*state,lp))
                update_metadata_table(*state);
            return TRUE;
        }
        if (requested == state->musicbrainz_details) {
            // Contextual single-field read-only action. Disabled for search
            // snippets, unverified clipboard, physical tags and stale CUEs.
            constexpr UINT cuePreviewCommand=41410u;
            constexpr UINT copyEvidenceCommand=41411u;
            const int selected_group=ListView_GetNextItem(
                state->metadata_list,-1,LVNI_SELECTED);
            std::size_t evidence_group=state->musicbrainz_detail_groups.size();
            if(selected_group>=0 &&
               static_cast<std::size_t>(selected_group)<state->candidate_view_order.size())
                evidence_group=state->candidate_view_order[
                    static_cast<std::size_t>(selected_group)];
            const bool can_copy=native_evidence_receipt_allowed(
                state->show_candidate,state->musicbrainz_live_view,
                state->candidate_source_index==state->selected_track_index &&
                state->selected_track_index<state->entries.size(),
                state->stale,state->refreshing,
                state->musicbrainz_request || state->discogs_request ||
                state->beatport_public_request,
                ListView_GetSelectedCount(state->metadata_list),
                ListView_GetSelectedCount(state->musicbrainz_details),
                evidence_group,state->musicbrainz_detail_groups.size());
            const bool possible=state->show_candidate &&
                state->musicbrainz_release_loaded &&
                state->cue_postimage_snapshot.has_value() &&
                state->cue_postimage_source==state->selected_track_index &&
                state->candidate_source_index==state->selected_track_index &&
                state->cue_postimage_discogs==state->discogs_live_view &&
                !state->stale &&
                ListView_GetSelectedCount(state->musicbrainz_details)==1;
            const HMENU menu=CreatePopupMenu();
            if(!menu) return TRUE;
            AppendMenuW(menu,MF_STRING | (possible?MF_ENABLED:MF_GRAYED),
                        cuePreviewCommand,
                        L"Preview selected CUE values (read-only)");
            AppendMenuW(menu,MF_STRING | (can_copy?MF_ENABLED:MF_GRAYED),
                        copyEvidenceCommand,
                        L"Copy selected field evidence (Ctrl+C, read-only)");
            const bool can_add=manual_source_comparison_can_add(*state);
            const NativeWorkflowAuditFence add_menu_fence(*state);
            const auto add_menu_source=state->selected_track_index;
            AppendMenuW(menu,MF_STRING | (can_add?MF_ENABLED:MF_GRAYED),
                        kManualCompareAddCommand,L"Add another pasted source (read-only)");
            POINT point{};
            if(lp==static_cast<LPARAM>(-1)) {
                RECT rect{};
                GetWindowRect(state->musicbrainz_details,&rect);
                point.x=rect.left+16;point.y=rect.top+16;
            } else {
                point.x=static_cast<short>(LOWORD(lp));
                point.y=static_cast<short>(HIWORD(lp));
            }
            const UINT selected=TrackPopupMenu(
                menu,TPM_RETURNCMD|TPM_RIGHTBUTTON,
                point.x,point.y,0,dialog,nullptr);
            DestroyMenu(menu);
            if(selected==kManualCompareAddCommand &&
               (!can_add || !add_menu_fence.current() ||
                state->selected_track_index!=add_menu_source ||
                !manual_source_comparison_can_add(*state)))
                return TRUE;
            if(selected==cuePreviewCommand || selected==copyEvidenceCommand ||
               selected==kManualCompareAddCommand)
                SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(selected,0),0);
            return TRUE;
        }
        if (requested == ListView_GetHeader(state->list)) {
            show_column_menu(dialog, *state, lp);
            return TRUE;
        }
        if (requested == ListView_GetHeader(state->metadata_track_list)) {
            if (show_active_track_grid_column_menu(dialog,*state,lp)) {
                update_master_table(*state);
                update_metadata_table(*state);
            }
            return TRUE;
        }
        if (requested == ListView_GetHeader(state->metadata_list)) {
            if (show_active_detail_grid_column_menu(dialog,*state,lp))
                update_metadata_table(*state);
            return TRUE;
        }
    }
    if (message == WM_DESTROY) {
        SetDlgItemTextW(dialog,IDC_METADATA_DISCOGS_TOKEN,L"");
        try {
            save_batch_dialog_window_size(*state);
        } catch (const std::exception&) {
            // Invalid display state never blocks closing the preview.
        }
        // UI layout is independent of preview Cancel/Close. Save only display
        // preferences, never route edits, media metadata or file operations.
        try {
            store_review_split_offset(state->review_split_offset_96);
        } catch (const std::exception&) {
            // Corrupt visual geometry must not block closing.
        }
        try {
            if (state->initial_client_width <= 0 || !state->metadata_track_list ||
                !state->metadata_list || !state->list) return FALSE;
            capture_column_layout(*state);
            store_batch_table_layout(state->layout);
            if (state->native_grid_candidate_mode) {
                capture_review_grid_controls(state->metadata_track_list,
                    state->candidate_track_grid,current_dpi(state->metadata_track_list));
                capture_review_grid_controls(state->metadata_list,
                    state->candidate_detail_grid,current_dpi(state->metadata_list));
            } else if (state->show_metadata) {
                capture_review_grid_controls(state->metadata_track_list,
                    state->track_grid,current_dpi(state->metadata_track_list));
                capture_review_grid_controls(state->metadata_list,
                    state->detail_grid,current_dpi(state->metadata_list));
            }
            store_track_grid_layout(state->track_grid);
            store_detail_grid_layout(state->detail_grid);
            store_candidate_track_grid_layout(state->candidate_track_grid);
            if(state->online_detail_columns_applied)
                capture_review_grid_controls(state->musicbrainz_details,
                    state->online_detail_grid,current_dpi(state->musicbrainz_details));
            store_online_detail_grid_layout(state->online_detail_grid);
            store_candidate_detail_grid_layout(state->candidate_detail_grid);
        } catch (const std::exception&) {
            // Invalid profile display state is non-critical; retain defaults.
        }
        return FALSE;
    }

    if (message == WM_DPICHANGED) {
        const int new_dpi = static_cast<int>(LOWORD(wp));
        if (new_dpi >= 96 && new_dpi <= 768 && state->active_dpi != new_dpi) {
            // Capture at the *previous* DPI before applying a new scale.
            // Preserve hidden logical widths and current user resizing.
            if (state->native_grid_candidate_mode) {
                capture_review_grid_controls(state->metadata_track_list,
                    state->candidate_track_grid,state->active_dpi);
                capture_review_grid_controls(state->metadata_list,
                    state->candidate_detail_grid,state->active_dpi);
            } else if (state->show_metadata) {
                capture_review_grid_controls(state->metadata_track_list,
                    state->track_grid,state->active_dpi);
                capture_review_grid_controls(state->metadata_list,
                    state->detail_grid,state->active_dpi);
            }
            if (state->online_detail_columns_applied)
                capture_review_grid_controls(state->musicbrainz_details,
                    state->online_detail_grid,state->active_dpi);
            state->active_dpi = new_dpi;
            // WM_SIZE can run synchronously from SetWindowPos below.
            // Scale the hidden/visible lower table before that re-layout so
            // it cannot be captured at the new DPI with old pixel widths.
            if (state->online_detail_columns_applied)
                apply_review_grid_controls(state->musicbrainz_details,
                    state->online_detail_grid,state->active_dpi);
        }
        const auto* dimensions = reinterpret_cast<const RECT*>(lp);
        if (dimensions) SetWindowPos(dialog, nullptr,
            dimensions->left, dimensions->top,
            dimensions->right - dimensions->left,
            dimensions->bottom - dimensions->top,
            SWP_NOZORDER | SWP_NOACTIVATE);
        apply_review_grid_controls(state->metadata_track_list,
            state->native_grid_candidate_mode?state->candidate_track_grid:state->track_grid,
            state->active_dpi,
            state->native_grid_candidate_mode &&
            state->candidate_online_track_columns_active ? 3 : -1);
        apply_review_grid_controls(state->metadata_list,
            state->native_grid_candidate_mode?state->candidate_detail_grid:state->detail_grid,
            state->active_dpi);
        align_native_preview_form(dialog);
        layout_precision_page(*state);
        return TRUE;
    }

    if (message != WM_COMMAND) return FALSE;
    if(state->receipt_modal_active) return TRUE;
    const int id = LOWORD(wp);
    const auto native_command = native_preview_command(message, wp);
    const auto check_scope=native_workspace_command_check_scope(
        native_command,message,wp);
    // These three actions all navigate first and invoke Inspect CUE second.
    // While the single SDK worker slot is occupied, the nested Inspect
    // would only cancel/reject. Refuse BEFORE changing the source, tab,
    // queue cursor or discard confirmation; the user can retry after drain.
    const bool cue_inspection_navigation=id==41301u ||
        (HIWORD(wp)==BN_CLICKED &&
         (id==IDC_BATCH_NEXT_CUE || id==IDC_BATCH_BACK_TO_CUE));
    // Reject a reentrant command before it cancels a worker, retires a
    // receipt, starts consent, or uses the nested no-op source validator.
    // The existing per-command scope remains the sole validation policy.
    if(state->checking_snapshot &&
       (check_scope!=NativeWorkspaceCheckScope::None || cue_inspection_navigation ||
        ((id==IDC_METADATA_GENERATE_CUE || id==IDC_BATCH_REFRESH) &&
         HIWORD(wp)==BN_CLICKED))) {
        SetDlgItemTextW(dialog,IDC_BATCH_HINT,kSourceValidationPending);
        return TRUE;
    }
    if(id==IDC_RULE_BROWSER_OPEN) {
        const HWND button=GetDlgItem(dialog,IDC_RULE_BROWSER_OPEN);
        if(HIWORD(wp)!=BN_CLICKED || !button ||
           reinterpret_cast<HWND>(lp)!=button ||
           !(GetWindowLongPtrW(button,GWL_STYLE)&WS_VISIBLE) ||
           !IsWindowEnabled(button) || !rule_inventory_context_current(*state) ||
           state->plan_review_visible || state->precision_page_visible)
            return TRUE;
    }
    if(id==IDC_RULE_BROWSER_FILTER || id==IDC_RULE_BROWSER_QUERY ||
       id==IDC_RULE_BROWSER_SEARCH || id==IDC_RULE_BROWSER_DETAIL) {
        const HWND rule_control=GetDlgItem(dialog,id);
        if(!rule_control || reinterpret_cast<HWND>(lp)!=rule_control ||
           !(GetWindowLongPtrW(rule_control,GWL_STYLE)&WS_VISIBLE)) return TRUE;
        if(!state->rule_browser || state->rule_browser_busy || state->checking_snapshot)
            return TRUE;
        if(!rule_browser_current(*state)) {
            hide_plan_review(*state);
            return TRUE;
        }
        if(!IsWindowEnabled(rule_control)) return TRUE;
        try {
            if((id==IDC_RULE_BROWSER_FILTER && HIWORD(wp)==CBN_SELCHANGE) ||
               (id==IDC_RULE_BROWSER_QUERY && HIWORD(wp)==EN_CHANGE))
                invalidate_rule_browser(*state);
            else if(id==IDC_RULE_BROWSER_SEARCH && HIWORD(wp)==BN_CLICKED)
                populate_rule_browser(*state);
        } catch(const std::exception& error) {
            if(rule_browser_current(*state)) {
                invalidate_rule_browser(*state);
                set_rule_browser_detail(*state,L"Rule browser blocked: "+from_utf8(error.what()));
            } else if(!state->retired) hide_plan_review(*state);
        }
        return TRUE;
    }
    if(id==IDC_RULE_DRAFT_REPLACEMENT || id==IDC_RULE_DRAFT_PREVIEW ||
       id==IDC_RULE_DRAFT_RESET || id==IDC_RULE_DRAFT_COPY) {
        // Hidden/retired controls never acquire authority through a queued command.
        const HWND rule_control=GetDlgItem(dialog,id);
        if(!rule_control || reinterpret_cast<HWND>(lp)!=rule_control ||
           !(GetWindowLongPtrW(rule_control,GWL_STYLE)&WS_VISIBLE)) return TRUE;
        if(!state->rule_editor || state->rule_editor_busy || state->checking_snapshot)
            return TRUE;
        if(!rule_editor_current(*state)) {
            hide_plan_review(*state);
            return TRUE;
        }
        if(!IsWindowEnabled(rule_control)) return TRUE;
        try {
            if(id==IDC_RULE_DRAFT_REPLACEMENT && HIWORD(wp)==EN_CHANGE) {
                invalidate_rule_editor_report(*state);
            } else if(HIWORD(wp)==BN_CLICKED && id!=IDC_RULE_DRAFT_REPLACEMENT) {
                if(id==IDC_RULE_DRAFT_RESET) {
                    const auto baseline_text=from_utf8(state->rule_editor->baseline.replacement);
                    if(!SetDlgItemTextW(dialog,IDC_RULE_DRAFT_REPLACEMENT,baseline_text.c_str()))
                        throw std::runtime_error("Cannot reset detached replacement.");
                    invalidate_rule_editor_report(*state);
                }
                update_rule_editor(dialog,*state,id==IDC_RULE_DRAFT_COPY);
            }
        } catch(const std::exception& error) {
            if(rule_editor_current(*state)) {
                state->rule_editor->validated_replacement.reset();
                EnableWindow(GetDlgItem(dialog,IDC_RULE_DRAFT_COPY),FALSE);
                const auto message_text=L"Detached draft blocked: "+from_utf8(error.what());
                SetWindowTextW(state->plan_review,message_text.c_str());
            } else if(!state->retired) hide_plan_review(*state);
        }
        return TRUE;
    }
    if(state->rule_report_visible) {
        if(id==IDC_BATCH_AUDIT && HIWORD(wp)==BN_CLICKED) {
            const bool was_browser=state->rule_browser.has_value();
            hide_plan_review(*state);
            if(!state->retired && g_workspace_owner==dispatch_lease && g_workspace==dialog) {
                const HWND browse=GetDlgItem(dialog,IDC_RULE_BROWSER_OPEN);
                SetFocus(was_browser && browse && IsWindowVisible(browse) && IsWindowEnabled(browse)
                    ? browse : state->metadata_list);
            }
            return TRUE;
        }
        // Never dispatch an action from a hidden Review control. Explicit
        // navigation and Refresh/Help/Close keep the ordinary lifecycle.
        if(id!=IDC_BATCH_REFRESH && id!=IDC_BATCH_HELP && id!=IDCANCEL)
            return TRUE;
        // Help and declined Refresh preserve the current input. The owned
        // modal wrapper rechecks evidence; affirmative Refresh retires it.
        if(id==IDCANCEL) hide_plan_review(*state);
    }
    if(cue_inspection_navigation && g_cue_target_job) {
        if(state->cue_target_job==g_cue_target_job)
            state->cue_target_job->request_stop();
        SetDlgItemTextW(dialog,IDC_BATCH_HINT,
            L"Previous CUE target inspection is finishing. Retry this navigation after it ends.");
        return TRUE;
    }
    // A newer explicit action supersedes a pending CUE inspection. Copies
    // and Help are read-only; Refresh invalidates only after affirmative
    // confirmation in refresh_workspace_snapshot, never on a declined prompt.
    if(state->cue_target_job && HIWORD(wp)==BN_CLICKED &&
       id!=IDC_METADATA_INSPECT_CUE && id!=IDC_BATCH_COPY_AUDIT &&
       id!=IDC_BATCH_COPY_ISSUES && id!=IDC_BATCH_HELP && id!=IDC_BATCH_REFRESH)
        state->cue_target_job->request_stop();
    // Programmatic edit notifications from the read-only receipt are inert.
    if(id==IDC_BATCH_PLAN_REVIEW) return TRUE;
    if(state->plan_review_visible) {
        // Back is navigation only and does not repeat the expensive audit.
        if(id==IDC_BATCH_AUDIT && HIWORD(wp)==BN_CLICKED) {
            hide_plan_review(*state);
            SetFocus(state->list);
            return TRUE;
        }
        // Copy commands always run the fresh existing whole-batch audit.
        // Help and Refresh keep the receipt until their owned modal returns.
        // Other commands retain the existing retirement policy.
        if(id!=IDC_BATCH_COPY_AUDIT && id!=IDC_BATCH_COPY_ISSUES &&
           id!=IDC_BATCH_HELP && id!=IDC_BATCH_REFRESH)
            hide_plan_review(*state);
    }
    try {
        if(native_dispatch_online_query_edit(message,wp,
               state->online_raw_route_valid,
               [&] { invalidate_online_request(*state); },
               [&] {
                   try {
                       update_table(*state); // full-batch File locations/CUE queue
                   } catch (...) {
                       mark_stale_workspace(*state);
                       throw;
                   }
               })) {
            // A delayed response must fail closed even after edit-and-restore.
            state->search_plan_identity.clear();
            state->musicbrainz_has_published_attempt=false;
            if(state->discogs_provider_selected)
                SetDlgItemTextW(dialog,IDC_METADATA_MB_SEARCH,L"Search Discogs");
            update_live_provider_controls(*state);
            return TRUE;
        }
        if(id==IDC_METADATA_REVIEW_SCOPE && HIWORD(wp)==CBN_SELCHANGE) {
            if(state->checking_snapshot) {
                SetDlgItemTextW(dialog,IDC_BATCH_HINT,kSourceValidationPending);
                return TRUE;
            }
            update_local_review_hint(*state);
            return TRUE;
        }
        if(id==IDC_METADATA_ONLINE_PROVIDER && HIWORD(wp)==CBN_SELCHANGE) {
            const auto provider_navigation_generation=state->workspace_generation;
            if(!confirm_online_preview_navigation(
                   dialog,*state,state->selected_track_index,true)) {
                if(!IsWindow(dialog) || g_workspace!=dialog || g_workspace_generation!=provider_navigation_generation ||
                   GetWindowLongPtrW(dialog,GWLP_USERDATA)!=reinterpret_cast<LONG_PTR>(state)) return TRUE;
                const int original=state->beatport_offline_selected?2:
                    state->discogs_provider_selected?1:0;
                SendDlgItemMessageW(dialog,IDC_METADATA_ONLINE_PROVIDER,
                    CB_SETCURSEL,original,0);
                return TRUE;
            }
            const bool had_online_route=state->online_raw_route_valid;
            invalidate_online_request(*state);
            if(had_online_route) {
                try { update_table(*state); }
                catch (...) { mark_stale_workspace(*state); throw; }
            }
            const auto selected_provider=SendDlgItemMessageW(
                dialog,IDC_METADATA_ONLINE_PROVIDER,CB_GETCURSEL,0,0);
            const bool was_beatport=state->beatport_offline_selected;
            state->discogs_provider_selected=selected_provider==1;
            state->beatport_offline_selected=selected_provider==2;
            update_workspace_search_tooltip(*state);
            const auto query_transition=djmeta::provider_query_transition(
                was_beatport,state->beatport_offline_selected);
            if(query_transition!=djmeta::ProviderQueryTransition::Preserve) {
                // Beatport URL may be valid but belongs to another provider.
                // Clear it before suggesting local TITLE/ALBUM on return.
                SetDlgItemTextW(dialog,IDC_METADATA_MB_QUERY,L"");
                state->auto_search_text.clear();
                state->auto_search_track=state->selected_track_index;
            }
            SendDlgItemMessageW(dialog,IDC_METADATA_MB_QUERY,EM_SETCUEBANNER,
                FALSE,reinterpret_cast<LPARAM>(
                    state->beatport_offline_selected
                    ? L"Exact Beatport URL (or paste from clipboard)"
                    : state->discogs_provider_selected
                        ? L"Title or Discogs release/master URL"
                        : L"TITLE, album: NAME or MusicBrainz URL"));
            if(!state->discogs_provider_selected)
                SetDlgItemTextW(dialog,IDC_METADATA_DISCOGS_TOKEN,L"");
            state->musicbrainz_live_view=false;
            state->musicbrainz_release_loaded=false;
            state->discogs_live_view=false;
            state->discogs_results.clear();
            state->discogs_master_id=0;
            state->discogs_master_page=state->discogs_master_pages=0;
            state->discogs_direct_edition.reset();
            state->online_physical_edition.reset();
            state->online_field_snapshot.reset();
            state->online_field_preview.reset();
            state->online_included_fields.clear();
            state->online_date_targets.clear();
            state->online_raw_target_observation.reset();
            state->online_edition_source=(std::numeric_limits<std::size_t>::max)();
            state->musicbrainz_results.clear();
            state->musicbrainz_detail_groups.clear();
            state->candidate_rows.clear();
            state->search_plan_identity.clear();
            state->search_attempt_index=0;
            state->musicbrainz_has_published_attempt=false;
            state->search_attempt_notice.clear();
            update_live_provider_controls(*state);
            update_metadata_table(*state);
            if(query_transition==djmeta::ProviderQueryTransition::ClearAndSuggest)
                prefill_musicbrainz_query(*state); // no network until explicit Search
            if(state->beatport_offline_selected)
                SetDlgItemTextW(dialog,IDC_BATCH_HINT,
                    native_workspace_display_hint(state->stale,
                        L"Beatport offline: copy a public page's JSON-LD, "
                        L"authorized track-detail JSON "
                        L"(@beatport-track-json), complete edition+tracks JSON "
                        L"or explicit @beatport-track-facts, or use the "
                        L"@crates-public-track public-page helper, then Import clipboard. "
                        L"Alternatively enter ONE public track URL and click "
                        L"Load Beatport URL. Catalog API access remains separate."));
            return TRUE;
        }
        if (id == IDCANCEL) {
            // ESC/Cancel follows the same modeless close lifecycle as the
            // caption X. Never join a live WinHTTP worker on the UI thread.
            SendMessageW(dialog,WM_CLOSE,0,0);
            return TRUE;
        }
        if (id == IDC_METADATA_GENERATE_CUE && HIWORD(wp) == BN_CLICKED) {
            // Expected admission failures are normal read-only UI states,
            // not modal errors. In particular a queued/forged BN_CLICKED
            // on a disabled button must never open a nested message loop.
            const auto deny_entry=[dialog](const std::wstring& reason) {
                EnableWindow(GetDlgItem(dialog,IDC_METADATA_GENERATE_CUE),FALSE);
                SetDlgItemTextW(dialog,IDC_BATCH_HINT,reason.c_str());
            };
            std::vector<std::size_t> source_ids;
            try { source_ids=marked_precision_cue_sources(*state); }
            catch(const std::invalid_argument& error) {
                deny_entry(L"BLOCKED: "+from_utf8(error.what()));
                return TRUE;
            }
            metadb_handle_list selected;
            for(const auto source:source_ids)
                selected.add_item(state->entries[source].handle);
            // The one parent check first audits the joint plan, then probes
            // each marked physical MP3 exactly once for this invocation.
            // Bind the owner and generation before any SDK operation.
            const auto owner=reinterpret_cast<LONG_PTR>(state);
            const auto generation=state->workspace_generation;
            const auto get_live=[dialog,owner,generation]() -> const PreviewState* {
                if(!IsWindow(dialog) || g_workspace!=dialog || g_workspace_generation!=generation ||
                   GetWindowLongPtrW(dialog,GWLP_USERDATA)!=owner) return nullptr;
                return reinterpret_cast<const PreviewState*>(owner);
            };
            auto check_review = [get_live,source_ids,selected]() -> std::wstring {
                return precision_cue_review_callback_blocker([&]() -> std::wstring {
                const auto* live=get_live();
                if(!live || live->stale || live->refreshing)
                    return L"BLOCKED: source snapshot stale; refresh.";
                const NativeWorkflowAuditFence fence(*live);
                const auto decision=current_unified_preview_decision(*live,source_ids.size());
                if(!decision.preview_allowed) return decision.reason;
                if(!fence.current()) return kPrecisionParentChangedDuringValidation;
                const auto selection_blocker=precision_cue_marked_identity_blocker(
                    *live,source_ids,selected);
                if(!selection_blocker.empty()) return selection_blocker;
                if(!fence.current()) return kPrecisionParentChangedDuringValidation;
                std::vector<PreviewEntry> captured;
                captured.reserve(source_ids.size());
                for(const auto source:source_ids) captured.push_back(live->entries.at(source));
                for(const auto& entry:captured) {
                    // Owned input survives a reentrant SDK callback. Never
                    // retain a reference into a possibly replaced live vector.
                    const auto blocker=precision_cue_validate_captured_source(
                        fence,entry,[&] { verify_snapshot(entry); },
                        [&] { return probe_host_file_readonly(entry.input.source_path); });
                    if(!blocker.empty()) return blocker;
                    live=get_live();
                    if(!live || !fence.current())
                        return kPrecisionParentChangedDuringValidation;
                }
                const auto final_selection=precision_cue_marked_identity_blocker(
                    *live,source_ids,selected);
                if(!final_selection.empty()) return final_selection;
                for(std::size_t i=0;i<captured.size();++i) {
                    const auto& current=live->entries.at(source_ids[i]);
                    const auto& before=captured[i];
                    if(current.input_fingerprint!=before.input_fingerprint ||
                       current.input.source_path!=before.input.source_path ||
                       current.observed_physical_key!=before.observed_physical_key ||
                       current.observed_source_guard!=before.observed_source_guard)
                        return L"BLOCKED: selected MP3 evidence changed during validation; reopen Precision CUE.";
                }
                const auto final_decision=current_unified_preview_decision(*live,source_ids.size());
                if(!fence.current()) return kPrecisionParentChangedDuringValidation;
                return final_decision.preview_allowed?std::wstring{}:final_decision.reason;
                });
            };
            const auto blocker=precision_cue_review_callback_blocker(check_review);
            try { require_precision_cue_entry_review(blocker); }
            catch(const std::invalid_argument&) {
                if(get_live()) deny_entry(blocker);
                return TRUE;
            }
            if(!get_live()) return TRUE;
            auto preview_notice=make_precision_history_recorder(dialog,source_ids,check_review);
            open_studio_precision_cue_generator(dialog,selected,std::move(check_review),
                                               std::move(preview_notice),source_ids);
            if(get_live()) show_precision_page(*state);
            return TRUE;
        }
        if (id == IDC_BATCH_REFRESH && HIWORD(wp) == BN_CLICKED) {
            refresh_workspace_snapshot(*state);
            return TRUE;
        }
        if (id == IDC_BATCH_HELP && HIWORD(wp) == BN_CLICKED) {
            run_owned_receipt_modal(*state,[&] { show_workspace_help(dialog); return IDOK; });
            return TRUE;
        }
        if(id==IDC_ONLINE_DATE_TARGET && HIWORD(wp)==CBN_SELCHANGE) {
            const auto choice=static_cast<int>(SendDlgItemMessageW(
                dialog,IDC_ONLINE_DATE_TARGET,CB_GETCURSEL,0,0));
            store_online_date_target_preference(choice);
            SetDlgItemTextW(dialog,IDC_ONLINE_INCLUDE_FIELDS,
                choice==6 || choice==7
                  ? L"Preview both dates" : L"Include fields (preview)");
            if(choice==6 || choice==7)
                SetDlgItemTextW(dialog,IDC_BATCH_HINT,
                    native_workspace_display_hint(state->stale,
                        choice==6
                          ? L"Dual date preview: master year -> ORIGINALDATE; "
                            L"exact edition date -> RELEASEDATE. "
                            L"Click Preview both dates (nothing is written)."
                          : L"Dual date preview: master year -> DATE; "
                            L"exact edition date -> RELEASEDATE. "
                            L"Click Preview both dates (nothing is written)."));
            return TRUE;
        }
        if ((id==IDC_ONLINE_INCLUDE_FIELDS || id==IDC_ONLINE_IGNORE_FIELDS ||
             id==IDC_ONLINE_RESET_FIELDS) && HIWORD(wp)==BN_CLICKED) {
            change_online_field_preview(*state,id);
            return TRUE;
        }
        if(id==kManualCompareAddCommand ||
           (id==IDC_METADATA_MB_LOAD_RELEASE && HIWORD(wp)==BN_CLICKED &&
            pasted_comparison_group_view(*state))) {
            try {
            // No provider lookup, approval, or physical staging: add a
            // separately pasted candidate to the currently selected group.
            // Prepare and verify every row before replacing the projection.
            if(!manual_source_comparison_can_add(*state))
                throw std::invalid_argument("Select the current pasted physical source group first.");
            const NativeWorkflowAuditFence fence(*state);
            fence.require_current();
            const auto source=state->selected_track_index;
            const auto entry=state->entries.at(source);
            const auto prior=state->musicbrainz_detail_groups[0];
            const auto text=read_manual_clipboard_text(dialog);
            verify_snapshot(entry);
            fence.require_current();
            verify_rules_snapshot(state->captured_rules);
            fence.require_current();
            if(entry.handle->get_subsong_index()!=0 || is_external_cue_locator(entry.input.source_path))
                throw std::invalid_argument("Additional sources require a qualified physical audio file.");
            const auto info=entry.handle->get_info_ref();
            const auto original=metadata_from_file_info(info->info());
            fence.require_current();
            auto combined=djmeta::online::append_manual_physical_source(original,prior,text);
            verify_snapshot(entry);
            fence.require_current();
            const auto observed=probe_host_file_readonly(entry.input.source_path);
            fence.require_current();
            if(observed.state!=HostFileState::ExistingFile ||
               observed.host_physical_key!=entry.observed_physical_key ||
               observed.source_guard!=entry.observed_source_guard)
                throw std::invalid_argument("Physical source changed; refresh the comparison.");
            if(!manual_source_comparison_can_add(*state) || state->selected_track_index!=source ||
               state->entries[source].handle!=entry.handle ||
               state->entries[source].input_fingerprint!=entry.input_fingerprint ||
               state->musicbrainz_detail_groups[0].size()!=prior.size() ||
               !std::equal(prior.begin(),prior.end(),state->musicbrainz_detail_groups[0].begin(),
                   djmeta::online::same_online_field_review_row))
                throw std::invalid_argument("Pasted comparison changed; retry.");
            auto summary=state->candidate_rows[0];
            summary.field="Pasted source comparison (unverified)";
            summary.candidate.field="MULTI_SOURCE_COMPARISON";
            summary.candidate.provider="pasted sources";
            summary.candidate.source_id.clear();
            summary.candidate.values.clear();
            summary.original_values.clear();
            summary.state=djmeta::online::FieldReviewState::Unchanged;
            std::set<std::string> providers;
            for(const auto& row:combined) {
                providers.insert(row.candidate.provider);
                if(row.state==djmeta::online::FieldReviewState::Blocked)
                    summary.state=djmeta::online::FieldReviewState::Blocked;
                else if(row.state==djmeta::online::FieldReviewState::NeedsReview &&
                        summary.state!=djmeta::online::FieldReviewState::Blocked)
                    summary.state=djmeta::online::FieldReviewState::NeedsReview;
            }
            auto notice=std::to_wstring(providers.size())+
                L" pasted sources compared (UNVERIFIED). Agree/differ refers to exact values, not identity. "
                L"Add pasted source compares another provider; Import clipboard starts over. No writes.";
            // One publication, same physical original group, no approval.
            // No plan/modal or pending provider job exists at this boundary.
            invalidate_online_request(*state);
            ++state->workflow_revision;
            state->candidate_rows[0]=std::move(summary);
            state->musicbrainz_detail_groups[0]=std::move(combined);
            state->search_attempt_notice=std::move(notice);
            update_metadata_table(*state);
            } catch(const std::exception& error) {
                if(!state->retired && IsWindow(dialog) &&
                   g_workspace==dialog &&
                   GetWindowLongPtrW(dialog,GWLP_USERDATA)==reinterpret_cast<LONG_PTR>(state)) {
                    const auto hint=L"Add pasted source blocked: "+from_utf8(error.what());
                    SetDlgItemTextW(dialog,IDC_BATCH_HINT,hint.c_str());
                }
            }
            return TRUE;
        }
        if(id==41411u) {
            // Explicit clipboard action, with a fresh immutable source probe.
            // The current selected candidate/field identities are checked
            // before constructing anything; no provider request or SDK writer.
            revalidate_workspace(*state);
            if(state->retired) return TRUE;
            const auto selected_group=native_online_selected_candidate_index(
                state->metadata_list,state->candidate_view_order,
                state->candidate_rows.size());
            const std::size_t group=selected_group.value_or(
                state->musicbrainz_detail_groups.size());
            const int field_count=ListView_GetSelectedCount(state->musicbrainz_details);
            if(!native_evidence_receipt_allowed(
                  state->show_candidate,state->musicbrainz_live_view,
                  state->candidate_source_index==state->selected_track_index &&
                  state->selected_track_index<state->entries.size(),
                  state->stale,state->refreshing,
                  state->musicbrainz_request || state->discogs_request ||
                  state->beatport_public_request,
                  ListView_GetSelectedCount(state->metadata_list),field_count,
                  group,state->musicbrainz_detail_groups.size()))
                throw std::invalid_argument(
                    "Select one current provider result and 1-128 evidence fields.");
            const auto& rows=state->musicbrainz_detail_groups[group];
            std::vector<NativeFieldEvidenceReceiptRow> receipt_rows;
            receipt_rows.reserve(static_cast<std::size_t>(field_count));
            int selected=-1;
            while((selected=ListView_GetNextItem(
                       state->musicbrainz_details,selected,LVNI_SELECTED))>=0) {
                const auto original=native_evidence_source_row(
                    state->musicbrainz_details,selected,rows.size());
                if(!original)
                    throw std::invalid_argument(
                        "Selected field is outside the current displayed evidence.");
                const auto& item=rows[*original];
                const bool local=djmeta::online::is_local_physical_original(item);
                const bool cue=djmeta::online::is_local_cue_inventory(item);
                NativeFieldEvidenceReceiptRow field;
                field.field=from_utf8(item.field);
                field.origin=cue?from_utf8(item.candidate.provider):
                    from_utf8(djmeta::online::online_evidence_origin_label(item));
                field.source_id=local?L"(local physical tag; no provider ID)":
                    from_utf8(item.candidate.source_id);
                field.scope=local?L"original physical audio metadata":
                    cue?L"original CUE carrier inventory":
                    from_utf8(djmeta::online::online_evidence_scope_label(
                        item.candidate.scope));
                field.date_meaning=from_utf8(
                    djmeta::online::online_evidence_date_label(
                        item.candidate.date_meaning));
                field.reason=from_utf8(item.reason);
                wchar_t status[512]{};
                ListView_GetItemText(state->musicbrainz_details,selected,3,status,512);
                field.status=status;
                for(const auto& value:item.original_values)
                    field.original_values.push_back(from_utf8(value));
                if(!local && !cue)
                    for(const auto& value:item.candidate.values)
                        field.evidence_values.push_back(from_utf8(value));
                receipt_rows.push_back(std::move(field));
            }
            const auto receipt=native_render_evidence_receipt(
                state->selected_track_index,receipt_rows);
            if(!receipt)
                throw std::invalid_argument("Evidence receipt invalid or too large.");
            native_copy_audit_text_to_clipboard(dialog,*receipt);
            SetDlgItemTextW(dialog,IDC_BATCH_HINT,
                L"Selected exact-source field evidence copied with provenance, "
                L"status and ordered multivalues. Read-only; nothing written.");
            return TRUE;
        }
        if(id==41410u) {
            // Explicitly selected, immutable provider edition evidence only.
            // This command shows a pre/post value in memory; no Save/Apply.
            if(!state->show_candidate || !state->musicbrainz_release_loaded ||
               !state->cue_postimage_snapshot ||
               state->cue_postimage_source!=state->selected_track_index ||
               state->candidate_source_index!=state->selected_track_index ||
               state->cue_postimage_discogs!=state->discogs_live_view ||
               state->selected_track_index>=state->entries.size() ||
               state->discogs_request || state->musicbrainz_request ||
               state->beatport_public_request || state->stale)
                throw std::invalid_argument(
                    "No verified current CUE edition is available for a value preview.");
            const int selected_count=ListView_GetSelectedCount(
                state->musicbrainz_details);
            if(selected_count<=0 || selected_count>512)
                throw std::invalid_argument(
                    "Select up to 512 CUE fields in the lower detail pane.");
            const auto group=native_online_selected_candidate_index(
                state->metadata_list,state->candidate_view_order,
                state->candidate_rows.size());
            if(!group || *group>=state->musicbrainz_detail_groups.size())
                throw std::invalid_argument(
                    "CUE detail group or native selection expired.");
            const auto& displayed=state->musicbrainz_detail_groups[*group];
            std::vector<std::size_t> selected_display_rows;
            int chosen=-1;
            while((chosen=ListView_GetNextItem(
                       state->musicbrainz_details,chosen,LVNI_SELECTED))>=0) {
                const auto original=native_evidence_source_row(
                    state->musicbrainz_details,chosen,displayed.size());
                if(!original) throw std::invalid_argument(
                    "CUE field selection no longer identifies original evidence.");
                selected_display_rows.push_back(*original);
            }
            const auto selected_indices=
                djmeta::online::resolve_cue_detail_selection(
                    *state->cue_postimage_snapshot,displayed,selected_display_rows);
            const auto& entry=state->entries[state->selected_track_index];
            verify_snapshot(entry);
            verify_rules_snapshot(state->captured_rules);
            const auto source=read_cue_raw_on_demand(
                entry.handle,entry.input.source_path);
            if(source.carrier!=state->cue_postimage_snapshot->carrier)
                throw std::runtime_error("CUE carrier changed; refresh release.");
            const auto proposal=djmeta::online::preview_selected_cue_review_postimage(
                *state->cue_postimage_snapshot,source.raw_text,selected_indices);
            if(!proposal.eligible)
                throw std::runtime_error("CUE preview refused: "+proposal.rejection);
            // Only a qualified physical subsong-0 source may construct a
            // detached SDK CUESHEET postimage. Virtual tracks still receive
            // read-only comparison; they NEVER become physical writers.
            if(source.carrier==djmeta::CueCarrierKind::EmbeddedText &&
               state->cue_postimage_snapshot->verified_edition &&
               entry.input.physical_source_qualified &&
               entry.handle->get_subsong_index()==0) {
                const auto observed=probe_host_file_readonly(entry.input.source_path);
                if(observed.state!=HostFileState::ExistingFile ||
                   observed.host_physical_key!=entry.observed_physical_key ||
                   observed.source_guard!=entry.observed_source_guard)
                    throw std::runtime_error(
                        "Embedded CUE physical source changed during SDK review.");
                const auto tag_info=entry.handle->get_info_ref();
                const auto tags=metadata_from_file_info(tag_info->info());
                const djmeta::PhysicalTagSourceSnapshot physical{
                    true,false,observed.host_physical_key,
                    observed.source_guard,tags};
                file_info_impl detached;
                const auto sdk=djmeta::online::project_embedded_cue_into_physical_sdk(
                    tag_info->info(),detached,physical,
                    observed.host_physical_key,observed.source_guard,
                    *state->cue_postimage_snapshot,selected_indices,proposal,
                    [](const file_info& value) {
                        return metadata_from_file_info(value);
                    });
                if(sdk.status==djmeta::online::EmbeddedCueSdkStatus::Blocked ||
                   (sdk.status==djmeta::online::EmbeddedCueSdkStatus::Detached)!=
                      proposal.changed)
                    throw std::runtime_error(
                        "Embedded CUE SDK postimage refused: "+sdk.rejection);
                if(proposal.changed && !file_info::g_is_info_equal(
                        tag_info->info(),detached))
                    throw std::runtime_error(
                        "Embedded CUE SDK postimage altered technical metadata.");
            }
            // Render all selected CUE fields together in the existing
            // modeless comparison grid, without a truncated modal popup.
            ++state->workflow_revision;
            state->cue_value_preview=proposal;
            state->cue_value_preview_indices=selected_indices;
            update_online_field_preview_controls(*state);
            std::size_t changed=0;
            for(auto idx:selected_indices)
                if(state->cue_postimage_snapshot->rows[idx].reviewed.state==
                   djmeta::online::FieldReviewState::NeedsReview)
                    ++changed;
            refresh_musicbrainz_detail_rows(*state);
            for(int visible=0;
                visible<ListView_GetItemCount(state->musicbrainz_details);++visible) {
                const auto original=native_evidence_source_row(
                    state->musicbrainz_details,visible,displayed.size());
                if(original && std::find(selected_display_rows.begin(),
                       selected_display_rows.end(),*original)!=
                       selected_display_rows.end())
                    ListView_SetItemState(state->musicbrainz_details,
                        visible,LVIS_SELECTED,LVIS_SELECTED);
            }
            const std::wstring cue_preview_notice=L"CUE preview: "+
                std::to_wstring(selected_indices.size())+L" selected; "+
                std::to_wstring(changed)+L" proposed changes; "+
                std::to_wstring(selected_indices.size()-changed)+
                L" no-ops. See every field in the table. Read-only; no writes.";
            SetDlgItemTextW(dialog,IDC_BATCH_HINT,cue_preview_notice.c_str());
            return TRUE;
        }
        if (check_scope!=NativeWorkspaceCheckScope::None) {
            // Provider lookup, release load and CUE inspection check the
            // selected source. Batch approval and Apply check every source.
            revalidate_workspace(*state,
                check_scope==NativeWorkspaceCheckScope::FullBatch);
            if(state->retired) return TRUE;
            if (state->stale) return TRUE;
        }
        if(id==IDC_METADATA_DISCOGS_NEXT_PAGE && HIWORD(wp)==BN_CLICKED) {
            if(state->beatport_offline_selected)
                open_crates_for_selected_physical_track(dialog,*state);
            else if(!state->discogs_provider_selected) {
                // Explicit page navigation of the currently published
                // exact source/query/strategy; no automatic HTTP fan-out.
                if(state->stale || state->refreshing ||
                   !state->show_candidate || !state->musicbrainz_live_view ||
                   state->discogs_live_view || state->musicbrainz_release_loaded ||
                   state->selected_track_index!=state->candidate_source_index ||
                   state->musicbrainz_request || state->discogs_request ||
                   !state->musicbrainz_more_pages ||
                   state->musicbrainz_result_page==0 ||
                   state->musicbrainz_result_page>=
                       djmeta::online::musicbrainz::max_search_page ||
                   state->search_plan_identity!=state->musicbrainz_page_identity ||
                   state->search_attempt_index!=
                       state->musicbrainz_published_attempt_index ||
                   state->musicbrainz_results.size()>
                       djmeta::online::musicbrainz::max_search_candidates*7)
                    throw std::invalid_argument(
                        "No qualified MusicBrainz results page remains.");
                const auto next=state->musicbrainz_result_page+1;
                const auto path=djmeta::online::musicbrainz::musicbrainz_search_page_path(
                    state->musicbrainz_page_one_path,next);
                auto& entry=state->entries.at(state->selected_track_index);
                verify_online_source_snapshot(*state,entry);
                verify_rules_snapshot(state->captured_rules);
                if(state->musicbrainz_page_cue_mode &&
                   read_cue_raw_on_demand(entry.handle,entry.input.source_path)
                       .raw_text!=state->musicbrainz_page_cue_before)
                    throw std::runtime_error("CUE changed before next page.");
                PendingMusicBrainzContext request;
                request.operation=PendingMusicBrainzContext::Kind::Search;
                request.source_index=state->selected_track_index;
                request.kind=state->musicbrainz_kind;
                request.cue_mode=state->musicbrainz_page_cue_mode;
                request.cue_before=state->musicbrainz_page_cue_before;
                request.local_title=state->musicbrainz_original_title;
                request.local_artist=state->musicbrainz_original_artist;
                request.originals=state->musicbrainz_page_originals;
                request.strategy=state->musicbrainz_page_strategy;
                request.plan_identity=state->musicbrainz_page_identity;
                request.attempt_index=state->musicbrainz_published_attempt_index;
                request.total=state->musicbrainz_page_attempt_total;
                request.page=next;
                request.page_one_path=state->musicbrainz_page_one_path;
                SetDlgItemTextW(dialog,IDC_BATCH_HINT,
                    (L"Loading MusicBrainz page "+std::to_wstring(next)+
                     L" (read-only)...").c_str());
                begin_musicbrainz_network(dialog,*state,path,std::move(request));
            } else
                perform_discogs_next_page(dialog,*state);
            return TRUE;
        }
        if (id == IDC_METADATA_MB_SEARCH && HIWORD(wp) == BN_CLICKED) {
            // Cancel the pending request on the same native Search button.
            // Invalidate ONLY the network response epoch, preserving every
            // existing local/online review and CUE/naming what-if postimage.
            // Completion joins the stopped worker asynchronously.
            const bool pending=state->musicbrainz_request ||
                state->discogs_request || state->beatport_public_request;
            if(pending) {
                if(state->online_user_cancel_requested) return TRUE;
                state->online_context_version.invalidate();
                state->online_user_cancel_requested=true;
                if(state->musicbrainz_request)
                    request_readonly_network_stop(*state->musicbrainz_request);
                if(state->discogs_request)
                    request_readonly_network_stop(*state->discogs_request);
                if(state->beatport_public_request)
                    request_readonly_network_stop(*state->beatport_public_request);
                update_live_provider_controls(*state);
                SetDlgItemTextW(dialog,IDC_BATCH_HINT,
                    L"Cancelling read-only provider lookup. Existing comparisons "
                    L"and review decisions remain intact.");
                return TRUE;
            }
            if(!state->online_included_fields.empty())
                throw std::runtime_error(
                    "Reset included Discogs fields before starting another search. "
                    "The selected field choices remain intact.");
            if(state->beatport_offline_selected) {
                // Crates hand-off can place one exact track URL on clipboard.
                // Read clipboard ONLY after this explicit click, and ONLY when
                // the URL box is empty. Refuse anything other than an exact
                // public Beatport HTTPS track path before network dispatch.
                if(read_control(dialog,IDC_METADATA_MB_QUERY).empty()) {
                    const auto pasted=read_manual_clipboard_text(dialog);
                    const auto qualified=
                        djmeta::online::qualify_beatport_public_track_url(pasted);
                    SetDlgItemTextW(dialog,IDC_METADATA_MB_QUERY,
                        from_utf8(qualified.canonical_url).c_str());
                }
                perform_beatport_public_page_lookup(dialog,*state);
                return TRUE;
            }
            if(state->musicbrainz_request || state->discogs_request ||
               state->beatport_public_request)
                throw std::runtime_error("Wait for the current provider lookup.");
            if(state->discogs_provider_selected) {
                perform_discogs_search(dialog,*state);
                return TRUE;
            }
            if (!state->show_candidate ||
                state->selected_track_index >= state->entries.size())
                throw std::invalid_argument("Select a physical audio or CUE source first.");
            const auto& entry=state->entries[state->selected_track_index];
            verify_snapshot(entry);
            verify_rules_snapshot(state->captured_rules);

            const bool cue_mode=is_external_cue_locator(entry.input.source_path) ||
                (state->candidate_source_index==state->selected_track_index &&
                 (state->cue_inspection_mode ||
                  state->cue_candidate_comparison_mode ||
                  (state->musicbrainz_live_view &&
                   state->musicbrainz_kind==
                     djmeta::online::musicbrainz::SearchKind::Release &&
                   state->musicbrainz_page_cue_mode)));
            std::string local_title, local_artist, local_isrc, local_barcode, cue_before;
            djmeta::MetadataDocument original_tags;
            // An explicit "album:" request is a RELEASE search even for a
            // physical song; ordinary physical searches stay RECORDING-only.
            const auto entered=to_utf8(read_control(dialog,IDC_METADATA_MB_QUERY));
            const auto album_term=cue_mode
                ? std::optional<std::string>{}
                : djmeta::online::musicbrainz::explicit_physical_album_term(entered);
            const auto kind=(cue_mode || album_term)
                ? djmeta::online::musicbrainz::SearchKind::Release
                : djmeta::online::musicbrainz::SearchKind::Recording;
            if (cue_mode) {
                const auto raw=read_cue_raw_on_demand(
                    entry.handle,entry.input.source_path);
                const auto inventory=djmeta::inspect_cue_metadata(
                    raw.raw_text,raw.carrier);
                if (inventory.status!=djmeta::CueSyntaxStatus::Parsed)
                    throw std::invalid_argument(
                        "This CUE must have a qualified track inventory to search.");
                local_title=unique_cue_album_value(inventory,"TITLE");
                local_artist=unique_cue_album_value(inventory,"PERFORMER");
                try { local_barcode=unique_cue_album_value(inventory,"CATALOG"); }
                catch (const std::invalid_argument&) {} // ambiguous barcode is excluded
                cue_before=raw.raw_text;
            } else {
                if (!entry.input.physical_source_qualified)
                    throw std::invalid_argument(
                        "Online search requires a uniquely qualified physical file "
                        "or a CUE previously selected with Inspect CUE.");
                const auto info=entry.handle->get_info_ref();
                original_tags=metadata_from_file_info(info->info());
                local_title=unique_metadata_value(original_tags,"TITLE");
                local_artist=unique_metadata_value(original_tags,"ARTIST");
                try {local_isrc=unique_metadata_value(original_tags,"ISRC");}
                catch (const std::invalid_argument&) {} // ambiguous ISRC is excluded
            }
            if(!cue_mode && kind==djmeta::online::musicbrainz::SearchKind::Release) {
                try {
                    const auto album_artist=unique_metadata_value(
                        original_tags,"ALBUM ARTIST");
                    if(!album_artist.empty()) local_artist=album_artist;
                } catch(const std::invalid_argument&) {
                    local_artist.clear(); // ambiguous album artist is not search evidence
                }
            }
            const auto exact_url=
                djmeta::online::musicbrainz::parse_exact_entity_url(entered);
            if(exact_url) {
                if(exact_url->kind!=kind &&
                   !( !cue_mode &&
                      exact_url->kind==
                          djmeta::online::musicbrainz::SearchKind::Release))
                    throw std::invalid_argument(
                        kind==djmeta::online::musicbrainz::SearchKind::Release
                            ? "This CUE needs an exact MusicBrainz RELEASE URL, not a recording URL."
                            : "Use an exact recording/release URL or type album: before an album title.");
                // One explicit gesture, no Lucene fallback or synthetic hit.
                // Rebuild the official fixed-host route from the verified ID.
                state->search_plan_identity.clear();
                state->search_attempt_index=0;
                state->musicbrainz_has_published_attempt=false;
                PendingMusicBrainzContext request;
                request.source_index=state->selected_track_index;
                request.kind=exact_url->kind;
                request.cue_mode=cue_mode;
                request.cue_before=std::move(cue_before);
                request.originals=std::move(original_tags);
                request.local_title=std::move(local_title);
                request.local_artist=std::move(local_artist);
                request.strategy=exact_url->kind==
                    djmeta::online::musicbrainz::SearchKind::Release
                    ? "Exact release URL" : "Exact recording URL";
                request.total=1;
                std::string route;
                if(exact_url->kind==djmeta::online::musicbrainz::SearchKind::Release) {
                    request.operation=PendingMusicBrainzContext::Kind::Release;
                    request.direct_release=true;
                    request.release_mbid=exact_url->mbid;
                    route=djmeta::online::musicbrainz::make_release_lookup_path(
                        exact_url->mbid);
                } else {
                    request.operation=PendingMusicBrainzContext::Kind::Search;
                    request.exact_recording_mbid=exact_url->mbid;
                    route=djmeta::online::musicbrainz::
                        make_exact_recording_search_path(exact_url->mbid);
                }
                SetDlgItemTextW(dialog,IDC_BATCH_HINT,
                    L"Inspecting exact MusicBrainz identity (official HTTPS, read-only)...");
                begin_musicbrainz_network(dialog,*state,std::move(route),
                                          std::move(request));
                return TRUE;
            }
            const bool suggested_query = entered.empty() ||
                (state->auto_search_track == state->selected_track_index &&
                 entered == to_utf8(state->auto_search_text));
            const std::string term=album_term
                ? *album_term : entered.empty()?local_title:entered;
            const bool identifier_only=suggested_query &&
                (kind==djmeta::online::musicbrainz::SearchKind::Recording
                    ? djmeta::online::musicbrainz::valid_search_isrc(local_isrc)
                    : djmeta::online::musicbrainz::valid_release_search_barcode(
                          local_barcode));
            if (term.empty() && !identifier_only)
                throw std::invalid_argument(
                    "No TITLE is available. Enter a title/album or provide a valid "
                    "physical ISRC or global CUE CATALOG barcode.");
            // One explicit request per activation; never silently loop through
            // an unbounded provider search or block foobar on multiple retries.
            // A zero-result next click broadens to the next visible strategy.
            // For CUE we search the qualified release, not a virtual subtrack.
            using namespace djmeta::online::musicbrainz;
            std::string path;
            std::string strategy;
            std::size_t strategy_count=1;
            if (kind==SearchKind::Recording) {
                const auto plan=recording_search_plan(
                    term,local_artist,
                    suggested_query?local_isrc:std::string{});
                const auto identity=std::string("recording|")+
                    entry.input.source_path+"|"+
                    std::to_string(state->selected_track_index)+"|"+
                    term+"|"+local_artist+"|"+
                    (suggested_query?local_isrc:"");
                if(identity!=state->search_plan_identity) {
                    state->search_attempt_index=0;
                    state->search_plan_identity=identity;
                    state->musicbrainz_has_published_attempt=false;
                } else {
                    state->search_attempt_index=next_clicked_search_attempt(
                        state->musicbrainz_published_attempt_index,plan.attempts.size(),
                        state->musicbrainz_has_published_attempt &&
                        state->musicbrainz_live_view &&
                        state->musicbrainz_kind==kind &&
                        state->candidate_source_index==state->selected_track_index);
                }
                state->search_plan=plan;
                const auto& attempt=plan.attempts.at(state->search_attempt_index);
                path=attempt.path;
                strategy=attempt.label;
                strategy_count=plan.attempts.size();
            } else {
                const auto release_attempts=release_search_plan(
                    term,local_artist,
                    suggested_query?local_barcode:std::string{});
                const auto identity=std::string("release|")+
                    entry.input.source_path+"|"+
                    std::to_string(state->selected_track_index)+"|"+
                    term+"|"+local_artist+"|"+
                    (suggested_query?local_barcode:"");
                if(identity!=state->search_plan_identity) {
                    state->search_attempt_index=0;
                    state->search_plan_identity=identity;
                    state->musicbrainz_has_published_attempt=false;
                } else {
                    state->search_attempt_index=next_clicked_search_attempt(
                        state->musicbrainz_published_attempt_index,release_attempts.size(),
                        state->musicbrainz_has_published_attempt &&
                        state->musicbrainz_live_view &&
                        state->musicbrainz_kind==kind &&
                        state->candidate_source_index==state->selected_track_index);
                }
                const auto& attempt=release_attempts.at(
                    state->search_attempt_index);
                path=attempt.path;
                strategy=attempt.label;
                strategy_count=release_attempts.size();
            }
            const std::wstring status=std::wstring(L"Searching MusicBrainz (read-only): ")+
                from_utf8(strategy)+L" ["+
                std::to_wstring(state->search_attempt_index+1)+L"/"+
                std::to_wstring(strategy_count)+L"]...";
            SetDlgItemTextW(dialog,IDC_BATCH_HINT,status.c_str());
            RedrawWindow(dialog,nullptr,nullptr,RDW_INVALIDATE|RDW_UPDATENOW);
            PendingMusicBrainzContext request;
            request.operation=PendingMusicBrainzContext::Kind::Search;
            request.source_index=state->selected_track_index;
            request.kind=kind;
            request.cue_mode=cue_mode;
            request.cue_before=std::move(cue_before);
            request.originals=std::move(original_tags);
            request.local_title=std::move(local_title);
            request.local_artist=std::move(local_artist);
            request.strategy=std::move(strategy);
            request.plan_identity=state->search_plan_identity;
            request.attempt_index=state->search_attempt_index;
            request.total=strategy_count;
            request.page_one_path=path;
            begin_musicbrainz_network(dialog,*state,std::move(path),
                                      std::move(request));
            return TRUE;
        }
        if (id == IDC_METADATA_MB_LOAD_RELEASE && HIWORD(wp)==BN_CLICKED) {
            if(state->musicbrainz_request || state->discogs_request)
                throw std::runtime_error("Wait for the current provider lookup.");
            if(state->discogs_live_view) {
                perform_discogs_load(dialog,*state);
                return TRUE;
            }
            if (!state->show_candidate || !state->musicbrainz_live_view ||
                state->musicbrainz_release_loaded ||
                state->musicbrainz_kind!=
                    djmeta::online::musicbrainz::SearchKind::Release ||
                state->candidate_source_index!=state->selected_track_index ||
                state->selected_track_index>=state->entries.size())
                throw std::invalid_argument(
                    "Search for a MusicBrainz release before loading its tracks.");
            const int selected=ListView_GetNextItem(
                state->metadata_list,-1,LVNI_SELECTED);
            if (ListView_GetSelectedCount(state->metadata_list)!=1 ||
                selected<0 ||
                static_cast<std::size_t>(selected)>=state->candidate_view_order.size())
                throw std::invalid_argument(
                    "Select exactly one release candidate in the right table.");
            const auto rowid=state->candidate_view_order[
                static_cast<std::size_t>(selected)];
            if(rowid>=state->candidate_rows.size())
                throw std::invalid_argument("Candidate selection expired.");
            if(!online_selected_release_verified(*state,selected))
                throw std::invalid_argument(
                    "Selected MusicBrainz row has a foreign or ambiguous release identity.");
            const auto mbid=state->candidate_rows[rowid].candidate.source_id;
            const auto matches=std::count_if(
                state->musicbrainz_results.begin(),state->musicbrainz_results.end(),
                [&mbid](const auto& result) {
                    return result.kind==djmeta::online::musicbrainz::SearchKind::Release &&
                           result.mbid==mbid;
                });
            if(matches!=1 || !djmeta::online::musicbrainz::valid_mbid(mbid))
                throw std::invalid_argument("Selected release was not verified by this search.");

            const auto& entry=state->entries[state->selected_track_index];
            verify_snapshot(entry);
            verify_rules_snapshot(state->captured_rules);
            const bool release_cue_mode=state->musicbrainz_page_cue_mode;
            std::string cue_before;
            if(release_cue_mode) {
                const auto raw=read_cue_raw_on_demand(
                    entry.handle,entry.input.source_path);
                const auto cue=djmeta::inspect_cue_metadata(
                    raw.raw_text,raw.carrier);
                if(cue.status!=djmeta::CueSyntaxStatus::Parsed)
                    throw std::invalid_argument(
                        "Selected CUE track inventory is unqualified.");
                cue_before=raw.raw_text;
            } else if(!entry.input.physical_source_qualified ||
                      entry.handle->get_subsong_index()!=0 ||
                      is_external_cue_locator(entry.input.source_path)) {
                throw std::invalid_argument(
                    "MusicBrainz physical release source is unqualified.");
            }
            SetDlgItemTextW(dialog,IDC_BATCH_HINT,
                L"Retrieving the selected MusicBrainz release tracklist (read-only)...");
            RedrawWindow(dialog,nullptr,nullptr,RDW_INVALIDATE|RDW_UPDATENOW);
            PendingMusicBrainzContext request;
            request.operation=PendingMusicBrainzContext::Kind::Release;
            request.source_index=state->selected_track_index;
            request.kind=djmeta::online::musicbrainz::SearchKind::Release;
            request.cue_mode=release_cue_mode;
            request.cue_before=std::move(cue_before);
            request.originals=state->musicbrainz_page_originals;
            request.release_mbid=mbid;
            request.selected_release_key={
                state->candidate_rows[rowid].candidate.provider,
                state->candidate_rows[rowid].candidate.source_id,
                state->candidate_rows[rowid].field};
            begin_musicbrainz_network(dialog,*state,
                djmeta::online::musicbrainz::make_release_lookup_path(mbid),
                std::move(request));
            return TRUE;
        }
        if (id == IDC_METADATA_INSPECT_CUE && HIWORD(wp) == BN_CLICKED) {
            if(state->cue_target_job) {
                state->cue_target_job->request_stop();
                SetDlgItemTextW(dialog,IDC_BATCH_HINT,kCueTargetCancellingHint);
                return TRUE;
            }
            if(g_cue_target_job)
                throw std::runtime_error("A retired CUE target inspection is still finishing.");
            if(!state->online_included_fields.empty())
                throw std::runtime_error(
                    "Reset included online fields before replacing this view with CUE evidence.");
            invalidate_online_request(*state);
            if (!state->show_candidate ||
                state->selected_track_index >= state->entries.size())
                throw std::invalid_argument("Select one audio/CUE source to inspect.");
            auto& entry = state->entries[state->selected_track_index];
            verify_snapshot(entry);
            verify_rules_snapshot(state->captured_rules);
            // Qualify the physical backing source solely as a READ-ONLY
            // snapshot guard for virtual audio tracks. Do not touch
            // physical_source_qualified, which governs actual file writes.
            if (entry.handle->get_subsong_index() != 0 &&
                !is_external_cue_locator(entry.input.source_path) &&
                entry.observed_source_guard.empty()) {
                const auto observation =
                    probe_host_file_readonly(entry.input.source_path);
                if (observation.state != HostFileState::ExistingFile ||
                    observation.host_physical_key.empty() ||
                    observation.source_guard.empty())
                    throw std::invalid_argument(
                        "Virtual embedded CUE has no qualified on-disk source.");
                entry.observed_physical_key = observation.host_physical_key;
                entry.observed_source_guard = observation.source_guard;
            }
            const auto raw = read_cue_raw_on_demand(entry.handle, entry.input.source_path);
            const auto inventory =
                djmeta::inspect_cue_metadata(raw.raw_text, raw.carrier);
            if (inventory.status == djmeta::CueSyntaxStatus::Invalid ||
                inventory.encoding == djmeta::CueTextEncoding::Unknown ||
                inventory.encoding == djmeta::CueTextEncoding::UnsupportedUtf16)
                throw std::invalid_argument(
                    "CUE syntax or encoding is not qualified for read-only inventory.");
            // Inspect CUE is deliberate read-only work. Offer its real album
            // TITLE as the next release search term without contacting MB.
            if (inventory.status == djmeta::CueSyntaxStatus::Parsed) {
                try {
                    const auto album=unique_cue_album_value(inventory,"TITLE");
                    if (!album.empty()) {
                        state->auto_search_text=from_utf8(album);
                        state->auto_search_track=state->selected_track_index;
                        SetDlgItemTextW(dialog,IDC_METADATA_MB_QUERY,
                                        state->auto_search_text.c_str());
                    }
                } catch (const std::exception&) {
                    // An ambiguous CUE title requires manual search text.
                }
            }
            // Shared source-only inventory for Inspect CUE and Discogs.
            auto fields=djmeta::online::cue_original_inventory_rows(inventory);
            if(is_external_cue_locator(entry.input.source_path)) {
                auto work=prepare_external_cue_target_work(*state,entry,inventory,std::move(fields),raw.raw_text);
                if(external_cue_target_work_needs_destination_io(work)) {
                    begin_external_cue_target_job(dialog,*state,std::move(work));
                } else {
                    const auto result=inspect_external_cue_target_work(work);
                    publish_cue_inventory(*state,finish_external_cue_target_work(*state,work,result));
                }
                return TRUE;
            }
            publish_cue_inventory(*state,std::move(fields));
            return TRUE;
        }
        if (id == IDC_METADATA_IMPORT_CANDIDATE && HIWORD(wp) == BN_CLICKED) {
            if(!state->online_included_fields.empty())
                throw std::runtime_error(
                    "Reset included online fields before replacing this view with clipboard evidence.");
            invalidate_online_request(*state);
            if (!state->show_candidate ||
                state->selected_track_index >= state->entries.size())
                throw std::invalid_argument("Select a track before importing a candidate.");
            const auto& entry = state->entries[state->selected_track_index];
            verify_snapshot(entry);
            verify_rules_snapshot(state->captured_rules);
            const bool compare_cue =
                (state->cue_inspection_mode || state->cue_candidate_comparison_mode) &&
                state->candidate_source_index == state->selected_track_index;
            const auto text = read_manual_clipboard_text(dialog);
            const bool beatport_user_json =
                djmeta::online::is_beatport_user_json_clipboard(text);
            const bool beatport_user_facts =
                djmeta::online::is_beatport_user_facts_clipboard(text);
            const bool beatport_user_release =
                djmeta::online::is_beatport_user_release_clipboard(text);
            const bool beatport_public_page =
                djmeta::online::is_beatport_public_page_clipboard(text);
            const bool crates_visible_track =
                djmeta::online::is_crates_public_track_clipboard(text);
            const bool crates_visible_release =
                djmeta::online::is_crates_public_release_clipboard(text);
            const bool beatport_user_track=
                beatport_user_json || beatport_user_facts || beatport_public_page;
            // Clipboard intake is explicitly user-triggered and self-describing.
            // Selecting Beatport for SEARCH must not block a qualified manual
            // @provider candidate already copied by the user. Parsing and all
            // physical/CUE snapshot, provenance and REVIEW guards still apply.
            const bool manual_declared_candidate=text.starts_with("@provider=");
            if(state->beatport_offline_selected &&
               !beatport_user_release && !beatport_user_track &&
               !crates_visible_track && !crates_visible_release &&
               !manual_declared_candidate)
                throw std::invalid_argument(
                     "Beatport + Crates mode requires @beatport-track-json, "
                    "@beatport-track-facts, @beatport-public-jsonld, "
                    "@crates-public-track, @crates-public-release, or both "
                    "@beatport-release-json and @beatport-tracks-json, or a "
                    "structured @provider manual candidate. Plain webpage text "
                    "cannot be treated as authorized API evidence.");
            std::optional<djmeta::online::ManualCandidate> user_candidate;
            std::optional<djmeta::online::ReleaseEdition> user_edition;
            if(beatport_user_release)
                user_edition=djmeta::online::parse_beatport_user_release_clipboard(text);
            else if(crates_visible_release)
                user_edition=djmeta::online::parse_crates_public_release_clipboard(text);
            else if(!beatport_user_track && !crates_visible_track)
                user_candidate=djmeta::online::parse_manual_candidate(text);
            std::vector<djmeta::online::FieldReviewRow> rows;
            if (compare_cue) {
                if(crates_visible_release)
                    throw std::invalid_argument(
                        "Crates visible edition has no independently qualified "
                        "CUE-to-release mapping. Compare selected physical tracks.");
                if(beatport_user_track || crates_visible_track)
                    throw std::invalid_argument(
                        "Single-track source import has no qualified CUE ordinal. "
                        "Use structured @cue_track_ordinal evidence instead.");
                // Dedicated CUE reader: exact external bytes or a qualified
                // physical subsong-0 CUESHEET. A generic virtual file_info
                // must never become the source or target of a CUE write.
                const auto raw =
                    read_cue_raw_on_demand(entry.handle, entry.input.source_path);
                const auto cue = djmeta::inspect_cue_metadata(raw.raw_text, raw.carrier);
                if(beatport_user_release)
                    rows=djmeta::online::review_beatport_user_edition_cue(
                        cue,*user_edition);
                else {
                    rows = djmeta::online::review_manual_cue_candidate(
                        cue, *user_candidate);
                    djmeta::online::append_manual_cue_comparison_source(
                        rows,cue,user_candidate->provider);
                }
                if(read_cue_raw_on_demand(
                    entry.handle,entry.input.source_path).raw_text!=raw.raw_text)
                    throw std::runtime_error("CUE changed during clipboard comparison.");
            } else {
                if (!entry.input.physical_source_qualified ||
                    is_external_cue_locator(entry.input.source_path))
                    throw std::invalid_argument(
                        "Select a qualified physical audio file, or choose "
                        "Inspect CUE first to compare a CUE.");
                if (user_candidate && user_candidate->cue_track_ordinal)
                    throw std::invalid_argument(
                        "@cue_track_ordinal applies only to CUE comparison.");
                const auto ref = entry.handle->get_info_ref();
                const auto original = metadata_from_file_info(ref->info());
                if(beatport_user_release || crates_visible_release) {
                    const double seconds=ref->info().get_length();
                    const std::int64_t duration_ms=
                        seconds>0.0 && seconds<=36000.0
                        ? static_cast<std::int64_t>(seconds*1000.0+0.5)
                        : -1;
                    rows=crates_visible_release
                        ? djmeta::online::review_crates_public_release_physical(
                            original,duration_ms,*user_edition)
                        : djmeta::online::review_beatport_user_edition_physical(
                            original,duration_ms,*user_edition);
                } else if(crates_visible_track) {
                    const auto crates_track =
                        djmeta::online::parse_crates_public_track_clipboard(text);
                    const double seconds=ref->info().get_length();
                    const std::int64_t duration_ms=seconds>0.0 && seconds<=36000.0
                        ? static_cast<std::int64_t>(seconds*1000.0+0.5):-1;
                    rows=djmeta::online::review_crates_public_track(
                        original,duration_ms,crates_track).fields;
                } else if(beatport_user_track) {
                    const auto beatport_track = beatport_user_json
                        ? djmeta::online::parse_beatport_user_json_clipboard(text)
                        : beatport_user_facts
                            ? djmeta::online::parse_beatport_user_facts_clipboard(text)
                            : djmeta::online::parse_beatport_public_jsonld_clipboard(text);
                    const double seconds=ref->info().get_length();
                    std::int64_t duration_ms=-1;
                    if(seconds>0.0 && seconds<=36000.0)
                        duration_ms=static_cast<std::int64_t>(
                            seconds*1000.0+0.5);
                    rows=djmeta::online::review_beatport_user_track(
                        original,duration_ms,beatport_track).fields;
                } else {
                    rows = djmeta::online::review_online_fields(
                        original, user_candidate->fields);
                    djmeta::online::append_pasted_physical_comparison_rows(
                        rows,original,user_candidate->provider);
                }
            }
            verify_snapshot(entry);
            verify_rules_snapshot(state->captured_rules);
            const bool pasted_physical=user_candidate.has_value() && !compare_cue;
            const bool pasted_cue=user_candidate.has_value() && compare_cue;
            if(beatport_user_release || crates_visible_release ||
               beatport_user_track || crates_visible_track) {
                if(beatport_user_track || crates_visible_track) {
                    // One recording is ONE browser item; all its field
                    // comparisons belong to the independent details pane.
                    // The complete original physical tag inventory stays in
                    // a separate source group, not a flattened edit list.
                    for(auto& row:rows) {
                        if(djmeta::online::is_local_physical_original(row))
                            row.field="Physical / "+row.field;
                        else row.field=(crates_visible_track
                            ? "Crates Track / " : "Beatport Track / ")+row.field;
                    }
                }
                auto grouped=group_musicbrainz_release_rows(rows);
                state->candidate_rows=std::move(grouped.summary);
                state->musicbrainz_detail_groups=std::move(grouped.detail);
            } else if(pasted_physical || pasted_cue) {
                // The online static audit requires the existing Beatport
                // branch to stay explicit. Pasted values still use the same
                // two-level review, with independent unverified provenance.
                auto grouped=group_musicbrainz_release_rows(rows);
                state->candidate_rows=std::move(grouped.summary);
                state->musicbrainz_detail_groups=std::move(grouped.detail);
            } else {
                state->candidate_rows=std::move(rows);
                state->musicbrainz_detail_groups.clear();
            }
            state->candidate_source_index = state->selected_track_index;
            state->cue_inspection_mode = false;
            state->cue_candidate_comparison_mode = compare_cue;
            state->musicbrainz_live_view =
                beatport_user_release || crates_visible_release ||
                beatport_user_track || crates_visible_track;
            if(pasted_physical || pasted_cue) state->musicbrainz_live_view = true;
            state->musicbrainz_release_loaded =
                beatport_user_release || crates_visible_release ||
                beatport_user_track || crates_visible_track;
            state->musicbrainz_kind = pasted_physical
                ? djmeta::online::musicbrainz::SearchKind::Recording
                : djmeta::online::musicbrainz::SearchKind::Release;
            state->search_attempt_notice = beatport_user_release
                ? L"Beatport edition imported from user-provided JSON. "
                  L"Complete tracklist compared. Source is UNVERIFIED; "
                  L"no official API authentication or writes."
                : crates_visible_release
                ? L"Crates full visible release imported with catalog and "
                  L"tracklist. Exact physical identity checked, source "
                  L"UNVERIFIED, Date omitted. Preview only; no file writes."
                : crates_visible_track
                ? L"Crates visible track imported from a user-selected public page. "
                  L"Version/artist/duration checked, source UNVERIFIED. "
                  L"Preview only; no file writes." : beatport_user_track
                ? L"Beatport track imported from user-provided evidence. "
                  L"Mix/version, ISRC and duration checked. Source is "
                  L"UNVERIFIED; preview only, no writes."
                : pasted_physical
                ? L"Structured provider values pasted by the user are "
                  L"UNVERIFIED. Select a group to compare every field "
                  L"against all original physical tags. Right-click the pasted source's fields to add another "
                  L"structured provider candidate. Import clipboard starts over. No file writes."
                : pasted_cue
                ? L"Structured CUE values pasted by the user are UNVERIFIED. "
                  L"Select Album, Track or CUE Original groups to inspect "
                  L"all parsed original CUE tags and FILE references. No writes."
                : L"";
            state->discogs_live_view = false;
            state->discogs_results.clear();
            state->discogs_master_id=0;
            state->discogs_master_page=state->discogs_master_pages=0;
            state->discogs_direct_edition.reset();
            state->discogs_search_was_cue = false;
            state->musicbrainz_results.clear();
            update_metadata_table(*state);
            return TRUE;
        }
        // Candidate comparisons are evidence only, not normalization decisions.
        if (state->show_candidate && (native_command == PreviewCommand::Accept ||
            native_command == PreviewCommand::Reject ||
            native_command == PreviewCommand::Reset ||
            native_command == PreviewCommand::ManualValue)) return TRUE;
        if (native_command == PreviewCommand::VisibleWhitespaceChanged) {
            state->show_whitespace = SendDlgItemMessageW(
                dialog, IDC_METADATA_VISIBLE_WHITESPACE,
                BM_GETCHECK, 0, 0) == BST_CHECKED;
            InvalidateRect(state->metadata_list, nullptr, FALSE);
            return TRUE;
        }
        if (native_command == PreviewCommand::Accept ||
            native_command == PreviewCommand::Reject ||
            native_command == PreviewCommand::Reset ||
            native_command == PreviewCommand::ManualValue) {
            const auto action = native_command == PreviewCommand::Accept
                ? djmeta::ReviewAction::Accept
                : native_command == PreviewCommand::Reject
                ? djmeta::ReviewAction::Reject
                : native_command == PreviewCommand::Reset
                ? djmeta::ReviewAction::Pending
                : djmeta::ReviewAction::ManualValue;
            apply_review_action(dialog, *state, action);
            return TRUE;
        }
        if(id==kNativeOriginalTagCopyCommand || id==kNativeOriginalTagSelectCommand) {
            try {
                if(id==kNativeOriginalTagCopyCommand) copy_original_tag_receipt(dialog,*state);
                else select_original_tag_inventory(*state);
            } catch(const std::exception& error) {
                const auto hint=L"Original tag action blocked: "+from_utf8(error.what());
                SetDlgItemTextW(dialog,IDC_BATCH_HINT,hint.c_str());
            }
            return TRUE;
        }
        if(id==kNativeRuleBrowserCommand || id==IDC_RULE_BROWSER_OPEN) {
            try { show_rule_browser(dialog,*state); }
            catch(const std::exception& error) {
                if(!state->retired) {
                    const auto hint=L"Rule browser blocked: "+from_utf8(error.what());
                    SetDlgItemTextW(dialog,IDC_BATCH_HINT,hint.c_str());
                }
            }
            return TRUE;
        }
        const auto inventory_filter=native_rule_inventory_view_filter(id);
        if(id==kNativeRuleInventoryCommand || inventory_filter) {
            try {
                if(inventory_filter) show_rule_inventory(dialog,*state,*inventory_filter);
                else copy_rule_inventory(dialog,*state);
            }
            catch(const std::exception& error) {
                if(!state->retired) {
                    const auto hint=L"Rule inventory blocked: "+from_utf8(error.what());
                    SetDlgItemTextW(dialog,IDC_BATCH_HINT,hint.c_str());
                }
            }
            return TRUE;
        }
        if(id==kNativeClipboardRuleImpactCommand || id==kNativeClipboardRuleViewCommand ||
           id==kNativeClipboardRuleEditCommand) {
            try { copy_clipboard_rule_impact(dialog,*state,
                    id!=kNativeClipboardRuleImpactCommand,id==kNativeClipboardRuleEditCommand); }
            catch(const std::exception& error) {
                console::print("Music Metadata Studio: clipboard rule impact failed or blocked; no rule installed or media written.");
                const auto hint=L"Clipboard rule impact blocked: "+from_utf8(error.what());
                SetDlgItemTextW(dialog,IDC_BATCH_HINT,hint.c_str());
            }
            return TRUE;
        }
        if(id==kNativeCorrectionRuleDraftCommand || id==kNativeCorrectionRuleJsonCommand ||
           id==kNativeCorrectionRuleViewCommand || id==kNativeCorrectionRuleEditCommand) {
            try { copy_correction_rule_draft(dialog,*state,id==kNativeCorrectionRuleJsonCommand,
                    id==kNativeCorrectionRuleViewCommand || id==kNativeCorrectionRuleEditCommand,
                    id==kNativeCorrectionRuleEditCommand); }
            catch(const std::exception& error) {
                console::print("Music Metadata Studio: correction rule draft blocked; active rules and media unchanged.");
                const auto hint=L"Correction rule draft blocked: "+from_utf8(error.what());
                SetDlgItemTextW(dialog,IDC_BATCH_HINT,hint.c_str());
            }
            return TRUE;
        }
        if(id==kNativeReviewPendingFilterCommand) {
            try { toggle_review_pending_filter(*state); }
            catch(const std::exception& error) {
                const auto hint=L"Review display filter blocked: "+from_utf8(error.what());
                SetDlgItemTextW(dialog,IDC_BATCH_HINT,hint.c_str());
            }
            return TRUE;
        }
        if(id==kNativeReviewSelectVisibleCommand) {
            try { select_visible_normalization_review_rows(*state); }
            catch(const std::exception& error) {
                const auto hint=L"Review selection blocked: "+from_utf8(error.what());
                SetDlgItemTextW(dialog,IDC_BATCH_HINT,hint.c_str());
            }
            return TRUE;
        }
        if(id==kNativeReviewReceiptCommand) {
            try { copy_normalization_review_receipt(dialog,*state); }
            catch(const std::exception& error) {
                const auto hint=L"Review copy blocked: "+from_utf8(error.what());
                SetDlgItemTextW(dialog,IDC_BATCH_HINT,hint.c_str());
            }
            return TRUE;
        }
        if(id==41540u || id==41541u) {
            copy_session_preview_history(dialog,*state,id==41540u);
            return TRUE;
        }
        if(id==IDC_BATCH_HISTORY_SOURCE && HIWORD(wp)==EN_CHANGE) {
            wchar_t source_text[16]{};
            const HWND edit=GetDlgItem(dialog,IDC_BATCH_HISTORY_SOURCE);
            const int length=GetWindowTextLengthW(edit);
            if(length>=0 && length<=7) GetWindowTextW(edit,source_text,16);
            state->history_source_query=length>=0 && length<=7
                ? preview_history_parse_source(
                    std::wstring_view(source_text,static_cast<std::size_t>(length)),
                    state->entries.size())
                : PreviewHistorySourceQuery{false,std::nullopt};
            refresh_preview_history_list(*state);
            // refresh_preview_history_list already updates the native hint
            // with the exact filtered action counts.
            return TRUE;
        }
        if(id==IDC_BATCH_HISTORY_FILTER && HIWORD(wp)==CBN_SELCHANGE) {
            const auto selected=SendDlgItemMessageW(
                dialog,IDC_BATCH_HISTORY_FILTER,CB_GETCURSEL,0,0);
            if(selected<0 ||
               selected>static_cast<int>(PreviewHistoryFilter::PrecisionCue))
                throw std::invalid_argument("Unknown history filter.");
            state->history_filter=static_cast<PreviewHistoryFilter>(selected);
            refresh_preview_history_list(*state);
            return TRUE;
        }
        if(id==IDC_BATCH_LOCATION_FILTER && HIWORD(wp)==CBN_SELCHANGE) {
            const auto selected=SendDlgItemMessageW(
                dialog,IDC_BATCH_LOCATION_FILTER,CB_GETCURSEL,0,0);
            if(selected<0 ||
               selected>static_cast<int>(djmeta::BatchLocationQueue::CueOriginalKept))
                throw std::invalid_argument("Unknown File locations filter.");
            state->location_queue=static_cast<djmeta::BatchLocationQueue>(selected);
            update_table(*state);
            return TRUE;
        }
        const bool original_tag_filter_notice=
            (id==IDC_METADATA_TAG_QUERY && HIWORD(wp)==EN_CHANGE) ||
            (id==IDC_METADATA_TAG_CLEAR && HIWORD(wp)==BN_CLICKED);
        const bool track_name_filter_notice=
            (id==IDC_METADATA_NAME_QUERY && HIWORD(wp)==EN_CHANGE) ||
            (id==IDC_METADATA_NAME_CLEAR && HIWORD(wp)==BN_CLICKED);
        if(original_tag_filter_notice || track_name_filter_notice) {
            // Both filters share native origin/page checks and Clear semantics.
            // Preserve the inventory's additional snapshot-check exclusions;
            // filename discovery remains over its captured immutable labels.
            if(!state->show_metadata || state->show_candidate || state->stale ||
               (original_tag_filter_notice && (!state->existing_tags_view ||
                    state->refreshing || state->checking_snapshot)) ||
               reinterpret_cast<HWND>(lp)!=GetDlgItem(dialog,id) ||
               !IsWindowVisible(GetDlgItem(dialog,id))) return TRUE;
            const int query_id=original_tag_filter_notice ? IDC_METADATA_TAG_QUERY : IDC_METADATA_NAME_QUERY;
            const bool clear=id==IDC_METADATA_TAG_CLEAR || id==IDC_METADATA_NAME_CLEAR;
            const auto displayed=read_control(dialog,query_id);
            const auto query=clear ? std::string{} : to_utf8(displayed);
            auto& current=original_tag_filter_notice ? state->original_tag_query : state->track_name_query;
            // An ignored hidden EDIT notification can leave text different
            // from the model. Clear is a no-op only when BOTH are empty.
            if(query==current && (!clear || displayed.empty())) return TRUE;
            if(query.size()>512) throw std::invalid_argument(original_tag_filter_notice
                ? "Original field query is too long." : "Filename query is too long.");
            current=query;
            if(clear) SetDlgItemTextW(dialog,query_id,L"");
            if(track_name_filter_notice) update_master_table(*state);
            update_metadata_table(*state);
            return TRUE;
        }
        if (native_command == PreviewCommand::TrackFilterChanged) {
            const auto choice = SendDlgItemMessageW(
                dialog, IDC_METADATA_TRACK_FILTER, CB_GETCURSEL, 0, 0);
            switch(choice) {
                case 0: state->track_discovery=djmeta::TrackDiscovery::All; break;
                case 1: state->track_discovery=djmeta::TrackDiscovery::Changed; break;
                case 2: state->track_discovery=djmeta::TrackDiscovery::NeedsReview; break;
                case 3: state->track_discovery=djmeta::TrackDiscovery::PendingAny; break;
                case 4: state->track_discovery=djmeta::TrackDiscovery::StagedEdits; break;
                case 5: state->track_discovery=djmeta::TrackDiscovery::Reviewed; break;
                case 6: state->track_discovery=djmeta::TrackDiscovery::Unchanged; break;
                default: throw std::invalid_argument("Unknown track filter selection.");
            }
            update_master_table(*state);
            update_metadata_table(*state);
            return TRUE;
        }
        if (native_command == PreviewCommand::FocusFilterChanged) {
            const auto choice = SendDlgItemMessageW(
                dialog, IDC_METADATA_FILTER, CB_GETCURSEL, 0, 0);
            state->existing_tags_view = choice == 3;
            state->metadata_focus = choice == 1 ? djmeta::MetadataFocus::Extended :
                choice == 2 ? djmeta::MetadataFocus::All :
                djmeta::MetadataFocus::Music;
            show_preview_page(dialog,*state,true,false);
            return TRUE;
        }
        if (id == 41300u) {
            inspect_selected_raw_targets(dialog, *state);
            return TRUE;
        }
        if(id==41301u) {
            // File locations -> inspected CUE carrier, the inverse of the
            // existing CUE FILE -> physical audio drilldown. No HTTP or
            // FileOps; only exact captured source IDs and fresh host evidence.
            if(state->stale || state->refreshing ||
               TabCtrl_GetCurSel(state->tabs)!=2 ||
               ListView_GetSelectedCount(state->list)!=1)
                throw std::invalid_argument(
                    "Select exactly one fresh physical File locations row.");
            const auto selected_source=selected_file_navigation_source(*state);
            if(!selected_source)
                throw std::invalid_argument("Selected physical row expired.");
            const auto audio_index=*selected_source;
            const auto links=related_cues_for_selected_file(*state);
            if(links.size()!=1)
                throw std::invalid_argument(
                    "Inspect CUE FILE sources first; multiple or missing "
                    "qualified CUE carriers cannot be selected automatically.");
            const auto cue_index=links.front().carrier_source_row;
            const auto audio=state->entries.at(audio_index);
            const auto cue=state->entries.at(cue_index);
            const auto navigation_generation=state->workspace_generation;
            if(!is_external_cue_locator(cue.input.source_path))
                throw std::runtime_error("Related CUE carrier identity changed.");
            const auto related_current=[&](bool before_discard=false) {
                if(!file_cue_navigation_ready(dialog,*state,navigation_generation,before_discard))
                    return false;
                if(selected_file_navigation_source(*state)!=audio_index ||
                   !cue_navigation_source_current(*state,audio_index,audio) ||
                   !cue_navigation_source_current(*state,cue_index,cue)) return false;
                const auto checked=related_cues_for_selected_file(*state);
                return checked.size()==1 &&
                    checked.front().carrier_source_row==cue_index &&
                    checked.front().referenced_files==links.front().referenced_files;
            };
            if(!confirm_online_preview_navigation(dialog,*state,cue_index,false,
                   [&] {return related_current(true);})) return TRUE;
            if(!related_current()) return TRUE;
            verify_snapshot(audio);
            verify_snapshot(cue);
            verify_rules_snapshot(state->captured_rules);
            revalidate_workspace(*state,true);
            if(state->retired) return TRUE;
            if(!related_current()) return TRUE;
            if(!open_cue_navigation_target(dialog,*state,cue_index)) return TRUE;
            state->cue_return.reset();
            SendMessageW(dialog,WM_COMMAND,
                MAKEWPARAM(IDC_METADATA_INSPECT_CUE,BN_CLICKED),
                reinterpret_cast<LPARAM>(GetDlgItem(dialog,IDC_METADATA_INSPECT_CUE)));
            SetFocus(state->metadata_list);
            return TRUE;
        }
        if(id==IDC_BATCH_PROFILE_SAVE && HIWORD(wp)==BN_CLICKED) {
            save_route_template(dialog);
            return TRUE;
        }
        if(id==IDC_BATCH_PROFILE_RENAME && HIWORD(wp)==BN_CLICKED) {
            // Inline persistent feedback; invalid names never open another
            // modal dialog or silently replace an existing saved template.
            try { rename_route_template(dialog,*state); }
            catch(const std::exception& error) {
                const auto hint=L"Profile rename blocked: "+from_utf8(error.what());
                SetDlgItemTextW(dialog,IDC_BATCH_HINT,hint.c_str());
            }
            return TRUE;
        }
        if(id==IDC_BATCH_PROFILE_DELETE && HIWORD(wp)==BN_CLICKED) {
            delete_route_template(dialog);
            return TRUE;
        }
        if(id==IDC_BATCH_PROFILE_COPY && HIWORD(wp)==BN_CLICKED) {
            copy_named_route_templates(dialog);
            return TRUE;
        }
        if(id==IDC_BATCH_PROFILE_PASTE && HIWORD(wp)==BN_CLICKED) {
            paste_named_route_templates(dialog);
            return TRUE;
        }
        if (id == IDC_BATCH_PROFILE_PICKER && HIWORD(wp) == CBN_SELCHANGE) {
            const auto sel = SendDlgItemMessageW(
                dialog, IDC_BATCH_PROFILE_PICKER, CB_GETCURSEL, 0, 0);
            try { load_profile(dialog, static_cast<int>(sel)); }
            catch(const std::exception& error) {
                const auto hint=L"Profile selection blocked: "+from_utf8(error.what());
                SetDlgItemTextW(dialog,IDC_BATCH_HINT,hint.c_str());
            }
            return TRUE;
        }
#if defined(MMS_ENABLE_PHYSICAL_WRITES)
        if(id==IDC_ONLINE_WRITE_SELECTED && HIWORD(wp)==BN_CLICKED &&
           qualified_cue_write_preview(*state)) {
            // A separate external CUE byte transaction. Never route this
            // through the SDK physical tag writer or any virtual subsong.
            const auto& entry=state->entries[state->selected_track_index];
            verify_snapshot(entry);
            verify_rules_snapshot(state->captured_rules);
            const auto edition=*state->cue_postimage_snapshot->verified_edition;
            const auto selected=state->cue_value_preview_indices;
            const auto reviewed=prepare_external_cue_host_review(
                entry.handle,entry.input.source_path,edition,selected,
                *state->cue_value_preview);
            const auto confirmation=exact_cue_write_confirmation(
                *state->cue_postimage_snapshot,reviewed);
            const auto confirmation_version=state->online_context_version.current();
            const auto confirmation_workspace=state->workspace_generation;
            const auto confirmation_track=state->selected_track_index;
            const auto handle=entry.handle;
            if(MessageBoxW(dialog,confirmation.c_str(),
                           L"Confirm exact external CUE changes",
                           MB_YESNO|MB_ICONWARNING|MB_DEFBUTTON2)!=IDYES)
                return TRUE;
            // The confirmation dialog pumps messages; its approval cannot
            // survive a changed workspace, source, edition or field selection.
            if(!IsWindow(dialog) || g_workspace!=dialog ||
               g_workspace_generation!=confirmation_workspace ||
               GetWindowLongPtrW(dialog,GWLP_USERDATA)!=
                   reinterpret_cast<LONG_PTR>(state))
                return TRUE;
            if(state->stale ||
               state->selected_track_index!=confirmation_track ||
               state->online_context_version.current()!=confirmation_version ||
               !qualified_cue_write_preview(*state) ||
               state->cue_value_preview_indices!=selected ||
               !state->cue_value_preview ||
               state->cue_value_preview->bytes!=reviewed.postimage.bytes ||
               !state->cue_postimage_snapshot ||
               state->cue_postimage_snapshot->original_bytes!=reviewed.original_bytes)
                throw std::runtime_error(
                    "CUE review changed during confirmation. Refresh the preview.");
            verify_snapshot(state->entries[confirmation_track]);
            verify_rules_snapshot(state->captured_rules);
            if(state->physical_write_pending->exchange(true))
                throw std::runtime_error("A file write is already pending.");
            SetDlgItemTextW(dialog,IDC_BATCH_HINT,
                L"Checking exact CUE and audio sources, then committing selected bytes...");
            djmeta::online::ExternalCueCommitResult report;
            try {
                report=commit_confirmed_external_cue_review(
                    reviewed,handle,edition);
            } catch(...) {
                state->physical_write_pending->store(false);
                state->stale=true; // a failed post-replacement read is uncertain
                update_online_field_preview_controls(*state);
                throw;
            }
            state->physical_write_pending->store(false);
            state->stale=true; // never re-use consent after any file transaction
            update_online_field_preview_controls(*state);
            std::wstring result;
            switch(report.status) {
            case djmeta::online::ExternalCueCommitStatus::Committed:
                result=L"External CUE saved; exact bytes verified. ";break;
            case djmeta::online::ExternalCueCommitStatus::ExactNoop:
                result=L"External CUE unchanged; zero file writes. ";break;
            case djmeta::online::ExternalCueCommitStatus::BackupRetained:
                result=L"CUE saved; verified backup retained. ";break;
            case djmeta::online::ExternalCueCommitStatus::OutcomeUncertain:
                result=L"CUE outcome uncertain; inspect files before retrying. ";break;
            default:
                result=L"External CUE write refused before replacement. ";break;
            }
            result+=from_utf8(readable_track_name(reviewed.source_path));
            SetDlgItemTextW(dialog,IDC_BATCH_HINT,result.c_str());
            if(report.status==djmeta::online::ExternalCueCommitStatus::Refused ||
               report.status==djmeta::online::ExternalCueCommitStatus::BackupRetained ||
               report.status==djmeta::online::ExternalCueCommitStatus::OutcomeUncertain) {
                auto detail=result+L"\n\n"+from_utf8(report.reason);
                if(!report.retained_backup.empty())
                    detail+=L"\nBackup: "+report.retained_backup;
                MessageBoxW(dialog,detail.c_str(),L"External CUE write result",
                            MB_OK|MB_ICONWARNING);
            }
            return TRUE;
        }
        if(id==IDC_ONLINE_WRITE_SELECTED && HIWORD(wp)==BN_CLICKED) {
            // No automatic commit when loading/searching/selecting a provider.
            // One explicit user click, one physical source, one final YES.
            if(!qualified_online_field_preview(*state) ||
               !state->online_field_preview ||
               state->online_field_preview->explicitly_changed==0 ||
               state->online_included_fields.empty())
                throw std::invalid_argument("No reviewed physical tag changes to write.");
            const auto& local_decisions=
                state->review_decisions.at(state->selected_track_index);
            if(std::any_of(local_decisions.begin(),local_decisions.end(),
                   [](const djmeta::ReviewDecision& decision) {
                       return decision.action==djmeta::ReviewAction::Accept ||
                              decision.action==djmeta::ReviewAction::ManualValue;
                   }))
                throw std::invalid_argument(
                    "QA online-only writer cannot ignore accepted local normalization. "
                    "Reset those decisions or use a future unified writer.");
            const auto& entry=state->entries[state->selected_track_index];
            verify_snapshot(entry);
            verify_rules_snapshot(state->captured_rules);
            const auto observation=probe_host_file_readonly(entry.input.source_path);
            if(observation.state!=HostFileState::ExistingFile ||
               observation.host_physical_key!=entry.observed_physical_key ||
               observation.source_guard!=entry.observed_source_guard)
                throw std::runtime_error("Physical source changed before final consent.");
            const auto latest=entry.handle->get_info_ref();
            const auto tags=metadata_from_file_info(latest->info());
            const djmeta::PhysicalTagSourceSnapshot source{
                true,false,observation.host_physical_key,
                observation.source_guard,state->online_field_snapshot->physical_before};
            const djmeta::online::FrozenPhysicalTagWrite frozen{
                entry.input.source_path,source,*state->online_field_snapshot,
                *state->online_field_preview,state->online_included_fields,
                state->online_date_targets};
            djmeta::online::require_online_field_policy(*state->online_field_snapshot,
                state->online_included_fields,state->online_date_targets,state->provider_preferences);
            const auto verified=djmeta::online::verify_frozen_physical_write(
                frozen,tags,entry.input.source_path,observation.host_physical_key,
                observation.source_guard);
            if(verified.state!=djmeta::online::PhysicalWriteGateState::Changed)
                throw std::invalid_argument(
                    "Changes are stale, unqualified or already applied. Refresh.");
            const auto exact_changes=djmeta::physical_sdk_changed_field_approvals(
                frozen.physical.original,verified.postimage.planned);
            if(exact_changes.size()!=verified.postimage.explicitly_changed)
                throw std::runtime_error(
                    "Final physical field diff disagrees with frozen approval.");
            const auto confirmation_version=state->online_context_version.current();
            const auto confirmation_workspace=state->workspace_generation;
            const auto confirmation_track=state->selected_track_index;
            // Refuse rather than truncate a large multivalue confirmation.
            // Every old/new value is visible before the one-file YES action.
            const auto warning=from_utf8(
                djmeta::format_physical_write_confirmation(
                    frozen.source_path,exact_changes));
            if(MessageBoxW(dialog,warning.c_str(),
                           L"Confirm exact physical tag changes",
                           MB_YESNO|MB_ICONWARNING|MB_DEFBUTTON2)!=IDYES)
                return TRUE;
            // The modal message pump can process a pending network/UI event.
            // Revalidate the precise reviewed evidence after the human YES.
            if(!IsWindow(dialog) || g_workspace!=dialog ||
               g_workspace_generation!=confirmation_workspace ||
               GetWindowLongPtrW(dialog,GWLP_USERDATA)!=
                   reinterpret_cast<LONG_PTR>(state))
                return TRUE;
            if(state->stale ||
               state->selected_track_index!=confirmation_track ||
               state->online_context_version.current()!=confirmation_version ||
               !qualified_online_field_preview(*state) ||
               !state->online_field_preview || !state->online_field_snapshot ||
               state->online_included_fields!=frozen.selected ||
               state->online_date_targets!=frozen.date_targets ||
               state->online_field_preview->planned!=frozen.reviewed.planned ||
               state->online_field_snapshot->physical_before!=
                   frozen.official.physical_before)
                throw std::runtime_error(
                    "Reviewed selection changed during confirmation. Refresh.");
            djmeta::online::require_online_field_policy(*state->online_field_snapshot,
                state->online_included_fields,state->online_date_targets,state->provider_preferences);
            verify_snapshot(entry);
            verify_rules_snapshot(state->captured_rules);
            const auto source_name=from_utf8(
                readable_track_name(frozen.source_path));
            if(state->physical_write_pending->exchange(true))
                throw std::runtime_error("A physical write is already pending.");
            // Callback owns no PreviewState; its result can outlive the HWND.
            // Prevent duplicate submissions and refresh during asynchronous IO.
            const auto pending=state->physical_write_pending;
            const auto generation=state->workspace_generation;
            state->stale=true;
            update_live_provider_controls(*state);
            SetDlgItemTextW(dialog,IDC_BATCH_HINT,
                L"Submitting one physical tag write; waiting for SDK verification...");
            try {
                const auto result=submit_frozen_physical_tag_write(
                    entry.handle,frozen,
                    [dialog,pending,generation,source_name](PhysicalWriteReport report){
                        pending->store(false);
                        // HWND values can be reused by a later workspace.
                        // Never deliver an old operation result to a new one.
                        if(!IsWindow(dialog) || g_workspace!=dialog ||
                           g_workspace_generation!=generation)return;
                        std::wstring status;
                        switch(report.outcome) {
                        case PhysicalWriteOutcome::Completed:
                            status=L"Physical tags saved and verified: ";break;
                        case PhysicalWriteOutcome::Noop:
                            status=L"Exactly unchanged; no file write: ";break;
                        case PhysicalWriteOutcome::Cancelled:
                            status=L"SDK cancelled; verify file before retry: ";break;
                        case PhysicalWriteOutcome::ReadbackMismatch:
                            status=L"Write outcome uncertain; inspect file: ";break;
                        default:
                            status=L"Physical tag write refused or failed: ";break;
                        }
                        const auto label=status+source_name;
                        SetDlgItemTextW(dialog,IDC_BATCH_HINT,label.c_str());
                        if(report.outcome!=PhysicalWriteOutcome::Completed &&
                           report.outcome!=PhysicalWriteOutcome::Noop) {
                            const auto detail=label+L"\n\n"+
                                from_utf8(report.diagnostic);
                            MessageBoxW(dialog,detail.c_str(),
                                L"Physical tag result",MB_OK|MB_ICONWARNING);
                        }
                    });
                if(result.outcome==PhysicalWriteOutcome::Noop)
                    pending->store(false);
                if(result.outcome!=PhysicalWriteOutcome::Submitted &&
                   result.outcome!=PhysicalWriteOutcome::Noop)
                    throw std::runtime_error(result.diagnostic);
                if(result.outcome==PhysicalWriteOutcome::Noop)
                    SetDlgItemTextW(dialog,IDC_BATCH_HINT,
                        L"Exactly unchanged; no physical file write was needed.");
            } catch(...) {
                pending->store(false);
                throw;
            }
            // This frozen approval can never be reused for a second write.
            return TRUE;
        }
#endif
        if (id == IDC_BATCH_UNDO && HIWORD(wp) == BN_CLICKED) {
            undo_last_preview_action(dialog,*state);
            return TRUE;
        }
        if (id == IDC_BATCH_NEXT_ISSUE && HIWORD(wp) == BN_CLICKED) {
            // A hidden source re-probe may invalidate the entire queue;
            // keep native WM_COMMAND exceptions inside this boundary.
            try {
                navigate_next_workflow_issue(dialog,*state);
            } catch (...) {
                mark_stale_workspace(*state);
                SetDlgItemTextW(dialog,IDC_BATCH_HINT,
                    L"Next issue aborted: stale source or route. "
                    L"Refresh; no file operation was approved.");
            }
            return TRUE;
        }
        if (id == IDC_BATCH_AUDIT && HIWORD(wp) == BN_CLICKED) {
            // The generic command gate has already re-probed the FULL batch.
            // A stale source aborts without presenting an outdated audit.
            show_workflow_audit(dialog,*state);
            return TRUE;
        }
        if (id == IDC_BATCH_COPY_AUDIT && HIWORD(wp) == BN_CLICKED) {
            // Same full-batch guard as Audit. No implicit clipboard access.
            copy_workflow_audit(dialog,*state);
            return TRUE;
        }
        if (id == IDC_BATCH_COPY_ISSUES && HIWORD(wp) == BN_CLICKED) {
            // Filtered report only; global source and route checks are intact.
            copy_workflow_audit(dialog,*state,true);
            return TRUE;
        }
        if(id==IDC_BATCH_NEXT_CUE && HIWORD(wp)==BN_CLICKED) {
            if(state->stale || state->refreshing ||
               TabCtrl_GetCurSel(state->tabs)!=2)
                throw std::invalid_argument("Next CUE requires fresh File locations.");
            const auto carrier_ids=captured_cue_carriers(*state);
            const auto cursor=state->next_cue_cursor;
            const auto next=state->cue_inspections.next_attention(
                carrier_ids,cursor);
            if(next>=state->entries.size()) {
                SetDlgItemTextW(dialog,IDC_BATCH_HINT,
                    L"No remaining uninspected, stale or blocked CUE source. "
                    L"Final foobar FileOps/CUE permission remains unavailable.");
                return TRUE;
            }
            // Preserve uncommitted online comparison choices for their
            // original source, just like the existing Next issue action.
            const auto carrier=state->entries.at(next);
            const auto navigation_generation=state->workspace_generation;
            const auto next_current=[&](bool before_discard=false) {
                return file_cue_navigation_ready(dialog,*state,navigation_generation,before_discard) &&
                    state->next_cue_cursor==cursor &&
                    cue_navigation_source_current(*state,next,carrier) &&
                    state->cue_inspections.next_attention(
                        captured_cue_carriers(*state),cursor)==next;
            };
            if(!confirm_online_preview_navigation(dialog,*state,next,false,
                   [&] {return next_current(true);})) return TRUE;
            if(!next_current()) return TRUE;
            verify_snapshot(carrier);
            verify_rules_snapshot(state->captured_rules);
            revalidate_workspace(*state,true);
            if(state->retired) return TRUE;
            if(!next_current()) return TRUE;
            if(!open_cue_navigation_target(dialog,*state,next)) return TRUE;
            state->next_cue_cursor=next;
            SendMessageW(dialog,WM_COMMAND,
                MAKEWPARAM(IDC_METADATA_INSPECT_CUE,BN_CLICKED),
                reinterpret_cast<LPARAM>(GetDlgItem(dialog,IDC_METADATA_INSPECT_CUE)));
            SetFocus(state->metadata_list);
            return TRUE;
        }
        if(id==IDC_BATCH_BACK_TO_CUE && HIWORD(wp)==BN_CLICKED) {
            if(state->stale || state->refreshing || !state->cue_return ||
               TabCtrl_GetCurSel(state->tabs)!=2)
                throw std::invalid_argument(
                    "Back to CUE requires an intact File locations drilldown.");
            const auto saved=*state->cue_return;
            if(saved.source_index>=state->entries.size())
                throw std::runtime_error("CUE source identity changed. Refresh.");
            const auto carrier=state->entries.at(saved.source_index);
            const auto navigation_generation=state->workspace_generation;
            if(!is_external_cue_locator(carrier.input.source_path) ||
               carrier.observed_physical_key!=saved.physical_key ||
               carrier.observed_source_guard!=saved.source_guard)
                throw std::runtime_error("CUE carrier version changed. Refresh.");
            const auto back_current=[&](bool before_discard=false) {
                return file_cue_navigation_ready(dialog,*state,navigation_generation,before_discard) &&
                    state->cue_return && *state->cue_return==saved &&
                    cue_navigation_source_current(*state,saved.source_index,carrier);
            };
            if(!confirm_online_preview_navigation(dialog,*state,saved.source_index,false,
                   [&] {return back_current(true);})) return TRUE;
            if(!back_current()) return TRUE;
            verify_snapshot(carrier);
            verify_rules_snapshot(state->captured_rules);
            revalidate_workspace(*state,true);
            if(state->retired) return TRUE;
            if(!back_current()) return TRUE;
            // Reinspect the exact saved carrier, not a remembered row number.
            if(!open_cue_navigation_target(dialog,*state,saved.source_index)) return TRUE;
            SendMessageW(dialog,WM_COMMAND,
                MAKEWPARAM(IDC_METADATA_INSPECT_CUE,BN_CLICKED),
                reinterpret_cast<LPARAM>(GetDlgItem(dialog,IDC_METADATA_INSPECT_CUE)));
            SetFocus(state->metadata_list);
            return TRUE;
        }
        if(const auto scope=native_route_preview_command_scope(message,wp)) {
            apply_to_rows(dialog,*state,*scope);
            return TRUE;
        }
    } catch (const std::exception& error) {
        // A modal command may have retired the workspace during dispatch.
        if(state->retired) return TRUE;
        if(IsWindow(dialog) && g_workspace==dialog &&
           GetWindowLongPtrW(dialog,GWLP_USERDATA)==reinterpret_cast<LONG_PTR>(state))
            hide_plan_review(*state);
        const std::wstring message_text = from_utf8(error.what());
        MessageBoxW(dialog, message_text.c_str(), L"Batch Preview",
                    MB_OK | MB_ICONWARNING);
        return TRUE;
    }
    return FALSE;
}

class workspace_shutdown : public initquit {
public:
    void on_init() override {}
    void on_quit() override {
        // No windows, timers or callback targets survive component shutdown.
        if (g_workspace && IsWindow(g_workspace)) DestroyWindow(g_workspace);
    }
};
initquit_factory_t<workspace_shutdown> g_workspace_shutdown;

#ifdef MMS_DIALOG_DISPATCH_QA
#include "../../tests/studio_original_dialog_qa.inl"

void activate_precision_history_qa(HWND dialog,std::size_t sequence,bool expected) {
    auto& live=*reinterpret_cast<PreviewState*>(GetWindowLongPtrW(dialog,GWLP_USERDATA));
    TabCtrl_SetCurSel(live.tabs,3);
    show_history_page(dialog,live);
    SendDlgItemMessageW(dialog,IDC_BATCH_HISTORY_FILTER,CB_SETCURSEL,
        static_cast<WPARAM>(PreviewHistoryFilter::PrecisionCue),0);
    SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(IDC_BATCH_HISTORY_FILTER,CBN_SELCHANGE),0);
    const auto row=preview_history_visible_row_for_sequence(live.preview_history,live.history_view_order,sequence);
    if(!row) throw std::runtime_error("Original CUE History event missing");
    ListView_SetItemState(live.history_list,-1,0,LVIS_SELECTED|LVIS_FOCUSED);
    ListView_SetItemState(live.history_list,static_cast<int>(*row),LVIS_SELECTED|LVIS_FOCUSED,
                          LVIS_SELECTED|LVIS_FOCUSED);
    SetFocus(live.history_list);
    if(sequence%2==0) {
        NMLVKEYDOWN key{};
        key.hdr={live.history_list,IDC_BATCH_HISTORY_LIST,LVN_KEYDOWN}; key.wVKey=VK_RETURN;
        SendMessageW(dialog,WM_NOTIFY,IDC_BATCH_HISTORY_LIST,reinterpret_cast<LPARAM>(&key));
    } else {
        NMITEMACTIVATE click{};
        click.hdr={live.history_list,IDC_BATCH_HISTORY_LIST,NM_DBLCLK}; click.iItem=static_cast<int>(*row);
        SendMessageW(dialog,WM_NOTIFY,IDC_BATCH_HISTORY_LIST,reinterpret_cast<LPARAM>(&click));
    }
    const HWND pane=studio_precision_cue_view(dialog);
    if(live.stale || (expected && (TabCtrl_GetCurSel(live.tabs)!=4 || !pane ||
        !IsWindowVisible(pane) || GetFocus()!=GetDlgItem(pane,IDC_PRECISION_PREVIEW_TEXT))) ||
       (!expected && (TabCtrl_GetCurSel(live.tabs)!=3 ||
        read_control(dialog,IDC_BATCH_HINT).find(L"no longer current")==std::wstring::npos)))
        throw std::runtime_error("Original CUE History activation mismatch at event "+std::to_string(sequence));
}
#endif

} // namespace

void show_batch_preview_dialog(
    const metadb_handle_list& handles,
    const RoutePreviewChoice& initial_choice,
    bool explicit_route_request) {
    try {
        if (handles.get_count() > static_cast<t_size>((std::numeric_limits<int>::max)()))
            throw std::runtime_error("Too many tracks for the batch preview table.");

        if (g_workspace && IsWindow(g_workspace)) {
            const auto owner=g_workspace_owner;
            const HWND existing_dialog=g_workspace;
            auto* existing = reinterpret_cast<PreviewState*>(
                GetWindowLongPtrW(existing_dialog,GWLP_USERDATA));
            if(!existing || owner.get()!=existing || existing->retired || existing->checking_snapshot) return;
            const bool same = existing && same_workspace_selection(*existing,handles);
            // Only a deliberate preset request may warn about a different
            // route. Normalize/Prepare reopening uses saved defaults but must
            // not misrepresent them as a new user-selected preset or replace
            // in-progress accepted/manual decisions.
            const bool different_route = explicit_route_request && existing &&
                (existing->current_choice.display_name != initial_choice.display_name ||
                 existing->current_choice.destination_root != initial_choice.destination_root ||
                 existing->current_choice.titleformat_expression !=
                     initial_choice.titleformat_expression);
            if (existing) existing->online_close_requested=false;
            if (IsIconic(existing_dialog)) ShowWindow(existing_dialog,SW_RESTORE);
            if(existing->retired) return;
            ShowWindow(existing_dialog,SW_SHOW);
            if(existing->retired) return;
            SetForegroundWindow(existing_dialog);
            if(existing->retired) return;
            if (existing && !same) {
                // A new physical selection, even at the same count, cannot
                // inherit the previous review/file plan/CUE dispatch approval.
                mark_stale_workspace(*existing);
                if(existing->retired) return;
                SetDlgItemTextW(existing_dialog,IDC_BATCH_HINT,
                    L"BLOCKED: different foobar physical selection. "
                    L"Previous review/file plan/CUE decisions are stale. "
                    L"Close this workspace and reopen for the new selection. No writes.");
            } else if (existing) {
                revalidate_workspace(*existing);
                if(existing->retired) return;
                if (different_route && !existing->stale)
                    SetDlgItemTextW(g_workspace,IDC_BATCH_HINT,
                        L"Another route preset was requested. Existing route "
                        L"and review decisions are preserved. Choose a profile "
                        L"in File locations, or close and reopen for that preset.");
            }
            return;
        }

        const auto create_workspace=[&]() -> HWND {
        auto state=std::make_shared<PreviewState>();
        state->current_choice = initial_choice;
        state->entries = capture_preview(
            handles, initial_choice, state->analyses, state->captured_rules);
        state->metadata_rows = djmeta::describe_metadata_diffs(state->analyses);
        state->metadata_row_index = djmeta::index_track_diffs(
            state->metadata_rows,state->entries.size());
        for (const auto& analysis : state->analyses)
            state->review_decisions.emplace_back(analysis.proposals.size());
        refresh_review_summaries(*state);
        for (const auto& item : state->entries) {
            state->source_labels.push_back(item.input.source_path);
            const auto name=readable_track_name(item.input.source_path);
            state->cached_track_sort_labels.push_back(name);
            state->cached_track_names.push_back(from_utf8(name));
        }
        INITCOMMONCONTROLSEX controls = {};
        controls.dwSize = sizeof(controls);
        controls.dwICC = ICC_LISTVIEW_CLASSES | ICC_TAB_CLASSES | ICC_BAR_CLASSES;
        if (!InitCommonControlsEx(&controls))
            throw std::runtime_error("Unable to initialize the native list view.");

        // A standalone top-level HWND has its own taskbar/Alt-Tab entry and
        // does not stay forcibly above the foobar window as an owned popup.
        g_pending_state=std::move(state);
        HWND created=CreateDialogParamW(
            core_api::get_my_instance(),MAKEINTRESOURCEW(IDD_BATCH_PREVIEW),
            nullptr,batch_dialog_proc,reinterpret_cast<LPARAM>(g_pending_state.get()));
        if (!created || !IsWindow(created) || g_workspace!=created) {
            g_pending_state.reset();
            throw std::runtime_error("Unable to create the modeless workspace.");
        }
        ShowWindow(created,IsZoomed(created)?SW_SHOWMAXIMIZED:SW_SHOW);
        if(g_workspace==created && IsWindow(created)) UpdateWindow(created);
        if(g_workspace!=created || !IsWindow(created))
            throw std::runtime_error("Modeless workspace retired during activation.");
        return created;
        };
#ifndef MMS_DIALOG_DISPATCH_QA
        (void)create_workspace();
#else
        HWND created=create_workspace();
        try {
            // Actual activation -> original source verification -> forced
            // native teardown. The state must die only after dispatch unwinds.
            const auto retired_generation=g_workspace_generation;
            const std::weak_ptr<PreviewState> retired_owner=g_workspace_owner;
            g_qa_destroy_during_source_check=true;
            SendMessageW(created,WM_ACTIVATE,WA_ACTIVE,0);
            const bool teardown_ok=!g_qa_destroy_during_source_check &&
                !IsWindow(created) && !g_workspace && !g_workspace_owner &&
                retired_owner.expired();
            g_qa_destroy_during_source_check=false;
            if(!g_workspace) created=create_workspace();
            if(!teardown_ok || !g_workspace_owner ||
               g_workspace_generation<=retired_generation ||
               g_workspace_owner->retired || g_workspace_owner->stale)
                throw std::runtime_error("Original nested source-check teardown/reopen failed");
            SendMessageW(created,WM_ACTIVATE,WA_ACTIVE,0);
            if(!g_workspace_owner || g_workspace_owner->retired || g_workspace_owner->stale)
                throw std::runtime_error("Replacement workspace source verification failed");
            {
                const auto generation=g_workspace_generation;
                const std::weak_ptr<PreviewState> old=g_workspace_owner;
                auto& live=*g_workspace_owner;
                TabCtrl_SetCurSel(live.tabs,0);
                show_preview_page(created,live,true,true);
                live.beatport_offline_selected=true;
                live.discogs_provider_selected=false;
                live.selected_track_index=0;
                PendingBeatportPageContext context;
                context.source_index=0;
                context.context_version=live.online_context_version.current();
                live.beatport_public_context=std::move(context);
                live.beatport_public_request=std::make_shared<ReadOnlyNetworkJob>();
                live.beatport_public_request->finished.store(true,std::memory_order_release);
                g_qa_destroy_during_online_check=true;
                SendMessageW(created,kReadOnlyNetworkDoneMessage,0,0);
                const bool retired=!g_qa_destroy_during_online_check && old.expired() &&
                    !IsWindow(created) && !g_workspace_owner;
                g_qa_destroy_during_online_check=false;
                if(!g_workspace) created=create_workspace();
                if(!retired || !g_workspace_owner || g_workspace_generation<=generation ||
                   g_workspace_owner->stale)
                    throw std::runtime_error("Original provider source-check retirement failed");
            }
            {
                const auto generation=g_workspace_generation;
                const std::weak_ptr<PreviewState> old=g_workspace_owner;
                const auto version=g_workspace_owner->online_context_version.current();
                auto job=std::make_shared<ExternalCueTargetJob>();
                job->cancel->request_stop();
                job->ready.store(true,std::memory_order_release);
                g_cue_target_job=g_workspace_owner->cue_target_job=job->cancel;
                g_qa_cue_retirement_observed=false;
                g_qa_destroy_during_cue_completion=true;
                consume_external_cue_target_job(created,generation,version,job,true);
                const bool retired=!g_qa_destroy_during_cue_completion &&
                    g_qa_cue_retirement_observed && old.expired() &&
                    !IsWindow(created) && !g_workspace_owner && !g_cue_target_job;
                g_qa_destroy_during_cue_completion=false;
                if(!g_workspace) created=create_workspace();
                if(!retired || !g_workspace_owner || g_workspace_generation<=generation ||
                   g_workspace_owner->stale)
                    throw std::runtime_error("Original direct CUE completion retirement failed");
            }
            run_studio_original_dialog_qa(created);
            run_precision_original_dialog_qa(created,[](HWND window) {
                auto* current=reinterpret_cast<PreviewState*>(GetWindowLongPtrW(window,GWLP_USERDATA));
                if (!current) throw std::runtime_error("Studio QA state missing");
                mark_stale_workspace(*current);
            }, [created](bool plan_current) -> std::wstring {
                auto& live = *reinterpret_cast<PreviewState*>(GetWindowLongPtrW(created,GWLP_USERDATA));
                // Diverge the cached collision count from the real route inputs,
                // then exercise the same production audit as Generate.
                struct RestoreCount {
                    std::size_t& count;
                    std::size_t saved;
                    ~RestoreCount() { count = saved; }
                } restore{live.table.raw_collision_items, live.table.raw_collision_items};
                if (!plan_current) ++live.table.raw_collision_items;
                const auto decision = current_unified_preview_decision(live,1);
                return decision.preview_allowed ? std::wstring{} : decision.reason;
            },make_precision_history_recorder(created,{0},[created]() -> std::wstring {
                auto& live=*reinterpret_cast<PreviewState*>(GetWindowLongPtrW(created,GWLP_USERDATA));
                const auto decision=current_unified_preview_decision(live,1);
                return decision.preview_allowed?std::wstring{}:decision.reason;
            }),[created](std::size_t sequence,bool expected) {
                activate_precision_history_qa(created,sequence,expected);
            },[created]() {
                const auto* live=reinterpret_cast<const PreviewState*>(GetWindowLongPtrW(created,GWLP_USERDATA));
                if(!live) throw std::runtime_error("Studio audit QA state missing");
                return workflow_audit_summary(*live);
            });
            // Exercise the actual single-instance reopen, not a manually
            // marked stale flag. Keep the original synthetic source count,
            // replacing only one physical path. No media is opened or written.
            auto& qa_live=*reinterpret_cast<PreviewState*>(
                GetWindowLongPtrW(created,GWLP_USERDATA));
            if(qa_live.entries.empty())
                throw std::runtime_error("Selection QA requires a source");
            metadb_handle_list original_selection;
            metadb_handle_list changed_selection;
            for(const auto& entry : qa_live.entries) {
                original_selection.add_item(entry.handle);
                changed_selection.add_item(entry.handle);
            }
            if(!same_workspace_selection(qa_live,original_selection))
                throw std::runtime_error("Original selection identity mismatch");
            const std::string swapped_path=
                std::string(qa_live.entries.front().handle->get_path())+
                ".different-track";
            metadb_handle_ptr swapped;
            metadb::get()->handle_create(swapped,
                make_playable_location(swapped_path.c_str(),
                    qa_live.entries.front().handle->get_subsong_index()));
            changed_selection[0]=swapped;
            if(changed_selection.get_count()!=original_selection.get_count() ||
               same_workspace_selection(qa_live,changed_selection))
                throw std::runtime_error("Same-count source swap not detected");
            show_batch_preview_dialog(changed_selection,initial_choice,false);
            if(g_workspace!=created || !qa_live.stale)
                throw std::runtime_error("Original single-instance reopen did not stale workspace");
            wchar_t qa_hint[512]{};
            GetDlgItemTextW(created,IDC_BATCH_HINT,qa_hint,512);
            const auto stale_decision=current_unified_preview_decision(
                qa_live,qa_live.entries.size());
            if(std::wstring_view(qa_hint).find(L"different foobar physical selection")==
                   std::wstring_view::npos ||
               stale_decision.preview_allowed ||
               stale_decision.reason.empty() ||
               IsWindowEnabled(GetDlgItem(created,IDC_METADATA_GENERATE_CUE)) ||
               IsWindowEnabled(GetDlgItem(created,IDC_BATCH_APPLY_ALL)))
                throw std::runtime_error(
                    "Original HWND same-count reopen did not block dispatch");
            SetWindowTextW(created,L"Studio original dialog dispatch PASS");
        } catch (const std::exception& error) {
            // Preserve the existing fail-closed host gate while exposing the
            // exact original-dialog assertion in its existing window probe.
            const std::string message=error.what();
            const std::wstring diagnostic(message.begin(),message.end());
            SetWindowTextW(created,
                (L"Studio original dialog dispatch FAIL: "+diagnostic).c_str());
        } catch (...) {
            SetWindowTextW(created,L"Studio original dialog dispatch FAIL: unknown exception");
        }
#endif
    } catch (const std::exception& error) {
        std::string message =
            "Unable to prepare the read-only batch preview. Nothing was changed.\n\n";
        message += error.what();
        popup_message::g_show(message.c_str(), "Music Metadata Studio");
    }
}

} // namespace djmeta_foobar
