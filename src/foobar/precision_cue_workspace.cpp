#include "stdafx.h"
#include <commctrl.h>
#include <SDK/coreDarkMode.h>

#ifndef WM_DPICHANGED_AFTERPARENT
#define WM_DPICHANGED_AFTERPARENT 0x02E3
#endif

#include "guid.h"
#include "precision_cue_workspace.h"
#include "resource.h"
#include "native_preview_controls.h"
#include "batch_table_settings.h"

#include "djmeta/precision_cue.h"
#include "djmeta/precision_cue_assemble.h"
#include "djmeta/precision_cue_studio_handoff.h"
#include "djmeta/precision_cue_optional_provider_import.h"
#include "djmeta/precision_cue_disc_choices.h"
#include "djmeta/precision_cue_mapping_undo.h"
#include "djmeta/precision_cue_boundary_audit.h"
#include "djmeta/precision_cue_reference_diff.h"
#include "djmeta/precision_cue_physical_bounds.h"
#include "djmeta/precision_cue_apple.h"
#include "djmeta/precision_cue_apple_http.h"
#include "djmeta/precision_cue_apple_link.h"
#include "djmeta/precision_cue_deezer.h"
#include "djmeta/precision_cue_deezer_link.h"
#include "djmeta/precision_cue_deezer_http.h"
#include "djmeta/precision_cue_match.h"
#include "djmeta/precision_cue_source_consensus.h"
#include "djmeta/precision_cue_match_diagnostics.h"
#include "djmeta/precision_cue_apple_selection.h"
#include "djmeta/precision_cue_request_revision.h"
#include "djmeta/precision_cue_lookup_budget.h"
#include "djmeta/precision_cue_filename.h"
#include "djmeta/precision_cue_write_preflight.h"
#include "djmeta/precision_cue_foobar_path.h"
#include "djmeta/precision_cue_external_inspect.h"
#include "djmeta/precision_cue_external_host_review.h"
#include "djmeta/precision_cue_selected_sources.h"
#include "djmeta/precision_cue_external_create.h"
#include "djmeta/precision_cue_external_batch.h"
#include "djmeta/precision_cue_embedded_inventory.h"
#include "djmeta/precision_cue_embedded_crosscheck.h"
#include "djmeta/precision_cue_id3_file_preview.h"
#include "djmeta/precision_cue_window_geometry.h"
#include "metadata_adapter.h"
#include <SDK/cfg_var.h>
#include <SDK/filesystem.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <functional>
#ifdef MMS_DIALOG_DISPATCH_QA
#include <locale>
#include <fstream>
#include <source_location>
#endif
#include <limits>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <stop_token>
#include <thread>
#include <vector>

namespace djmeta_foobar {
namespace {

constexpr UINT_PTR kPollTimer = 9001;
constexpr unsigned kPrecisionMappingUndoCommand=41550u;
constexpr unsigned kPrecisionMappingRedoCommand=41551u;
constexpr unsigned kPrecisionMappingSwapCommand=41552u;
HWND g_precision_workspace = nullptr; // Only accessed from foobar's UI thread.

struct LocalFile {
    std::string basename;
    std::int64_t duration_ms = 0;
    std::filesystem::path physical_absolute_path;
    djmeta::precision_cue_external_detail::PhysicalSourceFingerprint snapshot;
    djmeta::PrecisionCueEmbeddedTextObservation embedded_text;
    djmeta::PrecisionCueEmbeddedCrosscheck embedded_crosscheck;
    // Only the original physical subsong-0 handle, never a virtual CUE handle.
    std::optional<metadb_handle_ptr> host_handle{};
    // Captured parent source ordinal, preserved through basename sorting.
    std::size_t studio_source_index=static_cast<std::size_t>(-1);
};

enum class PrecisionCueJobKind { AppleSearch, AppleLookup, DeezerSearch };

struct LookupJob {
    std::atomic<bool> ready{false};
    djmeta::PrecisionCueRelease release;
    std::vector<djmeta::ApplePrecisionCueAlbumHit> hits;
    std::optional<djmeta::ApplePrecisionCueAlbumHit> selected_album;
    PrecisionCueJobKind kind = PrecisionCueJobKind::AppleLookup;
    std::optional<djmeta::PrecisionCueRelease> deezer_reference;
    std::string error;
    std::jthread worker;
};

// Own workers independently from the dialog. Closing the modeless window
// must NEVER join a network thread on the foobar UI thread, and workers
// must NEVER post to stale/reused HWNDs or access foobar SDK objects.
// Finished jobs are collected at next launch, outstanding jobs joined
// only during process/component teardown.
struct LookupJobPool {
    std::vector<std::shared_ptr<LookupJob>> jobs;
    ~LookupJobPool() {
        // A worker captures its own shared state. Join BEFORE removing the
        // pool's ownership so its final reference can never disappear on
        // that same worker thread (which would self-join/terminate).
        for (const auto& job : jobs) {
            if (job->worker.joinable()) job->worker.join();
        }
    }
};
LookupJobPool g_lookup_pool;

void reap_finished_jobs() {
    auto& jobs = g_lookup_pool.jobs;
    jobs.erase(
        std::remove_if(jobs.begin(), jobs.end(),
            [](const std::shared_ptr<LookupJob>& job) {
                if (!job->ready.load(std::memory_order_acquire)) return false;
                if (job->worker.joinable()) job->worker.join();
                return true;
            }),
        jobs.end());
}

void require_lookup_slot() {
    // All callers run on foobar's UI thread. Never join a live HTTP worker.
    reap_finished_jobs();
    // Allocate bounded capacity before starting a worker; later push_back
    // cannot reallocate or dispose of a self-owned std::jthread.
    g_lookup_pool.jobs.reserve(djmeta::kPrecisionCueMaxOutstandingLookups);
    if (!djmeta::precision_cue_lookup_slot_available(g_lookup_pool.jobs.size()))
        throw std::runtime_error(
            "Four Precision CUE catalog lookups are still running. "
            "Retry once an earlier request completes. Nothing was changed.");
}

struct DiscMappingUndo {
    struct Source {
        std::string basename;
        std::int64_t duration_ms=0;
        std::filesystem::path path;
        djmeta::precision_cue_external_detail::PhysicalSourceFingerprint snapshot;
    };
    std::vector<std::size_t> previous,applied;
    djmeta::PrecisionCueRelease release;
    std::vector<Source> sources;
};

struct Workspace {
    struct ControlAnchor {
        int id = 0;
        unsigned flags = 0;
        RECT original{};
    };
    std::array<ControlAnchor, 24> anchors{};
    int initial_client_width = 0;
    int initial_client_height = 0;
    int min_window_width = 0;
    int min_window_height = 0;
    HWND dialog = nullptr;
    bool retired=false; // Terminal HWND lifetime, even while a dispatch lease survives.
    bool completing_lookup=false;
    bool rendering_candidate=false;
    bool copying_cue=false; // One explicit clipboard action until its native callbacks unwind.
    bool mapping_menu_open=false; // One modal native popup; dispatch only its captured context.
    std::size_t review_revision=0; // Every review invalidation retires an in-flight render.
    std::size_t action_revision=0; // Native disc selection and consent changes.
    HWND tooltips = nullptr;
    NativeQueryKeyboardState query_keyboard;
    NativeQueryKeyboardState album_keyboard;
    fb2k::CCoreDarkModeHooks dark;
    std::vector<LocalFile> files;
    std::shared_ptr<LookupJob> job;
    std::optional<djmeta::PrecisionCueRelease> release;
    std::vector<std::size_t> reviewed_mapping; // file-count sentinel = unassigned
    std::optional<DiscMappingUndo> mapping_undo; // One mapping edit only; never saved consent.
    std::optional<DiscMappingUndo> mapping_redo; // Only the inverse of the last successful Undo.
    std::vector<std::string> reviewed_cues; // Only after manual mapping preview.
    std::optional<djmeta::PrecisionCueStudioHandoff> structured_review;
    // Exact read-only sibling observations used in that same report.
    std::vector<djmeta::PrecisionCueExistingTargetInspection> structured_targets;
    std::vector<std::size_t> structured_source_ordinals;
    std::wstring disc_report_text; // Exact rendered read-only report, never a CUE postimage.
    std::vector<std::size_t> disc_report_positions; // UTF-16 offsets captured during rendering.
    std::vector<std::size_t> track_report_positions; // same order as structured rows
    std::vector<std::size_t> track_view_order; // filtered native rows -> structured rows
    bool track_navigation_busy=false;
    bool track_table_initialized=false;
    const char* track_table_stage="not initialized"; // Path-free native diagnostic, static literal.
    int track_table_diagnostic_row=-1;
    int track_table_diagnostic_column=-1;
    djmeta::ReviewGridLayout<8> track_grid=default_precision_track_grid_layout();
    int track_sort_column=-1; // -1 uses the existing view/filter order.
    bool track_sort_descending=false;
    std::vector<std::optional<djmeta::PrecisionCueReviewedExternalCreate>> reviewed_exports;
    std::string lookup_url; // Input bound to the asynchronous provider request.
    std::string search_query;
    std::vector<djmeta::ApplePrecisionCueAlbumHit> search_hits;
    std::optional<djmeta::PrecisionCueRelease> deezer_reference;
    StudioCueReviewCheck studio_review_check;
    StudioCuePreviewNotice studio_preview_notice;
    std::size_t history_preview_sequence=0; // Current report only; never restores consent.
    bool reviewed_preview_ready = false;
    std::optional<djmeta::PrecisionCueRelease> reviewed_release;
    std::optional<djmeta::PrecisionCueRelease> reviewed_reference;
    std::vector<djmeta::PrecisionCueOptionalSource> optional_sources;
    std::vector<djmeta::PrecisionCueOptionalSource> reviewed_optional_sources;
    std::optional<djmeta::PrecisionCueRelease> optional_basis;
    bool editing_optional_sources=false;
    std::wstring retired_review_reason;
    djmeta::PrecisionCueRequestRevision input_revision;
};
std::shared_ptr<Workspace> g_pending_workspace; // Main thread, until WM_INITDIALOG.
std::shared_ptr<Workspace> g_precision_owner; // One owned child; active dispatches pin it.

bool precision_workspace_is_current(HWND dialog,const Workspace* owner) noexcept {
    return owner && g_precision_owner.get()==owner && !owner->retired &&
        IsWindow(dialog) && g_precision_workspace==dialog &&
        GetWindowLongPtrW(dialog,GWLP_USERDATA)==reinterpret_cast<LONG_PTR>(owner);
}
bool precision_lookup_owned(const Workspace& state,const LookupJob& job) noexcept {
    return precision_workspace_is_current(state.dialog,&state) && state.job.get()==&job;
}
bool precision_lookup_current(const Workspace& state,const LookupJob& job) noexcept {
    return precision_lookup_owned(state,job) && state.input_revision.request_is_current();
}


// Anchors use the original dialog-template pixel geometry, so resizing never
// accumulates rounding drift. No SDK objects or media files are touched.
constexpr unsigned kGrowWidth = 1, kGrowHeight = 2;
constexpr unsigned kShiftX = 4, kShiftY = 8;
constexpr unsigned kGrowHalfHeight = 16, kShiftHalfY = 32, kGrowRemainingHeight = 64;

// Precision CUE uses the same native font/COMBOBOXINFO metrics as the
// outer Studio controls. Labels have stable IDs, not ambiguous IDC_STATIC.
void align_precision_form(Workspace& state) noexcept {
    const auto lease=g_precision_owner;
    const auto dialog=state.dialog;
    const auto current=[&] { return lease.get()==&state &&
        precision_workspace_is_current(dialog,&state); };
    if(!current()) return;
    align_native_edit_to_action(dialog,IDC_PRECISION_APPLE_LINK,IDC_PRECISION_SEARCH);
    if(!current()) return;
    align_native_action_row(dialog,IDC_PRECISION_ALBUM_RESULTS,IDC_PRECISION_LOOKUP,true);
    if(!current()) return;
    align_native_action_row(dialog,IDC_PRECISION_DISC_PICKER,IDC_PRECISION_ASSIGN_DISC,true);
    if(!current()) return;
    align_native_action_row(dialog,IDC_PRECISION_MP3_PICKER,IDC_PRECISION_ASSIGN_DISC,true);
    if(!current()) return;
    constexpr std::array<std::pair<int,int>,6> labels{{
        {IDC_PRECISION_QUERY_LABEL,IDC_PRECISION_APPLE_LINK},
        {IDC_PRECISION_ALBUM_LABEL,IDC_PRECISION_ALBUM_RESULTS},
        {IDC_PRECISION_DISC_LABEL,IDC_PRECISION_DISC_PICKER},
        {IDC_PRECISION_MP3_LABEL,IDC_PRECISION_MP3_PICKER},
        {IDC_PRECISION_FILTER_LABEL,IDC_PRECISION_TRACK_FILTER},
        {IDC_PRECISION_PICKER_LABEL,IDC_PRECISION_TRACK_PICKER}
    }};
    for(const auto& [label,input]:labels) {
        align_label_to_input(dialog,label,input);
        if(!current()) return;
    }
}

void capture_precision_window_layout(Workspace& state) noexcept {
    RECT client{}, outer{};
    if (!GetClientRect(state.dialog, &client) ||
        !GetWindowRect(state.dialog, &outer)) return;
    state.initial_client_width = client.right - client.left;
    state.initial_client_height = client.bottom - client.top;
    state.min_window_width = outer.right - outer.left;
    state.min_window_height = outer.bottom - outer.top;
    const std::array<std::pair<int, unsigned>, 24> controls{{
        {IDC_PRECISION_APPLE_LINK, kGrowWidth},
        {IDC_PRECISION_SEARCH, kShiftX},
        {IDC_PRECISION_ALBUM_RESULTS, kGrowWidth},
        {IDC_PRECISION_LOOKUP, kShiftX},
        {IDC_PRECISION_SOURCE_HINT, kGrowWidth},
        {IDC_PRECISION_CANCEL_LOOKUP, kShiftX},
        {IDC_PRECISION_MP3_PICKER, kGrowWidth},
        {IDC_PRECISION_ASSIGN_DISC, kShiftX},
        {IDC_PRECISION_CLEAR_DISC, kShiftX},
        {IDC_PRECISION_MAPPING_ACTIONS, kShiftX},
        // Status occupies the free space before the right-anchored actions.
        {IDC_PRECISION_TRACK_STATUS, kGrowWidth},
        {IDC_PRECISION_FILTER_LABEL, 0},
        {IDC_PRECISION_TRACK_PICKER, kGrowWidth},
        {IDC_PRECISION_TRACK_TABLE, kGrowWidth | kGrowHalfHeight},
        {IDC_PRECISION_PREVIEW_TEXT, kGrowWidth | kShiftHalfY | kGrowRemainingHeight},
        {IDC_PRECISION_EDITION_CONFIRMED, kGrowWidth | kShiftY},
        {IDC_PRECISION_OPTIONAL_IMPORT, kShiftY},
        {IDC_PRECISION_OPTIONAL_CLEAR, kShiftY},
        {IDC_PRECISION_OPTIONAL_FORMAT, kShiftY},
        {IDC_PRECISION_OPTIONAL_STATUS, kGrowWidth | kShiftY},
        {IDC_PRECISION_COPY_CUE, kShiftX | kShiftY},
        {IDC_PRECISION_SAVE_CUE, kShiftX | kShiftY},
        {IDC_PRECISION_SAVE_ALL_CUES, kShiftX | kShiftY},
        {IDCANCEL, kShiftX | kShiftY}
    }};
    for (std::size_t i = 0; i < controls.size(); ++i) {
        auto& item = state.anchors[i];
        item.id = controls[i].first;
        item.flags = controls[i].second;
        const HWND child = GetDlgItem(state.dialog, item.id);
        if (!child) continue;
        RECT rect{};
        if (!GetWindowRect(child, &rect)) continue;
        MapWindowPoints(HWND_DESKTOP, state.dialog,
            reinterpret_cast<POINT*>(&rect), 2);
        item.original = rect;
    }
}

void resize_precision_window_controls(Workspace& state) noexcept {
    const auto lease=g_precision_owner;
    const auto dialog=state.dialog;
    const auto current=[&] { return lease.get()==&state &&
        precision_workspace_is_current(dialog,&state); };
    if (!current() || state.initial_client_width <= 0 || state.initial_client_height <= 0)
        return;
    RECT client{};
    if (!GetClientRect(state.dialog, &client)) return;
    const int dx = client.right - client.left - state.initial_client_width;
    const int dy = client.bottom - client.top - state.initial_client_height;
    for (const auto& item : state.anchors) {
        const HWND child = GetDlgItem(state.dialog, item.id);
        if (!child || item.original.right <= item.original.left ||
            item.original.bottom <= item.original.top) continue;
        const int x = item.original.left + ((item.flags & kShiftX) ? dx : 0);
        const int y = item.original.top + ((item.flags & kShiftY) ? dy : 0) +
            ((item.flags & kShiftHalfY) ? dy/2 : 0);
        const int width = item.original.right - item.original.left +
            ((item.flags & kGrowWidth) ? dx : 0);
        const int height = item.original.bottom - item.original.top +
            ((item.flags & kGrowHeight) ? dy : 0) +
            ((item.flags & kGrowHalfHeight) ? dy/2 : 0) +
            ((item.flags & kGrowRemainingHeight) ? dy-dy/2 : 0);
        if (width > 0 && height > 0)
            SetWindowPos(child, nullptr, x, y, width, height,
                SWP_NOACTIVATE | SWP_NOZORDER);
        if(!current()) return;
    }
    align_precision_form(state);
}

// Native tooltips are bound to the actual production HWNDs and remain valid
// for the modeless window lifetime. No provider or media access.
void install_precision_tooltips(Workspace& state) noexcept {
    INITCOMMONCONTROLSEX init{sizeof(init), ICC_WIN95_CLASSES};
    if (!InitCommonControlsEx(&init)) return;
    // Use Studio's active-window help behavior. The embedded page must
    // not keep an always-on-top tooltip over another foobar window.
    const HWND tip = CreateWindowExW(0, TOOLTIPS_CLASSW, nullptr,
        WS_POPUP | TTS_NOPREFIX, 0, 0, 0, 0,
        state.dialog, nullptr, core_api::get_my_instance(), nullptr);
    if (!tip) return;
    SendMessageW(tip, TTM_SETMAXTIPWIDTH, 0,
        MulDiv(360,native_window_dpi(state.dialog),96));
    SendMessageW(tip,TTM_SETDELAYTIME,TTDT_INITIAL,600);
    SendMessageW(tip,TTM_SETDELAYTIME,TTDT_RESHOW,200);
    SendMessageW(tip,TTM_SETDELAYTIME,TTDT_AUTOPOP,5200);
    static constexpr std::array<std::pair<int, const wchar_t*>, 26> hints{{
        {IDC_PRECISION_APPLE_LINK, L"Enter an exact Apple/Deezer album URL or artist and album search terms. Enter searches text or looks up a URL; Escape cancels a lookup or returns to Find. IME and modifier chords do not start requests."},
        {IDC_PRECISION_ALBUM_RESULTS, L"Select one exact album edition. Enter on the closed list looks up that candidate; Enter/Escape in the open list only accepts/cancels its selection. No CUE is approved or written."},
        {IDC_PRECISION_SEARCH, L"Search the official Apple album catalog; select the exact edition."},
        {IDC_PRECISION_LOOKUP, L"Read the selected release tracklist. No CUE or audio is written."},
        {IDC_PRECISION_CANCEL_LOOKUP, L"Discard pending results. In-flight HTTPS may finish in the background."},
        {IDC_PRECISION_SOURCE_HINT, L"Current readiness or blocker. Review the exact album, assignments and source evidence again if stale. This is not permission to write."},
        {IDC_PRECISION_TRACK_STATUS, L"Shows disc assignment progress only. A complete mapping still needs a reviewed preview and exact edition confirmation."},
        {IDC_PRECISION_PREVIEW_TEXT, L"Read-only timing and mapping evidence. Review the full report before confirming the exact edition. Displayed timings are not sample-exact audio proof."},
        {IDC_PRECISION_OPTIONAL_STATUS, L"Number of reviewed offline reference releases. References are advisory; missing references are not guessed."},
        {IDC_PRECISION_DISC_PICKER, L"Choose a disc to reveal its physical MP3 and exact section in the current read-only report. Navigation never changes assignments, confirms an edition or writes a CUE. Right-click or Shift+F10 offers Undo/Redo or Swap with the selected MP3's assigned disc; review and confirmation must be repeated."},
        {IDC_PRECISION_MP3_PICKER, L"Before a reviewed CUE is active, selecting an MP3 shows captured millisecond durations and compatible completion choices in the read-only report. Selection does not assign a file or confirm an edition. A current reviewed CUE is retained until Assign or Clear. Right-click or Shift+F10 offers mapping-only Undo/Redo or Swap with the disc using the selected MP3. Swap discards preview and confirmation."},
        {IDC_PRECISION_ASSIGN_DISC, L"Explicitly assign the selected MP3 to the selected disc. The complete mapping must remain possible. This discards the previous CUE preview and edition confirmation; duration compatibility alone does not prove disc identity."},
        {IDC_PRECISION_PREVIEW_ASSIGNED, L"Review every physical MP3-to-disc assignment before export."},
        {IDC_PRECISION_CLEAR_DISC, L"Remove only the selected disc-to-MP3 assignment in memory, so that MP3 can be reassigned. Discard the CUE preview and edition confirmation; other assignments and source files stay unchanged. Choose an assigned disc first."},
        {IDC_PRECISION_MAPPING_ACTIONS, L"Undo, Redo or Swap disc assignments. Only current mapping edits are available. Each successful edit discards the old preview and edition confirmation. No files are changed."},
        {IDC_PRECISION_TRACK_FILTER, L"Filter or order the selected disc by CUE findings or catalog differences. Nonzero coarse catalog differences are not proof of a frame mismatch. Missing references are separate. The full report and CUE bytes remain unchanged."},
        {IDC_PRECISION_TRACK_PICKER, L"Choose a track to jump to its exact captured timing and reference evidence. Does not change disc assignment, edition confirmation or Copy/Save readiness."},
        {IDC_PRECISION_TRACK_TABLE, L"Select a track for its full timing evidence below. Click column headings to sort; click again to reverse. Drag headings to reorder and resize columns; display layout is remembered in this foobar profile. Provider columns show duration differences from Apple in ms, n/a means absent and ! marks an advisory finding. Coarse catalog values are not frame or audio proof."},
        {IDC_PRECISION_OPTIONAL_IMPORT, L"Import one complete, explicitly reviewed Spotify or Amazon offline release from clipboard. Use Copy format for the tab-separated template. No online requests or audio access. Re-preview the mapping after import."},
        {IDC_PRECISION_OPTIONAL_CLEAR, L"Remove all optional offline references from this album. Previous preview and edition confirmation are discarded. No files change."},
        {IDC_PRECISION_OPTIONAL_FORMAT, L"Copy a synthetic tab-separated format template. Replace every example field with independently reviewed release evidence. No provider data is fetched."},
        {IDC_PRECISION_EDITION_CONFIRMED, L"Confirm the exact mixed edition; not permission to overwrite audio or tags."},
        {IDC_PRECISION_COPY_CUE, L"Copy only the current reviewed edition, tracklist and disc mapping. Changed facts require Preview again. Clipboard only; this never creates a file."},
        {IDCANCEL, L"Return to Find in Studio. CUE input and review remain available in the Precision CUE tab; Escape cancels a pending lookup first."},
        {IDC_PRECISION_SAVE_CUE, L"External CUE publication is locked pending separate owner release and host qualification. Copy reviewed text instead."},
        {IDC_PRECISION_SAVE_ALL_CUES, L"External CUE batch publication is locked pending separate owner release and host qualification."}
    }};
    for (const auto& [id, message] : hints) {
        const HWND control = GetDlgItem(state.dialog, id);
        if (!control) { DestroyWindow(tip); return; }
        TOOLINFOW tool{};
        tool.cbSize = sizeof(tool);
        tool.uFlags = TTF_IDISHWND | TTF_SUBCLASS;
        tool.hwnd = state.dialog;
        tool.uId = reinterpret_cast<UINT_PTR>(control);
        tool.lpszText = const_cast<LPWSTR>(message);
        if (!SendMessageW(tip, TTM_ADDTOOLW, 0,
                reinterpret_cast<LPARAM>(&tool))) {
            DestroyWindow(tip);
            return;
        }
    }
    state.tooltips = tip;
}

// The child owns its help popup and the native track table may own an
// additional infotip. Reuse Studio's one dismissal policy, never a timer.
void dismiss_precision_tooltips(Workspace& state) noexcept {
    if(!precision_workspace_is_current(state.dialog,&state)) return;
    native_workspace_pop_tooltips(state.tooltips,
        {GetDlgItem(state.dialog,IDC_PRECISION_TRACK_TABLE)});
}

std::wstring from_utf8(std::string_view value) {
    if (value.empty()) return {};
    if (value.size() > static_cast<std::size_t>((std::numeric_limits<int>::max)()))
        throw std::invalid_argument("Invalid Unicode length");
    const int bytes = static_cast<int>(value.size());
    const int needed = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS,
        value.data(), bytes, nullptr, 0);
    if (needed <= 0) throw std::invalid_argument("Invalid Unicode text");
    std::wstring output(static_cast<std::size_t>(needed), L'\0');
    if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS,
        value.data(), bytes, output.data(), needed) != needed)
        throw std::invalid_argument("Invalid Unicode conversion");
    return output;
}

std::string to_utf8(std::wstring_view value) {
    if (value.empty()) return {};
    if (value.size() > static_cast<std::size_t>((std::numeric_limits<int>::max)()))
        throw std::invalid_argument("Invalid Unicode input length");
    const int chars = static_cast<int>(value.size());
    const int needed = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS,
        value.data(), chars, nullptr, 0, nullptr, nullptr);
    if (needed <= 0) throw std::invalid_argument("Invalid Unicode input");
    std::string output(static_cast<std::size_t>(needed), '\0');
    if (WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS,
        value.data(), chars, output.data(), needed, nullptr, nullptr) != needed)
        throw std::invalid_argument("Invalid Unicode conversion");
    return output;
}

std::wstring url_entry(HWND dialog) {
    const HWND child = GetDlgItem(dialog, IDC_PRECISION_APPLE_LINK);
    if (!child) throw std::runtime_error("Apple Music URL field is missing");
    const int length = GetWindowTextLengthW(child);
    if (length <= 0 || length > 512)
        throw std::invalid_argument("Enter one Apple Music album URL (up to 512 characters)");
    std::wstring value(static_cast<std::size_t>(length) + 1, L'\0');
    const int written = GetWindowTextW(child, value.data(), length + 1);
    if (written != length) throw std::runtime_error("Could not read album URL");
    value.resize(static_cast<std::size_t>(written));
    return value;
}

// Status is derived from the current in-memory mapping, not a second
// readiness flag. Counts describe assignments only, not validated sources,
// edition consent or permission to write.
std::wstring precision_mapping_progress_text(const Workspace& state) {
    if(state.job && !state.completing_lookup) return L"Lookup running. Cancel or wait.";
    if(!state.release) return state.search_hits.empty()
        ?L"Search for an album to begin.":L"Choose the exact album, then look up.";
    const auto total=state.files.size();
    if(total==0 || total>8 || state.release->tracks.empty() ||
       state.release->tracks.back().disc_number!=total ||
       state.reviewed_mapping.size()!=total)
        return L"Mapping unavailable. Review album.";
    std::array<bool,8> seen{};
    std::size_t assigned=0;
    for(const auto index:state.reviewed_mapping) {
        if(index==total) continue;
        if(index>total || seen[index]) return L"Mapping changed. Review again.";
        seen[index]=true;
        ++assigned;
    }
    return std::to_wstring(assigned)+L"/"+std::to_wstring(total)+L" discs assigned. "+
        (assigned==total?L"Preview mapping.":L"Choose and assign MP3s.");
}

void update_precision_mapping_progress(Workspace& state) noexcept {
    const auto lease=g_precision_owner;
    const auto dialog=state.dialog;
    if(lease.get()!=&state || !precision_workspace_is_current(dialog,&state)) return;
    const auto revision=state.review_revision,action=state.action_revision;
    try {
        const auto text=precision_mapping_progress_text(state);
        if(precision_workspace_is_current(dialog,&state) && state.review_revision==revision &&
           state.action_revision==action)
            SetDlgItemTextW(dialog,IDC_PRECISION_TRACK_STATUS,text.c_str());
    } catch(...) { /* Display feedback must never alter mapping or readiness. */ }
}

// Track controls are a view of one immutable report, never a new review.
void reset_precision_track_navigation(Workspace& state) noexcept {
    state.track_view_order.clear();
    state.track_report_positions.clear();
    // Display sort survives review invalidation; consent and row identities do not.
    const auto lease=g_precision_owner;
    if(lease.get()!=&state || state.retired) return;
    const auto dialog=state.dialog;
    const auto revision=state.review_revision;
    const auto current=[&] {
        return precision_workspace_is_current(dialog,&state) && state.review_revision==revision;
    };
    EnableWindow(GetDlgItem(dialog,IDC_PRECISION_TRACK_PICKER),FALSE);
    if(!current()) return;
    EnableWindow(GetDlgItem(dialog,IDC_PRECISION_TRACK_FILTER),FALSE);
    if(!current()) return;
    SendDlgItemMessageW(dialog,IDC_PRECISION_TRACK_PICKER,CB_RESETCONTENT,0,0);
    if(!current()) return;
    const auto table=GetDlgItem(dialog,IDC_PRECISION_TRACK_TABLE);
    EnableWindow(table,FALSE);
    if(!current()) return;
    SendMessageW(table,LVM_DELETEALLITEMS,0,0);
    if(!current()) return;
    update_precision_mapping_progress(state);
}

void show_text(HWND dialog, std::wstring_view value) {
    const std::wstring text(value);
    const auto lease=g_precision_owner;
    auto* state=reinterpret_cast<Workspace*>(GetWindowLongPtrW(dialog,GWLP_USERDATA));
    const auto revision=state && lease.get()==state?state->review_revision:0;
    if(state && lease.get()==state) {
        state->history_preview_sequence=0;
        state->structured_review.reset();
        state->structured_targets.clear();
        state->structured_source_ordinals.clear();
        state->disc_report_text.clear();
        state->disc_report_positions.clear();
        state->track_view_order.clear(); state->track_report_positions.clear();
    }
    SetDlgItemTextW(dialog, IDC_PRECISION_PREVIEW_TEXT, text.c_str());
    if(state && lease.get()==state && precision_workspace_is_current(dialog,state) &&
       state->review_revision==revision) reset_precision_track_navigation(*state);
}

std::vector<LocalFile> capture_files(metadb_handle_list_cref handles,
    const std::vector<std::size_t>& source_ids) {
    if(source_ids.size()!=handles.get_count() ||
       std::set<std::size_t>(source_ids.begin(),source_ids.end()).size()!=source_ids.size() ||
       std::find(source_ids.begin(),source_ids.end(),static_cast<std::size_t>(-1))!=source_ids.end())
        throw std::invalid_argument("Studio physical source ordinals are unavailable or ambiguous");
    if (handles.get_count() < 1 || handles.get_count() > 8)
        throw std::invalid_argument("Select between one and eight physical continuous-mix MP3 files");
    std::vector<LocalFile> out;
    for (t_size index = 0; index < handles.get_count(); ++index) {
        const auto& handle = handles[index];
        if (handle->get_subsong_index() != 0)
            throw std::invalid_argument("Select physical MP3 files, not virtual CUE subsongs");
        // foobar2000 2.25+ may use file-relative:// in a portable host.
        // NEVER interpret it relative to the process cwd or to a guessed
        // profile folder. Only foobar's own filesystem_v3 provider may resolve
        // it to an actual native path, followed by the SAME strict physical,
        // canonical and file-identity checks as an ordinary file:// source.
        pfc::string8 resolved_native;
        const bool native_ok=filesystem::g_get_native_path(
            handle->get_path(),resolved_native);
        const auto parsed=native_ok
            ? djmeta::precision_cue_foobar_local_windows_mp3_path(
                  resolved_native.get_ptr())
            : std::optional<std::string>{};
        if (!parsed) {
            // A context-menu command may receive another playlist entry than
            // its nominal CLI argument. Report only the type and URI form;
            // never expose a user's physical path in diagnostics.
            const std::string_view selected(
                native_ok ? resolved_native.get_ptr():handle->get_path());
            const auto suffix = selected.size() >= 4
                ? selected.substr(selected.size() - 4) : std::string_view{};
            const bool mp3 = suffix == ".mp3" || suffix == ".MP3";
            const bool wav = suffix == ".wav" || suffix == ".WAV";
            const auto path_form = djmeta::precision_cue_foobar_path_form(selected);
            // Diagnostic categories are deliberately path-free. In a real
            // foobar /context_command run, a failed selection must be
            // distinguishable from a malformed synthetic fixture without
            // publishing any user's filesystem paths or filenames.
            const auto drive_letter = [](char c) {
                return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
            };
            const bool drive_absolute = selected.size() >= 3 &&
                drive_letter(selected[0]) && selected[1] == ':' &&
                (selected[2] == '/' || selected[2] == '\\');
            const auto last_sep = selected.find_last_of("/\\");
            const auto basename = selected.substr(
                last_sep == std::string_view::npos ? 0 : last_sep + 1);
            const bool safe_basename =
                djmeta::precision_cue_safe_mp3_basename(basename);
            const bool percent_escape = selected.find('%') != std::string_view::npos;
            const bool quote = selected.find('"') != std::string_view::npos;
            const bool trailing_separator = !selected.empty() &&
                (selected.back() == '/' || selected.back() == '\\');
            throw std::invalid_argument(
                std::string("Precision CUE requires a physical local drive MP3 path. "
                            "Host selection: ") +
                (mp3 ? "MP3" : wav ? "WAV" : "other format") +
                " (path form=" + std::string(path_form) +
                (drive_absolute ? ", absolute drive" : ", no absolute drive") +
                (safe_basename ? ", safe basename" : ", invalid basename") +
                ", scheme=" + std::string(djmeta::precision_cue_foobar_scheme_kind(selected)) +
                ", scheme-token=" + djmeta::precision_cue_foobar_safe_scheme_token(selected) +
                (percent_escape ? ", percent escape" : ", no percent escape") +
                (quote ? ", quoted" : ", unquoted") +
                (trailing_separator ? ", trailing separator)" : ", no trailing separator)"));
        }
        const auto source_path = djmeta::precision_cue_external_detail::utf8_path(*parsed);
        std::error_code ec;
        const auto canonical = std::filesystem::canonical(source_path, ec);
        if (ec || canonical != source_path.lexically_normal())
            throw std::invalid_argument(
                "Physical MP3 path could not be qualified (symlinks/aliases unsupported)");
        const auto last_sep = parsed->find_last_of("/\\");
        const std::string name = parsed->substr(last_sep + 1);
        const auto physical = djmeta::precision_cue_external_detail::physical_source_snapshot(
            canonical, canonical.parent_path(), name);
        if (!physical)
            throw std::invalid_argument("Physical MP3 identity could not be verified");
        const double seconds = handle->get_length();
        const auto duration = std::isfinite(seconds) && seconds > 0 &&
            seconds < 24 * 60 * 60
            ? static_cast<std::int64_t>(std::llround(seconds * 1000.0)) : 0;
        // Read the physical file_info metadata, never a virtual CUE subsong.
        // The inventory is diagnostic only; no embedded writer is reachable.
        const auto info_ref = handle->get_info_ref();
        const auto metadata = metadata_from_file_info(info_ref->info());
        const auto embedded = djmeta::inspect_precision_cue_embedded_text(metadata);
        // Independently inspect only bounded ID3v2/APEv2 metadata. A mismatch
        // between foobar's physical tag view and the container is review-only.
        const auto raw_embedded = djmeta::inspect_precision_cue_embedded_file(
            canonical, djmeta::PrecisionCueEmbeddedCarrier::Mp3);
        if (!djmeta::precision_cue_external_detail::physical_source_unchanged(
                *physical, canonical, canonical.parent_path(), name))
            throw std::invalid_argument(
                "Physical MP3 changed during metadata inspection; select it again");
        const auto crosscheck = djmeta::crosscheck_precision_cue_embedded(
            embedded, raw_embedded);
        out.push_back({name, duration, canonical, *physical, embedded, crosscheck,
                       std::optional<metadb_handle_ptr>{handle},source_ids[index]});
    }
    // Deterministic ordering; this is a PROPOSAL and never a verified
    // disc-to-file mapping. The UI must display each chosen basename.
    std::sort(out.begin(), out.end(), [](const LocalFile& a, const LocalFile& b) {
        return a.basename < b.basename;
    });
    // Distinct canonical names may be hardlinks to ONE physical mix.
    // Refuse aliases and ambiguous displayed names before album lookup.
    std::vector<djmeta::PrecisionCuePhysicalSelectionEvidence> evidence;
    evidence.reserve(out.size());
    for (const auto& file : out)
        evidence.push_back({file.basename, file.snapshot.volume_id,
                            file.snapshot.file_id});
    using SourceState = djmeta::PrecisionCuePhysicalSelectionState;
    switch (djmeta::validate_precision_cue_physical_selection(evidence)) {
    case SourceState::Qualified: break;
    case SourceState::DuplicatePhysicalIdentity:
        throw std::invalid_argument(
            "One physical MP3 appears more than once (hardlink or alias)");
    case SourceState::AmbiguousBasename:
        throw std::invalid_argument(
            "Duplicate or case-ambiguous MP3 basenames cannot be mapped");
    case SourceState::InvalidSource:
        throw std::invalid_argument(
            "Selected physical MP3 identities are incomplete or invalid");
    }
    return out;
}

std::vector<std::int64_t> provider_disc_totals(
    const djmeta::PrecisionCueRelease& release, std::size_t count) {
    if (count == 0 || count > 8)
        throw std::invalid_argument("Invalid provider disc count");
    std::vector<std::int64_t> totals(count, 0);
    for (const auto& track : release.tracks) {
        if (track.disc_number == 0 || track.disc_number > count ||
            track.duration_ms <= 0 ||
            track.duration_ms > 86400000LL - totals[track.disc_number - 1])
            throw std::invalid_argument("Invalid provider disc duration");
        totals[track.disc_number - 1] += track.duration_ms;
    }
    return totals;
}

void invalidate_cue_copy(Workspace& state) {
    ++state.review_revision;
    state.history_preview_sequence=0;
    state.structured_review.reset();
    state.structured_targets.clear();
    state.structured_source_ordinals.clear();
    state.disc_report_text.clear();
    state.disc_report_positions.clear();
    state.reviewed_cues.clear();
    state.reviewed_exports.clear();
    state.reviewed_preview_ready = false;
    state.reviewed_release.reset(); state.reviewed_reference.reset();
    state.reviewed_optional_sources.clear();
    state.retired_review_reason.clear();
    const auto retired_revision=state.review_revision;
    const auto lease=g_precision_owner;
    const auto dialog=state.dialog;
    const auto current=[&] { return lease.get()==&state &&
        precision_workspace_is_current(dialog,&state) && state.review_revision==retired_revision; };
    reset_precision_track_navigation(state);
    if(!current()) return;
    // Consent is bound to the exact reviewed edition and disc mapping.
    // Any invalidation requires a NEW deliberate checkbox action, even if
    // a subsequent preview happens to look similar to the previous one.
    CheckDlgButton(dialog, IDC_PRECISION_EDITION_CONFIRMED, BST_UNCHECKED);
    if(!current()) return;
    EnableWindow(GetDlgItem(dialog, IDC_PRECISION_COPY_CUE), FALSE);
    if(!current()) return;
    EnableWindow(GetDlgItem(dialog, IDC_PRECISION_SAVE_CUE), FALSE);
    if(!current()) return;
    EnableWindow(GetDlgItem(dialog, IDC_PRECISION_SAVE_ALL_CUES), FALSE);
    if(!current()) return;
    SetDlgItemTextW(dialog,IDC_PRECISION_SOURCE_HINT,L"BLOCKED: CUE preview stale or missing; review again.");
}

// An error report replaces the evidence surface. Never leave Copy/consent
// pointing at the old review after its visible and structured report is gone.
void show_error(HWND dialog, std::string_view error) {
    const auto lease=g_precision_owner;
    auto* state=lease.get();
    if(!precision_workspace_is_current(dialog,state)) return;
    const auto action=state->action_revision;
    if(state->reviewed_preview_ready) {
        const auto next_revision=state->review_revision+1;
        invalidate_cue_copy(*state);
        if(!precision_workspace_is_current(dialog,state) ||
           state->review_revision!=next_revision || state->action_revision!=action) return;
    }
    std::wstring text = L"Precision CUE: unable to produce a verified proposal.\r\n";
    text += L"Nothing was changed. Please review the exact release and local files.\r\n\r\n";
    try { text += from_utf8(error); }
    catch (...) { text += L"Unexpected or invalid provider metadata"; }
    show_text(dialog, text);
}

// Clipboard transport and the independent owner publication lock are not
// evidence changes. Keep the exact existing report/History/consent for a
// harmless failure; the next command still runs the original fresh decision.
void show_precision_operation_failure(Workspace& state,std::size_t revision,std::size_t action,
    bool preserve_review,const wchar_t* prefix,std::string_view error) {
    const auto lease=g_precision_owner;
    const auto dialog=state.dialog;
    if(lease.get()!=&state || !precision_workspace_is_current(dialog,&state) ||
       state.action_revision!=action) return;
    if(state.review_revision==revision && preserve_review &&
       state.reviewed_preview_ready && state.structured_review && !state.disc_report_text.empty()) {
        std::wstring hint=prefix;
        try { hint+=from_utf8(error); }
        catch(...) { hint+=L"Operation unavailable; retry."; }
        SetDlgItemTextW(dialog,IDC_PRECISION_SOURCE_HINT,hint.c_str());
        return;
    }
    // A dispatch may have retired exactly its own old review. Do not let an
    // older failure replace any newer successful preview or selection.
    if(state.review_revision!=revision &&
       (state.review_revision!=revision+1 || state.reviewed_preview_ready)) return;
    show_error(dialog,error);
}

void bind_precision_release_review(Workspace& state,const djmeta::PrecisionCueRelease& release) {
    state.reviewed_release=release;
    state.reviewed_reference=state.deezer_reference;
    state.reviewed_optional_sources=state.optional_sources;
    state.retired_review_reason.clear();
}

void retire_precision_release_review(Workspace& state,const wchar_t* reason) {
    invalidate_cue_copy(state);
    state.retired_review_reason=reason;
}

bool precision_release_review_current(Workspace& state) {
    const bool reference_current=state.reviewed_reference.has_value()==state.deezer_reference.has_value() &&
        (!state.reviewed_reference || djmeta::same_precision_cue_release_review(
            *state.reviewed_reference,*state.deezer_reference));
    if(!state.release || !state.reviewed_release || !reference_current ||
       !djmeta::same_precision_cue_optional_sources(state.optional_sources,state.reviewed_optional_sources) ||
       (!state.optional_sources.empty() && (!state.optional_basis ||
          !djmeta::same_precision_cue_release_review(*state.release,*state.optional_basis))) ||
       !djmeta::same_precision_cue_release_review(*state.reviewed_release,*state.release)) {
        retire_precision_release_review(state,
            L"BLOCKED: reviewed edition or source evidence changed; preview again.");
        return false;
    }
    return true;
}

const wchar_t* precision_review_mapping_blocker(const Workspace& state) {
    if(state.reviewed_exports.size()!=state.reviewed_mapping.size())
        return L"BLOCKED: reviewed disc mapping changed; review again.";
    std::vector<bool> mapped_files(state.files.size(),false);
    for(std::size_t disc=0;disc<state.reviewed_exports.size();++disc) {
        const auto file=state.reviewed_mapping[disc];
        if(file>=state.files.size() || mapped_files[file] ||
           (state.reviewed_exports[disc] &&
            (state.reviewed_exports[disc]->request.mp3_basename!=state.files[file].basename ||
             state.reviewed_exports[disc]->request.physical_mp3_absolute_path!=state.files[file].physical_absolute_path ||
             state.reviewed_exports[disc]->request.qualified_sibling_directory!=state.files[file].physical_absolute_path.parent_path())))
            return L"BLOCKED: reviewed disc mapping changed; review again.";
        mapped_files[file]=true;
    }
    return nullptr;
}

bool precision_reviewed_disc_plans_current(Workspace& state) {
    bool current=state.release.has_value();
    try {
        if(current) for(std::size_t disc=0;disc<state.reviewed_exports.size();++disc)
            if(state.reviewed_exports[disc] && djmeta::validate_precision_cue_selected_disc(
                    *state.reviewed_exports[disc],*state.release,disc)) { current=false; break; }
    } catch(...) { current=false; }
    if(!current) {
        retire_precision_release_review(state,
            L"BLOCKED: reviewed CUE no longer matches the edition; preview again.");
        return false;
    }
    return true;
}

// One read-only CUE review decision drives the original child HWND and is
// recomputed at dispatch. It cannot override the independent owner release.
struct CueReviewDecision {
    bool copy_ready = false;
    bool single_ready = false;
    bool batch_ready = false;
    std::wstring reason = L"BLOCKED: CUE review is not current.";
    bool all_postimages_current = false; // Read-only, independent of publication permission.
    std::size_t selected_disc = (std::numeric_limits<std::size_t>::max)();
};

CueReviewDecision current_cue_review_decision(Workspace& state,bool* source_review_current=nullptr) {
    if(source_review_current) *source_review_current=false;
    const auto decision_lease=g_precision_owner;
    if(decision_lease.get()!=&state || state.retired)
        return {false,false,false,L"BLOCKED: Precision CUE workspace changed."};
    const auto revision=state.review_revision;
    const auto action=state.action_revision;
    const auto current=[&] {
        return precision_workspace_is_current(state.dialog,&state) &&
            state.review_revision==revision && state.action_revision==action;
    };
    const CueReviewDecision changed{false,false,false,L"BLOCKED: CUE review or selection changed; review again."};
    // Studio blockers take precedence even before a CUE has been reviewed.
    // Paint and dispatch must explain the same current parent decision.
    try {
        if (!state.studio_review_check)
            return {false, false, false, L"BLOCKED: Studio selection unavailable."};
        const HWND dialog=state.dialog;
        const auto owner=reinterpret_cast<LONG_PTR>(&state);
        const auto check=state.studio_review_check;
        const auto blocker=check();
        if(!IsWindow(dialog) || g_precision_workspace!=dialog ||
           GetWindowLongPtrW(dialog,GWLP_USERDATA)!=owner)
            return {false,false,false,L"BLOCKED: Precision CUE workspace changed."};
        if (!current()) return changed;
        if (!blocker.empty()) return {false, false, false, blocker};
        if (!state.reviewed_preview_ready)
            return {false, false, false, state.retired_review_reason.empty()
                ?L"BLOCKED: CUE preview stale or missing; review again.":state.retired_review_reason};
        if(!precision_release_review_current(state))
            return {false,false,false,state.retired_review_reason};
        // The parent and edition are current before consent. Audit may use
        // that evidence only after its own complete source/target readback.
        if(source_review_current && current()) *source_review_current=true;
        const auto confirmed=IsDlgButtonChecked(state.dialog, IDC_PRECISION_EDITION_CONFIRMED);
        if(!current()) return changed;
        if (confirmed != BST_CHECKED)
            return {false, false, false, L"BLOCKED: confirm the reviewed edition and disc mapping."};
        for (const auto& file : state.files) {
            if (!djmeta::precision_cue_external_detail::physical_source_unchanged(
                    file.snapshot, file.physical_absolute_path,
                    file.physical_absolute_path.parent_path(), file.basename))
                return {false, false, false, L"BLOCKED: physical MP3 changed; reopen Precision CUE."};
        }
        for (const auto& reviewed : state.reviewed_exports) {
            if (!reviewed) continue;
            // The Save handlers independently hash the reviewed source before
            // confirmation. Refreshing a control only needs file and target identity.
            const auto& request = reviewed->request;
            const auto proposal = djmeta::plan_precision_cue_external_export(
                request.plan, request.mp3_basename);
            if (!proposal.eligible)
                return {false, false, false, L"BLOCKED: reviewed CUE target unavailable."};
            const auto target = request.qualified_sibling_directory /
                djmeta::precision_cue_external_detail::utf8_path(proposal.target_cue_basename);
            if (!djmeta::precision_cue_target_is_absent(target) ||
                djmeta::precision_cue_absent_target_token(target) != request.reviewed_target_snapshot_token)
                return {false, false, false, L"BLOCKED: reviewed CUE target changed."};
        }
    } catch (...) {
        // The original HWND must fail closed even if an SDK/host callback
        // throws a non-std exception during source or target revalidation.
        return {false, false, false, L"BLOCKED: physical selection or review evidence unavailable."};
    }
    if(const auto* blocker=precision_review_mapping_blocker(state))
        return {false,false,false,blocker};
    if(!precision_reviewed_disc_plans_current(state))
        return {false,false,false,state.retired_review_reason};
    const auto chosen = SendDlgItemMessageW(state.dialog, IDC_PRECISION_DISC_PICKER,
                                            CB_GETCURSEL, 0, 0);
    if(!current()) return changed;
    const bool selected = chosen != CB_ERR &&
        static_cast<std::size_t>(chosen) < state.reviewed_exports.size() &&
        state.reviewed_exports[static_cast<std::size_t>(chosen)].has_value();
    const bool complete = state.release.has_value() &&
        !state.reviewed_exports.empty() && !state.release->tracks.empty() &&
        state.release->tracks.back().disc_number == state.reviewed_exports.size() &&
        state.files.size() == state.reviewed_exports.size() &&
        state.reviewed_exports.size() == state.reviewed_mapping.size() &&
        std::all_of(state.reviewed_exports.begin(), state.reviewed_exports.end(),
                    [](const auto& item) { return item.has_value(); });
    // Clipboard readiness must match the exact reviewed postimage, not just
    // nonempty cached text that may have changed after review.
    const bool copy = selected && state.release.has_value() &&
        static_cast<std::size_t>(chosen) < state.reviewed_cues.size() &&
        !state.reviewed_cues[static_cast<std::size_t>(chosen)].empty() &&
        state.reviewed_cues[static_cast<std::size_t>(chosen)] ==
            state.reviewed_exports[static_cast<std::size_t>(chosen)]->request.plan.external_cue_utf8;
    const bool all_cue_postimages_current = complete &&
        state.reviewed_cues.size() == state.reviewed_exports.size() &&
        std::all_of(state.reviewed_exports.begin(), state.reviewed_exports.end(),
                    [&state, index = std::size_t{0}](const auto& item) mutable {
                        const auto i = index++;
                        return item && !state.reviewed_cues[i].empty() &&
                            state.reviewed_cues[i] == item->request.plan.external_cue_utf8;
                    });
    const bool single = selected && copy && djmeta::precision_cue_native_operation_allowed(
        djmeta::PrecisionCueNativeOperation::CreateExternalSingle);
    const bool batch = state.reviewed_exports.size() > 1 && all_cue_postimages_current &&
        djmeta::precision_cue_native_operation_allowed(
        djmeta::PrecisionCueNativeOperation::CreateExternalBatch);
    const wchar_t* reason = !copy
        ? (selected && state.release && static_cast<std::size_t>(chosen) < state.reviewed_cues.size() &&
             !state.reviewed_cues[static_cast<std::size_t>(chosen)].empty()
             ? L"BLOCKED: CUE text differs from reviewed postimage; review again."
             : L"BLOCKED: select a reviewed disc with valid CUE text before copying.")
        : !(single || batch)
            ? L"READY: reviewed CUE may be copied; external publication requires separate owner release."
            : L"READY: reviewed CUE; source and target snapshots are rechecked at dispatch.";
    return {copy, single, batch, reason, all_cue_postimages_current,
            selected?static_cast<std::size_t>(chosen):(std::numeric_limits<std::size_t>::max)()};
}

void update_reviewed_actions(Workspace& state) {
    const auto action_lease=g_precision_owner;
    if(action_lease.get()!=&state || state.retired) return;
    const HWND dialog=state.dialog;
    const auto owner=reinterpret_cast<LONG_PTR>(&state);
    const auto action=state.action_revision;
    const auto decision = current_cue_review_decision(state);
    if(!IsWindow(dialog) || g_precision_workspace!=dialog ||
       GetWindowLongPtrW(dialog,GWLP_USERDATA)!=owner || state.action_revision!=action) return;
    const auto revision=state.review_revision;
    const auto current=[&] {
        return precision_workspace_is_current(dialog,&state) &&
            state.review_revision==revision && state.action_revision==action;
    };
    EnableWindow(GetDlgItem(dialog, IDC_PRECISION_COPY_CUE),
                 decision.copy_ready ? TRUE : FALSE);
    if(!current()) return;
    EnableWindow(GetDlgItem(dialog, IDC_PRECISION_SAVE_CUE),
                 decision.single_ready ? TRUE : FALSE);
    if(!current()) return;
    EnableWindow(GetDlgItem(dialog, IDC_PRECISION_SAVE_ALL_CUES),
                 decision.batch_ready ? TRUE : FALSE);
    if(!current()) return;
    SetDlgItemTextW(dialog, IDC_PRECISION_SOURCE_HINT, decision.reason.c_str());
}

// Scroll the existing report; do not generate or approve a new CUE. Positions
// are captured while rendering, never found by parsing provider-controlled text.
// A replaced/truncated report cannot reuse an old native character position.
bool navigate_precision_report_position(Workspace& state,std::size_t position) noexcept {
    const auto navigation_lease=g_precision_owner;
    if(navigation_lease.get()!=&state || state.retired) return false;
    const HWND dialog=state.dialog;
    const auto revision=state.review_revision;
    const auto action=state.action_revision;
    const auto current=[&] {
        return precision_workspace_is_current(dialog,&state) &&
            state.review_revision==revision && state.action_revision==action;
    };
    if(state.disc_report_text.empty()) return false;
    try {
        const HWND report=GetDlgItem(state.dialog,IDC_PRECISION_PREVIEW_TEXT);
        const auto count=SendDlgItemMessageW(state.dialog,IDC_PRECISION_DISC_PICKER,CB_GETCOUNT,0,0);
        if(!current()) return false;
        const int length=GetWindowTextLengthW(report);
        if(!current()) return false;
        if(!report || count<0 || static_cast<std::size_t>(count)!=state.disc_report_positions.size() ||
           length<0 || length==(std::numeric_limits<int>::max)() ||
           static_cast<std::size_t>(length)!=state.disc_report_text.size() ||
           position>=state.disc_report_text.size() ||
           position>static_cast<std::size_t>((std::numeric_limits<int>::max)())) {
            invalidate_cue_copy(state);
            return false;
        }
        std::wstring actual(static_cast<std::size_t>(length)+1,L'\0');
        const int read=GetWindowTextW(report,actual.data(),length+1);
        if(!current()) return false;
        actual.resize(static_cast<std::size_t>((std::max)(0,read)));
        if(read!=length || actual!=state.disc_report_text) {
            invalidate_cue_copy(state);
            return false;
        }
        SendMessageW(report,EM_SETSEL,static_cast<WPARAM>(position),static_cast<LPARAM>(position));
        if(!current()) return false;
        SendMessageW(report,EM_SCROLLCARET,0,0); // Keep focus on the disc selector.
        return current();
    } catch(...) {
        if(current()) invalidate_cue_copy(state);
        return false;
    }
}

bool navigate_precision_disc_report(Workspace& state,std::size_t disc) noexcept {
    if(disc>=state.disc_report_positions.size()) return false;
    return navigate_precision_report_position(state,state.disc_report_positions[disc]);
}

unsigned precision_reference_priority(const djmeta::PrecisionCueStudioReviewRow& row) noexcept {
    using Ref=djmeta::PrecisionCueStudioReferenceState;
    if(row.reference_state==Ref::Unqualified || row.reference_state==Ref::ReviewRequired ||
       row.reference_has_extra_index_or_pregap || row.reference_album_metadata_conflict ||
       row.reference_track_metadata_conflict) return 0;
    if(row.reference_state==Ref::WithinOneFrameNotAudioProof) return 1;
    if(row.reference_state==Ref::NotProvided) return 2;
    return 3;
}

// One projection of the existing structured report: no second evidence store.
constexpr int kPrecisionTrackColumns=8;
using PrecisionTrackCells=std::array<std::wstring,kPrecisionTrackColumns>;

const djmeta::PrecisionCueStudioOptionalTrackEvidence* precision_optional_track(
    const djmeta::PrecisionCueStudioReviewRow& row,std::string_view provider) noexcept {
    for(const auto& item:row.optional_track_evidence)
        if(item.provider==provider) return &item;
    return nullptr;
}

// A difference is a measured catalog disagreement, not a frame-accuracy
// verdict. Advisory findings reuse the structured report classifications.
bool precision_optional_track_finding(const djmeta::PrecisionCueStudioOptionalTrackEvidence& item) noexcept {
    using Start=djmeta::PrecisionCueStudioOptionalStartState;
    return item.disc_tail_duration_disagreement || item.same_frame_duration_disagreement ||
        item.start_state==Start::WithinOneFrameReview ||
        item.start_state==Start::StartBoundaryDisagreementReview;
}
bool precision_track_has_catalog_difference(const djmeta::PrecisionCueStudioReviewRow& row) noexcept {
    if(row.signed_corroborating_track_delta_ms.value_or(0)!=0 ||
       row.signed_corroborating_start_delta_ms.value_or(0)!=0 ||
       row.signed_corroborating_cumulative_delta_ms.value_or(0)!=0) return true;
    for(const auto& item:row.optional_track_evidence)
        if(item.signed_track_duration_delta_ms!=0 ||
           item.signed_start_cumulative_delta_ms!=0 ||
           item.signed_end_cumulative_delta_ms!=0) return true;
    return false;
}
bool precision_track_has_advisory_finding(const djmeta::PrecisionCueStudioReviewRow& row) noexcept {
    if(precision_reference_priority(row)<=1) return true;
    for(const auto& item:row.optional_track_evidence)
        if(precision_optional_track_finding(item)) return true;
    return false;
}

std::optional<std::int64_t> precision_track_sort_value(
    const djmeta::PrecisionCueStudioReviewRow& row,int column) noexcept {
    switch(column) {
    case 0: return row.track_number;
    case 2: return row.cue_frame;
    case 3: return row.catalog_track_duration_ms;
    case 4: return row.signed_corroborating_track_delta_ms;
    case 5: if(const auto* item=precision_optional_track(row,"spotify"))
                return item->signed_track_duration_delta_ms;
            break;
    case 6: if(const auto* item=precision_optional_track(row,"amazon_music"))
                return item->signed_track_duration_delta_ms;
            break;
    case 7: return precision_reference_priority(row);
    }
    return std::nullopt;
}

PrecisionTrackCells precision_track_cells(const djmeta::PrecisionCueStudioReviewRow& row) {
    const auto delta=[](std::optional<std::int64_t> value) {
        if(!value) return std::wstring(L"n/a");
        return std::wstring(*value>=0?L"+":L"")+std::to_wstring(*value);
    };
    const auto optional_delta=[&](std::string_view provider) {
        const auto* item=precision_optional_track(row,provider);
        if(!item) return std::wstring(L"n/a");
        auto text=delta(item->signed_track_duration_delta_ms);
        if(item->conservative_comparison_resolution_ms>1) text+=L" (coarse)";
        if(precision_optional_track_finding(*item)) text+=L" !";
        return text;
    };
    auto deezer=delta(row.signed_corroborating_track_delta_ms);
    if(row.signed_corroborating_track_delta_ms) deezer+=L" (coarse)";
    const auto priority=precision_reference_priority(row);
    return {std::to_wstring(row.track_number),from_utf8(row.title),
        from_utf8(djmeta::cue_frame_to_index(row.cue_frame)),
        std::to_wstring(row.catalog_track_duration_ms),std::move(deezer),
        optional_delta("spotify"),optional_delta("amazon_music"),
        priority==0?L"REVIEW":priority==1?L"Within 1 frame":
        priority==2?L"No reference":L"Exact frame"};
}

bool initialize_precision_track_table(Workspace& state) {
    const auto dialog=state.dialog;
    const auto current=[&] { return precision_workspace_is_current(dialog,&state); };
    state.track_table_stage="initialize HWND";
    const auto table=GetDlgItem(dialog,IDC_PRECISION_TRACK_TABLE);
    if(!table) throw std::runtime_error("Missing native track table");
    state.track_table_stage="initialize full-row style";
    constexpr DWORD styles=LVS_EX_FULLROWSELECT|LVS_EX_HEADERDRAGDROP;
    SendMessageW(table,LVM_SETEXTENDEDLISTVIEWSTYLE,styles,styles);
    if(!current()) return false;
    const auto style=SendMessageW(table,LVM_GETEXTENDEDLISTVIEWSTYLE,0,0);
    if(!current()) return false;
    if(!(style&LVS_EX_FULLROWSELECT)) throw std::runtime_error("Missing full-row selection style");
    state.track_table_stage="initialize columns";
    constexpr std::array<const wchar_t*,kPrecisionTrackColumns> names{
        L"#",L"Track",L"CUE start",L"Apple ms",L"Deezer diff ms",L"Spotify diff ms",L"Amazon diff ms",L"Reference CUE"};
    const auto layout=state.track_grid;
    const auto dpi=native_window_dpi(table);
    for(int col=0;col<kPrecisionTrackColumns;++col) {
        LVCOLUMNW item{};
        item.mask=LVCF_TEXT|LVCF_WIDTH|LVCF_FMT|LVCF_SUBITEM;
        item.iSubItem=col;
        item.pszText=const_cast<wchar_t*>(names[col]);
        item.cx=MulDiv(layout.widths[col],dpi,96);
        item.fmt=col==1 || col==7?LVCFMT_LEFT:LVCFMT_RIGHT;
        const auto inserted=SendMessageW(table,LVM_INSERTCOLUMNW,col,reinterpret_cast<LPARAM>(&item));
        if(!current()) return false;
        if(inserted!=col) throw std::runtime_error("Cannot initialize native track table");
    }
    state.track_table_stage="restore native column order";
    const auto restored=SendMessageW(table,LVM_SETCOLUMNORDERARRAY,kPrecisionTrackColumns,
        reinterpret_cast<LPARAM>(layout.order.data()));
    if(!current()) return false;
    if(!restored) throw std::runtime_error("Cannot restore Precision CUE column order");
    state.track_table_stage="initialized";
    return true;
}

// The same native HWND is captured at close. Only bounded visual geometry
// and logical sort IDs are serialized by the shared foobar profile backend.
std::optional<djmeta::ReviewGridLayout<8>> capture_precision_track_grid(Workspace& state) {
    const auto lease=g_precision_owner;
    const auto dialog=state.dialog;
    const auto current=[&] { return lease.get()==&state &&
        precision_workspace_is_current(dialog,&state); };
    if(!current() || !state.track_table_initialized) return std::nullopt;
    const auto table=GetDlgItem(dialog,IDC_PRECISION_TRACK_TABLE);
    if(!table) return std::nullopt;
    auto layout=state.track_grid;
    const auto ordered=SendMessageW(table,LVM_GETCOLUMNORDERARRAY,kPrecisionTrackColumns,
        reinterpret_cast<LPARAM>(layout.order.data()));
    if(!current() || !ordered) return std::nullopt;
    const auto dpi=native_window_dpi(table);
    for(int col=0;col<kPrecisionTrackColumns;++col) {
        const auto width=SendMessageW(table,LVM_GETCOLUMNWIDTH,col,0);
        if(!current() || width<=0 || width>(std::numeric_limits<int>::max)()) return std::nullopt;
        layout.widths[col]=(std::clamp)(MulDiv(static_cast<int>(width),96,dpi),48,3000);
    }
    layout.visible_mask=255u;
    layout.sort_column=state.track_sort_column<0?0:state.track_sort_column;
    layout.sort_descending=state.track_sort_column>=0 && state.track_sort_descending;
    if(!djmeta::valid_review_grid_layout(layout)) return std::nullopt;
    return layout;
}

void rebuild_precision_track_navigation(Workspace& state) {
    const auto lease=g_precision_owner;
    if(lease.get()!=&state || state.retired || state.track_navigation_busy) return;
    state.track_navigation_busy=true;
    struct Busy { Workspace& state; ~Busy(){state.track_navigation_busy=false;} } busy{state};
    const HWND dialog=state.dialog;
    const auto revision=state.review_revision,action=state.action_revision;
    const auto current=[&] {
        return precision_workspace_is_current(dialog,&state) && state.review_revision==revision &&
            state.action_revision==action;
    };
    state.track_view_order.clear();
    const HWND picker=GetDlgItem(dialog,IDC_PRECISION_TRACK_PICKER);
    const HWND filter=GetDlgItem(dialog,IDC_PRECISION_TRACK_FILTER);
    const HWND table=GetDlgItem(dialog,IDC_PRECISION_TRACK_TABLE);
    if(!picker || !filter || !table || !state.track_table_initialized) {
        reset_precision_track_navigation(state);
        return;
    }
    state.track_table_diagnostic_row=-1;
    state.track_table_diagnostic_column=-1;
    state.track_table_stage="disable and clear old rows";
    EnableWindow(table,FALSE);
    if(!current()) return;
    // An already empty native table is a successful no-op. Verify the
    // postcondition rather than requiring a mutation on an empty control.
    const auto previous_count=SendMessageW(table,LVM_GETITEMCOUNT,0,0);
    if(!current()) return;
    if(previous_count<0) throw std::runtime_error("Invalid old track count");
    if(previous_count>0) {
        SendMessageW(table,LVM_DELETEALLITEMS,0,0);
        if(!current()) return;
        const auto remaining=SendMessageW(table,LVM_GETITEMCOUNT,0,0);
        if(!current()) return;
        if(remaining!=0) throw std::runtime_error("Cannot clear track table");
    }
    state.track_table_stage="reset picker";
    EnableWindow(picker,FALSE);
    if(!current()) return;
    SendMessageW(picker,CB_RESETCONTENT,0,0);
    if(!current()) return;
    if(!state.reviewed_preview_ready || !state.structured_review ||
       state.track_report_positions.size()!=state.structured_review->rows.size()) {
        EnableWindow(filter,FALSE);
        return;
    }
    state.track_table_stage="read disc and filter";
    const auto disc=SendDlgItemMessageW(dialog,IDC_PRECISION_DISC_PICKER,CB_GETCURSEL,0,0);
    if(!current()) return;
    const auto mode=SendMessageW(filter,CB_GETCURSEL,0,0);
    if(!current()) return;
    if(disc<0 || static_cast<std::size_t>(disc)>=state.disc_report_positions.size() ||
       mode<0 || mode>5) return;
    const auto& rows=state.structured_review->rows;
    std::vector<std::size_t> order;
    std::size_t disc_tracks=0;
    for(std::size_t i=0;i<rows.size();++i) {
        const auto& row=rows[i];
        if(row.disc_number!=static_cast<unsigned>(disc+1)) continue;
        ++disc_tracks;
        const auto priority=precision_reference_priority(row);
        if((mode==2 && priority>1) || (mode==3 && row.reference_state!=
            djmeta::PrecisionCueStudioReferenceState::NotProvided) ||
           (mode==4 && !precision_track_has_catalog_difference(row)) ||
           (mode==5 && !precision_track_has_advisory_finding(row))) continue;
        order.push_back(i);
    }
    if(mode==1) std::stable_sort(order.begin(),order.end(),[&](auto a,auto b) {
        return precision_reference_priority(rows[a])<precision_reference_priority(rows[b]);
    });
    if(state.track_sort_column>=0 && state.track_sort_column<kPrecisionTrackColumns) {
        const auto column=state.track_sort_column;
        const auto descending=state.track_sort_descending;
        std::stable_sort(order.begin(),order.end(),[&](auto a,auto b) {
            if(column==1) return descending?rows[b].title<rows[a].title:rows[a].title<rows[b].title;
            const auto left=precision_track_sort_value(rows[a],column);
            const auto right=precision_track_sort_value(rows[b],column);
            if(left.has_value()!=right.has_value()) return left.has_value(); // missing last in both directions
            if(!left) return false;
            return descending?*right<*left:*left<*right;
        });
    }
    // Own display strings before any native message can retire the model.
    std::vector<std::wstring> labels;
    std::vector<PrecisionTrackCells> cells;
    for(const auto index:order) {
        const auto& row=rows[index];
        const auto priority=precision_reference_priority(row);
        const wchar_t* status=priority==0?L"Reference review":
            priority==1?L"Within one frame":priority==2?L"No reference":L"Exact frame";
        labels.push_back(L"Track "+std::to_wstring(row.track_number)+L" | "+
            from_utf8(djmeta::cue_frame_to_index(row.cue_frame))+L" | "+status+L" | "+from_utf8(row.title));
        cells.push_back(precision_track_cells(row));
    }
    state.track_table_stage="populate picker";
    const auto placeholder=order.empty()?L"No tracks in this view":L"Choose a track...";
    if(SendMessageW(picker,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(placeholder))!=0 || !current()) return;
    for(std::size_t i=0;i<order.size();++i) {
        const auto inserted=SendMessageW(picker,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(labels[i].c_str()));
        if(!current() || inserted!=static_cast<LRESULT>(i+1)) return;
        if(SendMessageW(picker,CB_SETITEMDATA,static_cast<WPARAM>(inserted),static_cast<LPARAM>(order[i]))==CB_ERR ||
           !current()) return;
    }
    for(std::size_t i=0;i<order.size();++i) {
        state.track_table_stage="insert native row";
        state.track_table_diagnostic_row=static_cast<int>(i);
        state.track_table_diagnostic_column=0;
        LVITEMW item{};
        item.mask=LVIF_TEXT|LVIF_PARAM;
        item.iItem=static_cast<int>(i);
        item.pszText=cells[i][0].data();
        item.lParam=static_cast<LPARAM>(order[i]);
        const auto inserted=SendMessageW(table,LVM_INSERTITEMW,0,reinterpret_cast<LPARAM>(&item));
        if(!current()) return;
        if(inserted!=static_cast<LRESULT>(i)) throw std::runtime_error("Cannot insert track table row");
        for(int col=0;col<kPrecisionTrackColumns;++col) {
            state.track_table_diagnostic_column=col;
            const auto& expected=cells[i][col];
            // Use the same stored-item contract as Studio's native Rule
            // Browser. The shorter SETITEMTEXT route failed in both hosts.
            if(col!=0) {
                state.track_table_stage="write native stored subitem";
                LVITEMW cell{};
                cell.mask=LVIF_TEXT;
                cell.iItem=static_cast<int>(i);
                cell.iSubItem=col;
                cell.pszText=cells[i][col].data();
                const auto written=SendMessageW(table,LVM_SETITEMW,0,reinterpret_cast<LPARAM>(&cell));
                if(!current()) return;
                if(!written) throw std::runtime_error("Cannot render track table cell");
            }
            state.track_table_stage="verify native stored cell";
            if(expected.size()>static_cast<std::size_t>((std::numeric_limits<int>::max)())-2)
                throw std::runtime_error("Track table cell exceeds native text range");
            // Include room for an unexpected additional character; an
            // equal prefix of a longer native value is not a valid match.
            std::vector<wchar_t> actual(expected.size()+2,L'\0');
            LVITEMW readback{};
            readback.iSubItem=col;
            readback.pszText=actual.data();
            readback.cchTextMax=static_cast<int>(actual.size());
            const auto copied=SendMessageW(table,LVM_GETITEMTEXTW,static_cast<WPARAM>(i),
                reinterpret_cast<LPARAM>(&readback));
            if(!current()) return;
            if(copied<0 || static_cast<std::size_t>(copied)!=expected.size() ||
               std::wstring_view(actual.data(),expected.size())!=expected)
                throw std::runtime_error("Track table cell readback differs");
        }
        state.track_table_stage="verify native row identity";
        LVITEMW identity{};
        identity.mask=LVIF_PARAM;
        identity.iItem=static_cast<int>(i);
        const auto read=SendMessageW(table,LVM_GETITEMW,0,reinterpret_cast<LPARAM>(&identity));
        if(!current()) return;
        if(!read || identity.lParam!=static_cast<LPARAM>(order[i]))
            throw std::runtime_error("Track table row identity differs");
    }
    SendMessageW(picker,CB_SETCURSEL,0,0);
    if(!current()) return;
    state.track_table_diagnostic_row=-1;
    state.track_table_diagnostic_column=-1;
    state.track_table_stage="read native header";
    const auto header=reinterpret_cast<HWND>(SendMessageW(table,LVM_GETHEADER,0,0));
    if(!current()) return;
    if(!header) throw std::runtime_error("Missing native track table header");
    for(int col=0;col<kPrecisionTrackColumns;++col) {
        HDITEMW item{};
        item.mask=HDI_FORMAT;
        const auto read=SendMessageW(header,HDM_GETITEMW,col,reinterpret_cast<LPARAM>(&item));
        if(!current()) return;
        if(!read) throw std::runtime_error("Cannot read track header");
        const auto original_format=item.fmt;
        item.fmt&=~(HDF_SORTUP|HDF_SORTDOWN);
        if(col==state.track_sort_column)
            item.fmt|=state.track_sort_descending?HDF_SORTDOWN:HDF_SORTUP;
        if(item.fmt!=original_format) {
            state.track_table_stage="write native sort direction";
            const auto written=SendMessageW(header,HDM_SETITEMW,col,reinterpret_cast<LPARAM>(&item));
            if(!current()) return;
            if(!written) throw std::runtime_error("Cannot render track sort direction");
        }
    }
    state.track_table_stage="verify row count";
    const auto rendered_count=SendMessageW(table,LVM_GETITEMCOUNT,0,0);
    if(!current()) return;
    if(rendered_count!=static_cast<LRESULT>(order.size()))
        throw std::runtime_error("Track table row count mismatch");
    state.track_view_order=std::move(order);
    state.track_table_stage="enable current navigation";
    EnableWindow(filter,TRUE);
    if(!current()) return;
    EnableWindow(picker,!state.track_view_order.empty());
    if(!current()) return;
    EnableWindow(table,!state.track_view_order.empty());
    if(!current()) return;
    const auto status=L"Showing "+std::to_wstring(state.track_view_order.size())+L" of "+
        std::to_wstring(disc_tracks)+L" tracks on this disc.";
    SetDlgItemTextW(dialog,IDC_PRECISION_TRACK_STATUS,status.c_str());
    if(!current()) return;
    state.track_table_stage="ready";
}

void navigate_precision_track_selection(Workspace& state) {
    const auto lease=g_precision_owner;
    if(lease.get()!=&state || state.retired || state.track_navigation_busy ||
       !state.reviewed_preview_ready || !state.structured_review) return;
    const auto dialog=state.dialog;
    const auto revision=state.review_revision,action=++state.action_revision;
    const auto current=[&] {
        return precision_workspace_is_current(dialog,&state) && state.review_revision==revision &&
            state.action_revision==action && state.structured_review.has_value();
    };
    const auto chosen=SendDlgItemMessageW(dialog,IDC_PRECISION_TRACK_PICKER,CB_GETCURSEL,0,0);
    if(!current() || chosen<=0 || static_cast<std::size_t>(chosen)>state.track_view_order.size()) return;
    const auto index=state.track_view_order[static_cast<std::size_t>(chosen-1)];
    const auto count=SendDlgItemMessageW(dialog,IDC_PRECISION_TRACK_PICKER,CB_GETCOUNT,0,0);
    if(!current()) return;
    if(count!=static_cast<LRESULT>(state.track_view_order.size()+1)) { invalidate_cue_copy(state); return; }
    const auto data=SendDlgItemMessageW(dialog,IDC_PRECISION_TRACK_PICKER,CB_GETITEMDATA,static_cast<WPARAM>(chosen),0);
    if(!current()) return;
    const auto disc=SendDlgItemMessageW(dialog,IDC_PRECISION_DISC_PICKER,CB_GETCURSEL,0,0);
    if(!current()) return;
    if(data<0 || static_cast<std::size_t>(data)!=index || index>=state.track_report_positions.size() ||
       index>=state.structured_review->rows.size() || disc<0 ||
       state.structured_review->rows[index].disc_number!=static_cast<unsigned>(disc+1)) {
        invalidate_cue_copy(state);
        return;
    }
    const auto table=GetDlgItem(dialog,IDC_PRECISION_TRACK_TABLE);
    const auto table_row=static_cast<int>(chosen-1);
    LVITEMW item{};
    item.mask=LVIF_PARAM;
    item.iItem=table_row;
    const auto table_count=SendMessageW(table,LVM_GETITEMCOUNT,0,0);
    if(!current()) return;
    const auto read=SendMessageW(table,LVM_GETITEMW,0,reinterpret_cast<LPARAM>(&item));
    if(!current()) return;
    if(!read || table_count!=static_cast<LRESULT>(state.track_view_order.size()) ||
       item.lParam<0 || static_cast<std::size_t>(item.lParam)!=index) {
        invalidate_cue_copy(state);
        return;
    }
    // Synchronize the alternative native selectors without recursive notifications.
    state.track_navigation_busy=true;
    struct Sync { Workspace& state; ~Sync(){state.track_navigation_busy=false;} } sync{state};
    const auto selected=SendMessageW(table,LVM_GETNEXTITEM,static_cast<WPARAM>(-1),LVNI_SELECTED);
    if(!current()) return;
    if(selected!=table_row) {
        LVITEMW selection{};
        selection.stateMask=LVIS_SELECTED|LVIS_FOCUSED;
        SendMessageW(table,LVM_SETITEMSTATE,static_cast<WPARAM>(-1),reinterpret_cast<LPARAM>(&selection));
        if(!current()) return;
        selection.state=LVIS_SELECTED|LVIS_FOCUSED;
        const auto written=SendMessageW(table,LVM_SETITEMSTATE,table_row,reinterpret_cast<LPARAM>(&selection));
        if(!current()) return;
        if(!written) { invalidate_cue_copy(state); return; }
    }
    SendMessageW(table,LVM_ENSUREVISIBLE,table_row,FALSE);
    if(!current()) return;
    (void)navigate_precision_report_position(state,state.track_report_positions[index]);
}

void navigate_precision_table_selection(Workspace& state,int row) {
    const auto lease=g_precision_owner;
    if(lease.get()!=&state || state.retired || state.track_navigation_busy ||
       !state.reviewed_preview_ready || !state.structured_review || row<0) return;
    const auto dialog=state.dialog;
    const auto revision=state.review_revision,action=state.action_revision;
    const auto current=[&] {
        return precision_workspace_is_current(dialog,&state) && state.review_revision==revision &&
            state.action_revision==action;
    };
    const auto table=GetDlgItem(dialog,IDC_PRECISION_TRACK_TABLE);
    if(!IsWindowEnabled(table)) return;
    const auto selected=SendMessageW(table,LVM_GETNEXTITEM,static_cast<WPARAM>(-1),LVNI_SELECTED);
    if(!current() || selected!=row) return;
    const auto count=SendMessageW(table,LVM_GETITEMCOUNT,0,0);
    if(!current()) return;
    LVITEMW item{};
    item.mask=LVIF_PARAM; item.iItem=row;
    const auto read=SendMessageW(table,LVM_GETITEMW,0,reinterpret_cast<LPARAM>(&item));
    if(!current()) return;
    if(!read || count!=static_cast<LRESULT>(state.track_view_order.size()) ||
       static_cast<std::size_t>(row)>=state.track_view_order.size() ||
       item.lParam<0 || static_cast<std::size_t>(item.lParam)!=state.track_view_order[row]) {
        invalidate_cue_copy(state);
        return;
    }
    const auto choice=SendDlgItemMessageW(dialog,IDC_PRECISION_TRACK_PICKER,CB_SETCURSEL,row+1,0);
    if(!current()) return;
    if(choice!=row+1) { invalidate_cue_copy(state); return; }
    navigate_precision_track_selection(state);
}

// Sort and filter a current projection without losing a verified selected
// track. Never carry selection across a new review or a different disc.
void reproject_precision_track_view(Workspace& state) {
    const auto lease=g_precision_owner;
    const auto dialog=state.dialog;
    const auto revision=state.review_revision,action=state.action_revision;
    const auto current=[&] {
        return lease.get()==&state && precision_workspace_is_current(dialog,&state) &&
            state.review_revision==revision && state.action_revision==action &&
            state.reviewed_preview_ready && state.structured_review.has_value();
    };
    if(!current() || state.track_navigation_busy) return;
    const auto table=GetDlgItem(dialog,IDC_PRECISION_TRACK_TABLE);
    const auto picker=GetDlgItem(dialog,IDC_PRECISION_TRACK_PICKER);
    if(!table || !picker) return;
    const auto chosen=SendMessageW(picker,CB_GETCURSEL,0,0);
    if(!current()) return;
    const auto selected=SendMessageW(table,LVM_GETNEXTITEM,static_cast<WPARAM>(-1),LVNI_SELECTED);
    if(!current()) return;
    const auto count=SendMessageW(table,LVM_GETITEMCOUNT,0,0);
    if(!current()) return;
    const auto picker_count=SendMessageW(picker,CB_GETCOUNT,0,0);
    if(!current()) return;
    if(count!=static_cast<LRESULT>(state.track_view_order.size()) ||
       picker_count!=static_cast<LRESULT>(state.track_view_order.size()+1) ||
       chosen<0 || (chosen==0 && selected!=-1) ||
       (chosen>0 && (chosen-1!=selected ||
        static_cast<std::size_t>(chosen)>state.track_view_order.size()))) {
        invalidate_cue_copy(state);
        return;
    }
    std::optional<std::size_t> selected_identity;
    if(chosen>0) {
        const auto identity=state.track_view_order[static_cast<std::size_t>(chosen-1)];
        const auto data=SendMessageW(picker,CB_GETITEMDATA,chosen,0);
        if(!current()) return;
        LVITEMW item{};
        item.mask=LVIF_PARAM; item.iItem=static_cast<int>(selected);
        const auto read=SendMessageW(table,LVM_GETITEMW,0,reinterpret_cast<LPARAM>(&item));
        if(!current()) return;
        const auto disc=SendDlgItemMessageW(dialog,IDC_PRECISION_DISC_PICKER,CB_GETCURSEL,0,0);
        if(!current()) return;
        if(!read || data<0 || item.lParam<0 || static_cast<std::size_t>(data)!=identity ||
           static_cast<std::size_t>(item.lParam)!=identity ||
           identity>=state.structured_review->rows.size() || disc<0 ||
           state.structured_review->rows[identity].disc_number!=static_cast<unsigned>(disc+1)) {
            invalidate_cue_copy(state);
            return;
        }
        selected_identity=identity;
    }
    rebuild_precision_track_navigation(state);
    if(!current()) return;
    if(!selected_identity) return;
    const auto found=std::find(state.track_view_order.begin(),state.track_view_order.end(),*selected_identity);
    if(found!=state.track_view_order.end()) {
        const auto choice=std::distance(state.track_view_order.begin(),found)+1;
        const auto actual=SendMessageW(picker,CB_SETCURSEL,static_cast<WPARAM>(choice),0);
        if(!current()) return;
        if(actual!=choice) { invalidate_cue_copy(state); return; }
        navigate_precision_track_selection(state);
        return;
    }
    // A hidden track must not leave the detail caret implying it is selected.
    const auto disc=SendDlgItemMessageW(dialog,IDC_PRECISION_DISC_PICKER,CB_GETCURSEL,0,0);
    if(current() && disc>=0) (void)navigate_precision_disc_report(state,static_cast<std::size_t>(disc));
}

// Optional History publication must never outlive either callback's owner.
// Keep both callables alive independently of a reentrant child teardown.
void publish_precision_preview_history(Workspace& state,std::size_t discs,std::size_t tracks) noexcept {
    const auto history_lease=g_precision_owner;
    if(history_lease.get()!=&state || state.retired) return;
    const HWND dialog=state.dialog;
    const auto* owner=&state;
    const auto revision=state.review_revision;
    try {
        const auto check=state.studio_review_check;
        if(!check) return;
        const auto blocker=check();
        if(!precision_workspace_is_current(dialog,owner) || state.review_revision!=revision || !blocker.empty()) return;
        const auto notice=state.studio_preview_notice;
        if(!notice) return;
        const auto sequence=notice(discs,tracks);
        if(precision_workspace_is_current(dialog,owner) && state.review_revision==revision)
            state.history_preview_sequence=sequence;
    } catch(...) {
        // History is diagnostic only; unavailable evidence creates no event
        // binding and cannot escape the native command boundary.
    }
}

// Bind the opaque OS physical identity and re-read the SDK duration. The
// underlying file snapshot is checked on both sides of that SDK observation.
// The QA-only injected duration is used exclusively by disposable byte fixtures.
std::string precision_studio_identity(const LocalFile& file) {
    return std::to_string(file.snapshot.volume_id)+":"+std::to_string(file.snapshot.file_id);
}
djmeta::PrecisionCueStudioSourceView probe_precision_studio_source(const LocalFile& file) {
    const auto unchanged=[&] {
        return djmeta::precision_cue_external_detail::physical_source_unchanged(
            file.snapshot,file.physical_absolute_path,file.physical_absolute_path.parent_path(),file.basename);
    };
    if(!unchanged()) throw std::invalid_argument("Physical MP3 changed before structured review.");
    auto duration=file.duration_ms;
    if(file.host_handle) {
        const auto& handle=*file.host_handle;
        pfc::string8 resolved;
        if(handle->get_subsong_index()!=0 ||
           !filesystem::g_get_native_path(handle->get_path(),resolved))
            throw std::invalid_argument("Physical Studio handle is no longer qualified.");
        const auto parsed=djmeta::precision_cue_foobar_local_windows_mp3_path(resolved.get_ptr());
        if(!parsed || djmeta::precision_cue_external_detail::utf8_path(*parsed).lexically_normal()!=
            file.physical_absolute_path)
            throw std::invalid_argument("Physical Studio handle changed.");
        const auto seconds=handle->get_length();
        duration=std::isfinite(seconds) && seconds>0 && seconds<24*60*60
            ? static_cast<std::int64_t>(std::llround(seconds*1000.0)):0;
    }
#ifndef MMS_DIALOG_DISPATCH_QA
    else throw std::invalid_argument("Physical Studio handle is unavailable.");
#endif
    if(!unchanged()) throw std::invalid_argument("Physical MP3 changed during structured review.");
    return {0,true,precision_studio_identity(file),duration};
}

std::wstring render_precision_studio_track_evidence(const djmeta::PrecisionCueStudioReviewRow& row) {
    using ReferenceState=djmeta::PrecisionCueStudioReferenceState;
    const auto signed_text=[](std::int64_t value) {
        return std::wstring(value>=0?L"+":L"")+std::to_wstring(value);
    };
    std::wstring result=L"Track "+std::to_wstring(row.track_number)+
        L": Apple catalog duration "+std::to_wstring(row.catalog_track_duration_ms)+
        L" ms; start "+std::to_wstring(row.elapsed_ms)+L" ms -> "+
        from_utf8(djmeta::cue_frame_to_index(row.cue_frame))+
        L"; frame rounding "+signed_text(row.signed_quantization_offset_us)+L" us\r\n";
    if(row.signed_corroborating_start_delta_ms && row.signed_corroborating_track_delta_ms &&
       row.signed_corroborating_cumulative_delta_ms)
        result+=L"  Deezer minus Apple (whole seconds, not frame proof): start "+
            signed_text(*row.signed_corroborating_start_delta_ms)+L" ms; duration "+
            signed_text(*row.signed_corroborating_track_delta_ms)+L" ms; end "+
            signed_text(*row.signed_corroborating_cumulative_delta_ms)+L" ms\r\n";
    const wchar_t* reference=L"not supplied";
    switch(row.reference_state) {
    case ReferenceState::NotProvided: break;
    case ReferenceState::ExactFrameNotAudioProof: reference=L"EXACT FRAME, not audio proof"; break;
    case ReferenceState::WithinOneFrameNotAudioProof: reference=L"WITHIN ONE FRAME, review"; break;
    case ReferenceState::ReviewRequired: reference=L"REVIEW"; break;
    case ReferenceState::Unqualified: reference=L"UNQUALIFIED"; break;
    }
    result+=std::wstring(L"  Captured reference: ")+reference;
    if(row.signed_reference_delta_frames)
        result+=L"; generated minus reference "+signed_text(*row.signed_reference_delta_frames)+L" frame(s)";
    if(row.reference_album_metadata_conflict || row.reference_track_metadata_conflict)
        result+=L"; reference text metadata differs";
    if(row.reference_has_extra_index_or_pregap) result+=L"; extra disc structure requires review";
    result+=L"\r\n";
    if(row.reference_track_structure) {
        const auto& structure=*row.reference_track_structure;
        const auto append=[&](const wchar_t* label,const std::optional<std::int64_t>& value) {
            if(value) result+=std::wstring(L"  ")+label+L": "+std::to_wstring(*value)+L" frame(s)\r\n";
        };
        append(L"INDEX 00",structure.index_00_frame);
        append(L"INDEX 00 to 01",structure.index_00_to_01_frames);
        append(L"PREGAP",structure.pregap_frames);
        append(L"POSTGAP",structure.postgap_frames);
    }
    for(const auto& extra:row.optional_track_evidence) {
        const wchar_t* classification=L"Coarse catalog only";
        using Start=djmeta::PrecisionCueStudioOptionalStartState;
        switch(extra.start_state) {
        case Start::CoarseCatalogOnly: break;
        case Start::ExactFrameAdvisoryNotAudioProof: classification=L"Exact frame advisory"; break;
        case Start::WithinOneFrameReview: classification=L"Within one frame, REVIEW"; break;
        case Start::StartBoundaryDisagreementReview: classification=L"Start boundary REVIEW"; break;
        }
        result+=L"  Offline "+from_utf8(extra.provider)+L" / "+from_utf8(extra.provider_release_id)+
            L" (reported unit "+std::to_wstring(extra.reported_field_unit_ms)+
            L" ms; comparison resolution "+std::to_wstring(extra.conservative_comparison_resolution_ms)+
            L" ms): duration "+signed_text(extra.signed_track_duration_delta_ms)+
            L" ms; start "+signed_text(extra.signed_start_cumulative_delta_ms)+
            L" ms; end "+signed_text(extra.signed_end_cumulative_delta_ms)+L" ms; "+classification+
            L"; not audio proof";
        if(extra.start_state!=Start::CoarseCatalogOnly)
            result+=L"; start frame delta "+signed_text(extra.signed_start_frame_delta);
        if(extra.disc_tail_duration_disagreement) result+=L"; disc tail REVIEW";
        if(extra.same_frame_duration_disagreement) result+=L"; same-frame duration REVIEW";
        result+=L"\r\n";
    }
    return result;
}

void show_candidate(Workspace& state, djmeta::PrecisionCueRelease release,
                    std::optional<std::vector<std::size_t>> reviewed = std::nullopt) {
    if(state.rendering_candidate || !precision_workspace_is_current(state.dialog,&state)) return;
    state.rendering_candidate=true;
    struct RenderScope {
        Workspace& state;
        ~RenderScope() { state.rendering_candidate=false; }
    } render{state};
    const auto revision=state.review_revision+1;
    const auto optional=state.optional_sources;
    if(!optional.empty() && (!state.optional_basis ||
        !djmeta::same_precision_cue_release_review(release,*state.optional_basis)))
        throw std::invalid_argument("Offline reference belongs to a different edition; clear and import again.");
    const auto current=[&] {
        return precision_workspace_is_current(state.dialog,&state) && state.review_revision==revision &&
            djmeta::same_precision_cue_optional_sources(optional,state.optional_sources);
    };
    invalidate_cue_copy(state);
    if(!current()) return;
    const auto count = release.tracks.empty() ? 0u : release.tracks.back().disc_number;
    if (count == 0 || count != state.files.size()) {
        throw std::invalid_argument(
            "Selected physical MP3 count differs from provider disc count. "
            "Select all disc MP3s; no partial CUE proposal was produced");
    }
    // Read-only source identity recheck: never derive a new approval from
    // a stale foobar selection or provider response.
    for (const auto& file : state.files) {
        if (!djmeta::precision_cue_external_detail::physical_source_unchanged(
                file.snapshot, file.physical_absolute_path,
                file.physical_absolute_path.parent_path(), file.basename))
            throw std::invalid_argument(
                "Selected physical MP3 changed since capture; reselect the file");
    }
    const auto totals = provider_disc_totals(release, count);
    std::vector<djmeta::PrecisionCuePhysicalDisc> physicals;
    for (const auto& file : state.files)
        physicals.push_back({file.basename, file.duration_ms});
    const auto mapping = reviewed
        ? djmeta::review_precision_cue_disc_mapping(totals, physicals, *reviewed)
        : djmeta::resolve_precision_cue_disc_mapping(totals, physicals);
    if (mapping.state == djmeta::PrecisionCueMatchState::Ambiguous)
        throw std::invalid_argument("Ambiguous MP3-to-disc assignment; review required");
    if (mapping.state == djmeta::PrecisionCueMatchState::Rejected)
        throw std::invalid_argument("Local MP3s incompatible with provider disc durations");
    // The existing pure assembly engine is now the sole generator for both
    // this native report and the structured Studio handoff. Apple-only is an
    // explicit uncorroborated review, never a fabricated reference match.
    djmeta::PrecisionCuePreviewRequest request;
    request.apple_only_review=!state.deezer_reference.has_value();
    if(state.deezer_reference) request.reference=*state.deezer_reference;
    request.candidates={release};
    request.physical_discs=physicals;
    if(reviewed) request.reviewed_physical_index_by_disc=*reviewed;
    for(const auto& file:state.files)
        request.physical_source_identity_by_selection.push_back(precision_studio_identity(file));
    const auto assembled=djmeta::make_precision_cue_release_preview(request);
    if(assembled.discs.size()!=count || assembled.physical_index_by_disc!=mapping.physical_index_by_disc)
        throw std::invalid_argument("Catalog assembly or physical mapping is not qualified for review.");
    const auto& plans=assembled.discs;
    std::vector<djmeta::PrecisionCuePhysicalBoundsAudit> bounds_by_disc;
    std::vector<djmeta::PrecisionCueExternalExportPlan> exports;
    std::vector<std::string> validated_cues;
    std::vector<std::optional<djmeta::PrecisionCueReviewedExternalCreate>> reviewed_exports;
    std::wstring details;
    std::vector<std::size_t> disc_positions;
    std::vector<std::size_t> track_positions;
    bool duration_warning = mapping.state != djmeta::PrecisionCueMatchState::Selected;
    bool catalog_date_precision_review = false;
    for (unsigned d = 1; d <= count; ++d) {
        const LocalFile& physical = state.files[mapping.physical_index_by_disc[d - 1]];
        const auto& plan=plans[d-1];
        // A valid catalog total is not proof that the final INDEX fits
        // the selected physical MP3. Uncertain bounds disable create only.
        const auto bounds = djmeta::audit_precision_cue_physical_bounds(
            plan, physical.duration_ms);
        using BoundsState = djmeta::PrecisionCuePhysicalBoundsState;
        if (bounds.state == BoundsState::Rejected)
            throw std::invalid_argument(
                "Generated CUE is incompatible with physical MP3: " +
                std::string(bounds.diagnostic));
        const bool bounds_allow_create =
            bounds.state == BoundsState::QualifiedForExplicitReview;
        if (!bounds_allow_create) duration_warning = true;
        if (physical.duration_ms <= 0) {
            duration_warning = true;
        } else {
            const auto delta = std::llabs(plan.total_duration_ms - physical.duration_ms);
            if (delta > 3000)
                throw std::invalid_argument(
                    "Apple catalog duration does not match the local MP3; no CUE proposal");
            if (delta > 1000) duration_warning = true;
        }
        auto export_plan = djmeta::plan_precision_cue_external_export(plan, physical.basename);
        if (!export_plan.eligible)
            throw std::invalid_argument("Generated external CUE export proposal failed validation");
        exports.push_back(std::move(export_plan));
        bounds_by_disc.push_back(bounds);
        validated_cues.push_back(plan.external_cue_utf8);
    }
    if (!djmeta::precision_cue_export_targets_unique(exports))
        throw std::invalid_argument("Two proposed external CUE target names collide");
    // Observe the sibling once. The structured core consumes only actual,
    // bounded captured reference bytes, never the generated CUE as a reference.
    std::vector<djmeta::PrecisionCueExistingTargetInspection> inspections;
    std::vector<std::optional<std::string>> references(state.files.size());
    for(std::size_t disc=0;disc<plans.size();++disc) {
        const auto source=mapping.physical_index_by_disc[disc];
        const auto& file=state.files[source];
        auto inspection=djmeta::inspect_precision_cue_existing_target(
            plans[disc],file.physical_absolute_path,file.basename);
        references[source]=inspection.observed_different_cue;
        inspections.push_back(std::move(inspection));
    }
    std::optional<djmeta::PrecisionCueStudioHandoff> structured;
    std::vector<std::size_t> structured_ordinals;
    if(reviewed) {
        std::vector<djmeta::PrecisionCueStudioSourceView> sources;
        for(std::size_t index=0;index<state.files.size();++index) {
            const auto file=state.files[index]; // owns handle across SDK call
            structured_ordinals.push_back(file.studio_source_index);
            sources.push_back(probe_precision_studio_source(file));
            if(!current()) return;
        }
        structured=djmeta::prepare_precision_cue_studio_review(request,assembled,sources,references,optional);
        if(structured->state==djmeta::PrecisionCueStudioHandoffState::Blocked ||
           structured->rows.size()!=release.tracks.size())
            throw std::invalid_argument("Structured CUE review could not be bound to the current source and edition.");
        track_positions.resize(structured->rows.size());
    }
    details += L"READ-ONLY PREVIEW / REVIEW REQUIRED\r\n";
    details += L"Apple catalog metadata are not independent proof of the exact mixed edition.\r\n";
    details += L"Do not treat frame-aligned CUE markers as sample-exact audio boundaries.\r\n";
    details += L"Nothing has been written to audio, tags, the clipboard or CUE files.\r\n";
    if(!optional.empty()) details+=L"Offline references: "+std::to_wstring(optional.size())+
        L" explicitly imported; advisory only. Apple remains the CUE clock.\r\n";
    details += L"Album: " + from_utf8(release.album_title) + L"\r\n";
    details += L"Provider: Apple / collection " + from_utf8(release.provider_release_id) + L"\r\n";
    if (state.deezer_reference)
        details += L"Reference: Deezer / album " +
            from_utf8(state.deezer_reference->provider_release_id) +
            L" (edition and tracklist cross-matched; whole-second durations only).\r\n";
    if (!release.release_date.empty())
        details += L"Apple catalog DATE: " + from_utf8(release.release_date) + L"\r\n";
    if (!release.genre.empty())
        details += L"Apple catalog GENRE: " + from_utf8(release.genre) + L"\r\n";
    // Read-only cross-provider evidence belongs in the actual foobar preview,
    // not just in an exception thrown on an incompatible release. Revalidate
    // the independently matched Deezer reference on every preview refresh.
    if (state.deezer_reference) {
        const auto timing = djmeta::audit_precision_cue_source_consensus({
            {release, 1}, {*state.deezer_reference, 1000}
        });
        const auto catalog_gate =
            djmeta::classify_precision_cue_deezer_apple_preview(timing);
        using CatalogGate = djmeta::PrecisionCueDeezerApplePreviewGate;
        if (catalog_gate == CatalogGate::Blocked)
            throw std::invalid_argument(
                "Apple/Deezer edition or cumulative durations no longer qualify; "
                "run the lookup again before preview");
        if (catalog_gate == CatalogGate::ReadOnlyDatePrecisionReview) {
            catalog_date_precision_review = true;
            duration_warning = true;
            details += L"CATALOG DATE PROVENANCE REVIEW: Deezer " +
                from_utf8(state.deezer_reference->release_date) +
                L" versus Apple " + from_utf8(release.release_date) +
                L". Known calendar fields agree, but missing month/day cannot "
                L"be inferred. CUE preview/copy only; external create preflight blocked.\r\n";
        }
        details += L"\r\nCATALOG DURATION EVIDENCE (DEEZER MINUS APPLE):\r\n";
        details += L"Deezer whole seconds corroborate edition identity only. "
                   L"Apple catalog milliseconds determine CUE frames; "
                   L"neither source proves sample-accurate boundaries.\r\n";
        const auto signed_number = [](std::int64_t value) {
            return std::wstring(value >= 0 ? L"+" : L"") + std::to_wstring(value);
        };
        for (const auto& diff : timing.differences) {
            details += L"Disc " + std::to_wstring(diff.disc_number) +
                       L", track " + std::to_wstring(diff.track_number) +
                       L": track delta " + signed_number(diff.signed_delta_ms) +
                       L" ms; cumulative delta " +
                       signed_number(diff.signed_cumulative_delta_ms) +
                       L" ms; quantized end-frame delta " +
                       signed_number(diff.signed_end_frame_delta) + L" frame(s)\r\n";
        }
    } else {
        details += L"\r\nCATALOG DURATION EVIDENCE: Apple only; "
                   L"no independent provider has verified the frame boundaries.\r\n";
    }
    if (duration_warning)
        details += L"WARNING: At least one local duration is unknown or requires review.\r\n";
    details += reviewed
        ? L"DISC-TO-MP3 MAPPING MANUALLY CHOSEN; EXACT EDITION STILL REQUIRES REVIEW.\r\n"
        : L"DISC-TO-MP3 MAPPING IS DURATION-INFERRED, NOT VERIFIED.\r\n";
    for (std::size_t i = 0; i < plans.size(); ++i) {
        const auto& file = state.files[mapping.physical_index_by_disc[i]];
        const auto& bounds = bounds_by_disc[i];
        const bool bounds_allow_create =
            bounds.state == djmeta::PrecisionCuePhysicalBoundsState::QualifiedForExplicitReview;
        details += L"\r\n";
        disc_positions.push_back(details.size());
        details += L"=== DISC " + std::to_wstring(i + 1) +
                   L" / " + from_utf8(state.files[mapping.physical_index_by_disc[i]].basename) + L" ===\r\n";
        details += L"Proposed sibling CUE (NOT SAVED): " +
                   from_utf8(exports[i].target_cue_basename) + L"\r\n";
        // Native multiline EDIT navigation counts UTF-16 CRLF characters.
        // Normalize display line endings only; canonical/clipboard CUE bytes
        // remain the exact original plan.external_cue_utf8.
        const auto cue_display=from_utf8(plans[i].external_cue_utf8);
        wchar_t previous=0;
        for(const auto ch:cue_display) {
            if(ch==L'\n' && previous!=L'\r') details+=L'\r';
            details+=ch;
            previous=ch;
        }
        details += L"\r\nPHYSICAL INDEX BOUNDS: " +
            from_utf8(bounds.diagnostic) + L"\r\n";
        if (!bounds_allow_create)
            details += L"CREATE BLOCKED: physical duration or final track needs review. "
                       L"Read-only preview and Copy remain available.\r\n";
        // A textual CUESHEET metadata field, if present, is read-only.
        // Never equate syntax inventory with verified embedded CUE structure.
        switch (file.embedded_text.state) {
        case djmeta::PrecisionCueEmbeddedTextState::Absent:
            details += L"\r\nEMBEDDED TEXT CUESHEET: no textual field exposed by foobar. "
                       L"This does not inspect other embedded/binary formats.\r\n";
            break;
        case djmeta::PrecisionCueEmbeddedTextState::SyntaxOnly:
            details += L"\r\nEMBEDDED TEXT CUESHEET: present (syntax-only; " +
                std::to_wstring(file.embedded_text.file_reference_count) +
                L" FILE reference(s)). NOT verified or modified.\r\n";
            break;
        case djmeta::PrecisionCueEmbeddedTextState::NeedsReview:
            details += L"\r\nEMBEDDED TEXT CUESHEET: present but ambiguous, "
                       L"malformed or unsupported. NO embedded write is allowed.\r\n";
            break;
        }
        using CrosscheckState = djmeta::PrecisionCueEmbeddedCrosscheckState;
        switch (file.embedded_crosscheck.state) {
        case CrosscheckState::NoCueObserved:
            details += L"PHYSICAL CUE CHECK: No supported embedded cue in either read-only view.\r\n";
            break;
        case CrosscheckState::TextualAgreementReadOnly: {
            details += L"PHYSICAL CUE CHECK: Textual tag corroborated. NO embedded write allowed.\r\n";
            // A read-only feasibility preview; only a bounded ID3 prefix is
            // acquired. No audio bytes are materialized or written.
            const auto original_tag = djmeta::read_precision_cue_id3_tag_for_preview(
                file.physical_absolute_path);
            if (!original_tag ||
                !djmeta::precision_cue_external_detail::physical_source_unchanged(
                    file.snapshot, file.physical_absolute_path,
                    file.physical_absolute_path.parent_path(), file.basename)) {
                details += L"EMBEDDED ID3 PATCH: Cannot safely read an unchanged physical ID3 tag.\r\n";
                break;
            }
            const auto patch = djmeta::preview_precision_cue_id3_txxx_patch(
                *original_tag, plans[i].external_cue_utf8,
                file.embedded_crosscheck.state);
            using PatchState = djmeta::PrecisionCueId3PatchState;
            switch (patch.state) {
            case PatchState::PreviewReady:
                details += L"EMBEDDED ID3 PATCH: In-memory size-preserving TXXX postimage "
                           L"could be reviewed; existing physical frames stay byte-identical.\r\n";
                break;
            case PatchState::NoOp:
                details += L"EMBEDDED ID3 PATCH: CUESHEET is already byte-identical (no-op).\r\n";
                break;
            case PatchState::ReviewRequired:
                details += L"EMBEDDED ID3 PATCH: More review required (" +
                    from_utf8(patch.diagnostic) + L").\r\n";
                break;
            case PatchState::Rejected:
                details += L"EMBEDDED ID3 PATCH: Unsupported or unsafe source (" +
                    from_utf8(patch.diagnostic) + L").\r\n";
                break;
            }
            details += L"Embedded postimage is PREVIEW ONLY: no embedded write capability enabled.\r\n";
            break;
        }
        case CrosscheckState::ProtectedNativeBinary:
            details += L"PHYSICAL CUE CHECK: Binary CUE protected; cannot edit embedded data.\r\n";
            break;
        case CrosscheckState::ReviewRequired:
            details += L"PHYSICAL CUE CHECK: Foobar/tag-container mismatch or unsupported tag; "
                       L"external creation BLOCKED until review.\r\n";
            break;
        }
        // The existing sibling target is inspected read-only and is NEVER
        // opened with write access. Results are only valid at preview time.
        const auto& inspection=inspections[i];
        if (reviewed) {
            if (!bounds_allow_create || catalog_date_precision_review ||
                file.embedded_crosscheck.state ==
                    djmeta::PrecisionCueEmbeddedCrosscheckState::ReviewRequired) {
                // Never turn an unresolved physical tag/container conflict into
                // an external write just because the edition box was checked.
                reviewed_exports.emplace_back(std::nullopt);
            } else {
                reviewed_exports.push_back(
                    djmeta::capture_precision_cue_external_review(
                        plans[i], file.physical_absolute_path, file.basename,
                        file.snapshot));
            }
        }
        using TargetState = djmeta::PrecisionCueExistingTargetState;
        switch (inspection.state) {
        case TargetState::Absent:
            details += L"\r\nTARGET CHECK: No existing sibling CUE at preview time.\r\n";
            break;
        case TargetState::Identical:
            details += L"\r\nTARGET CHECK: Existing CUE is byte-identical (NO-OP; keep file).\r\n";
            break;
        case TargetState::Different: {
            details += L"\r\nTARGET CHECK: Existing DIFFERENT CUE; NEVER overwrite it.\r\n";
            // Reuse only the bounded, read-only bytes already inspected.
            // File identity, edition provenance and future create approval
            // remain separate; a matching time grid never proves mastering.
            if (inspection.observed_different_cue) {
                const auto diff = djmeta::compare_precision_cue_external_reference(
                    plans[i], *inspection.observed_different_cue, file.basename);
                using DiffState = djmeta::PrecisionCueReferenceDiffState;
                switch (diff.state) {
                case DiffState::ExactFramesPreviewOnly:
                    details += L"EXISTING CUE DIFF: All INDEX 01 frames agree; "
                               L"other CUE bytes differ. Edition/audio identity NOT proven.\r\n";
                    break;
                case DiffState::WithinOneFramePreviewOnly:
                    details += L"EXISTING CUE DIFF: Only +/-1-frame differences detected; "
                               L"review transitions and original mix.\r\n";
                    break;
                case DiffState::ReviewRequired:
                    details += L"EXISTING CUE DIFF: Timing or gap discrepancy; "
                               L"manual review required.\r\n";
                    break;
                case DiffState::Unqualified:
                    details += L"EXISTING CUE DIFF: Unsupported, ambiguous or unsafe "
                               L"reference; no numeric comparison is claimed.\r\n";
                    break;
                }
                if (diff.state != DiffState::Unqualified) {
                    details += L"Reference frames: " +
                        std::to_wstring(diff.audit.exact_count) + L" exact, " +
                        std::to_wstring(diff.audit.within_one_frame_count) +
                        L" within one frame, " +
                        std::to_wstring(diff.audit.review_count) +
                        L" require review.\r\n";
                    for (const auto& boundary : diff.audit.differences) {
                        if (boundary.signed_delta_frames == 0) continue;
                        details += L"Track " +
                            std::to_wstring(boundary.track_number) +
                            L": generated minus reference " +
                            (boundary.signed_delta_frames >= 0 ? L"+" : L"") +
                            std::to_wstring(boundary.signed_delta_frames) +
                            L" frame(s).\r\n";
                    }
                    details += L"Timing comparison is read-only and is NOT "
                               L"permission to alter either CUE.\r\n";
                }
            }
            break;
        }
        case TargetState::Unqualified:
            details += L"\r\nTARGET CHECK: Existing target or path is not safely qualified.\r\n";
            break;
        }
        details += L"Target inspection is read-only and must be repeated before writing.\r\n";
        if(structured) {
            details+=L"\r\nSTRUCTURED TRACK REVIEW (read-only; not audio proof):\r\n";
            details+=L"Physical selection slot "+std::to_wstring(mapping.physical_index_by_disc[i]+1)+L"\r\n";
            for(std::size_t track=0;track<structured->rows.size();++track) {
                const auto& row=structured->rows[track];
                if(row.disc_number!=i+1) continue;
                track_positions[track]=details.size();
                details+=L"Track title: "+from_utf8(row.title)+L"\r\n";
                details+=render_precision_studio_track_evidence(row);
            }
        } else {
        details += L"\r\n75-FPS QUANTIZATION AUDIT (catalog timing, NOT audio-verified):\r\n";
        for (const auto& boundary : plans[i].boundaries) {
            const auto offset_us = djmeta::precision_cue_quantization_offset_microseconds(boundary);
            details += L"Track " + std::to_wstring(boundary.track_number) +
                       L": " + std::to_wstring(boundary.elapsed_ms) + L" ms -> " +
                       from_utf8(djmeta::cue_frame_to_index(boundary.cue_frame)) +
                       L"; frame rounding " + (offset_us >= 0 ? L"+" : L"") +
                       std::to_wstring(offset_us) + L" us\r\n";
        }
        }
    }
    if(!current()) return;
    show_text(state.dialog, details);
    if(!current()) return;
    state.disc_report_text=std::move(details);
    state.disc_report_positions=std::move(disc_positions);
    if (reviewed) {
        state.structured_review=std::move(structured);
        state.track_report_positions=std::move(track_positions);
        state.structured_targets=std::move(inspections);
        state.structured_source_ordinals=std::move(structured_ordinals);
        state.reviewed_cues = std::move(validated_cues);
        state.reviewed_exports = std::move(reviewed_exports);
        bind_precision_release_review(state,release);
        state.reviewed_preview_ready = true;
        const HWND dialog=state.dialog;
        const auto* owner=&state;
        const auto tracks=release.tracks.size();
        try { rebuild_precision_track_navigation(state); }
        catch(...) { if(current()) reset_precision_track_navigation(state); }
        if(!current()) return;
        update_reviewed_actions(state);
        if(!precision_workspace_is_current(dialog,owner) || !current()) return;
        // A History row records this explicit read-only preview, never
        // navigation, confirmation, clipboard contents or a write approval.
        publish_precision_preview_history(state,plans.size(),tracks);
    }
}


void clear_search_results(Workspace& state) {
    state.search_query.clear();
    state.search_hits.clear();
    SendDlgItemMessageW(state.dialog, IDC_PRECISION_ALBUM_RESULTS, CB_RESETCONTENT, 0, 0);
}

// Publish the full source-ordered catalog or none of it. The model/query
// must not expose candidates that a failing native list omitted from review.
bool publish_catalog_candidates(Workspace& state,LookupJob& job) {
    if(!precision_lookup_current(state,job)) return false;
    clear_search_results(state);
    try {
        if(!precision_lookup_current(state,job)) return false;
        std::vector<std::wstring> labels;
        labels.reserve(job.hits.size());
        for(const auto& hit:job.hits)
            labels.push_back(from_utf8(hit.title+" / "+hit.performer+
                " ("+std::to_string(hit.track_count)+" tracks; Apple "+hit.collection_id+")"));
        for(std::size_t i=0;i<labels.size();++i) {
            const auto added=SendDlgItemMessageW(state.dialog,IDC_PRECISION_ALBUM_RESULTS,
                CB_ADDSTRING,0,reinterpret_cast<LPARAM>(labels[i].c_str()));
            // A synchronous control message can cancel/retire the request.
            if(!precision_lookup_current(state,job)) return false;
            if(added!=static_cast<LRESULT>(i))
                throw std::runtime_error("Could not populate the complete Apple candidate list; retry");
        }
        state.search_query=state.lookup_url;
        state.search_hits=std::move(job.hits);
        if(job.kind==PrecisionCueJobKind::DeezerSearch)
            state.deezer_reference=std::move(job.deezer_reference);
        return true;
    } catch(...) {
        if(precision_lookup_owned(state,job)) {
            clear_search_results(state);
            if(job.kind==PrecisionCueJobKind::DeezerSearch) state.deezer_reference.reset();
        }
        throw;
    }
}

void update_optional_reference_controls(Workspace& state,bool completing_final_ui=false) {
    const auto lease=g_precision_owner;
    if(lease.get()!=&state || state.retired) return;
    const auto dialog=state.dialog;
    const auto revision=state.review_revision;
    const auto current=[&] {
        return precision_workspace_is_current(dialog,&state) && state.review_revision==revision;
    };
    const bool ready=state.release.has_value() && !state.job &&
        (!state.completing_lookup || completing_final_ui);
    const auto count=state.optional_sources.size();
    EnableWindow(GetDlgItem(dialog,IDC_PRECISION_OPTIONAL_IMPORT),ready);
    if(!current()) return;
    EnableWindow(GetDlgItem(dialog,IDC_PRECISION_OPTIONAL_CLEAR),ready && count!=0);
    if(!current()) return;
    const auto label=L"Offline references: "+std::to_wstring(count);
    SetDlgItemTextW(dialog,IDC_PRECISION_OPTIONAL_STATUS,label.c_str());
}

// One explicit clipboard read; bound both allocation and UTF-8 conversion.
// No provider lookup, clipboard replacement, or persistent storage.
std::string read_precision_optional_clipboard(HWND dialog) {
    if(!native_open_clipboard_bounded(dialog))
        throw std::invalid_argument("Clipboard unavailable; retry the reference import.");
    struct Close { ~Close(){CloseClipboard();} } close;
    const auto data=GetClipboardData(CF_UNICODETEXT);
    if(!data) throw std::invalid_argument("Clipboard does not contain Unicode text.");
    const auto size=GlobalSize(data);
    if(size<sizeof(wchar_t) || size>(djmeta::kPrecisionCueOptionalTextLimit+1)*sizeof(wchar_t) ||
       size%sizeof(wchar_t)!=0)
        throw std::invalid_argument("Offline reference text is too large or invalid.");
    const auto* p=static_cast<const wchar_t*>(GlobalLock(data));
    if(!p) throw std::invalid_argument("Clipboard reference cannot be read.");
    struct Unlock {HGLOBAL data; ~Unlock(){GlobalUnlock(data);} } unlock{data};
    const auto end=std::find(p,p+size/sizeof(wchar_t),L'\0');
    if(end==p+size/sizeof(wchar_t)) throw std::invalid_argument("Clipboard reference is not terminated.");
    return to_utf8(std::wstring(p,end));
}

void edit_precision_optional_references(Workspace& state,bool clear) {
    const auto lease=g_precision_owner;
    if(lease.get()!=&state || state.retired || state.job || state.completing_lookup ||
       state.rendering_candidate || state.copying_cue || state.editing_optional_sources || !state.release)
        return;
    state.editing_optional_sources=true;
    struct Busy {Workspace& state; ~Busy(){state.editing_optional_sources=false;}} busy{state};
    const auto dialog=state.dialog;
    const auto revision=state.review_revision,action=state.action_revision;
    const auto release=*state.release;
    const auto reference=state.deezer_reference;
    const auto old=state.optional_sources;
    const auto current=[&] {
        return precision_workspace_is_current(dialog,&state) && state.review_revision==revision &&
            state.action_revision==action && !state.job && state.release &&
            djmeta::same_precision_cue_release_review(release,*state.release) &&
            reference.has_value()==state.deezer_reference.has_value() &&
            (!reference || djmeta::same_precision_cue_release_review(*reference,*state.deezer_reference)) &&
            djmeta::same_precision_cue_optional_sources(old,state.optional_sources);
    };
    auto next=old;
    if(clear) next.clear();
    else {
        const auto text=read_precision_optional_clipboard(dialog);
        if(!current()) return;
        auto incoming=djmeta::parse_precision_cue_optional_source_text(text);
        // The button explicitly says reviewed reference; mere parsing never
        // attests user review. The typed data is still only an offline claim.
        incoming.offline_user_reviewed=true;
        const auto audited=djmeta::audit_precision_cue_optional_source(release,incoming);
        if(audited.state!=djmeta::PrecisionCueOptionalState::ReviewOnly)
            throw std::invalid_argument("Offline reference is not the selected complete edition or has invalid duration evidence.");
        if(!old.empty() && (!state.optional_basis ||
           !djmeta::same_precision_cue_release_review(release,*state.optional_basis)))
            throw std::invalid_argument("Existing offline references belong to another edition; clear them first.");
        const auto same_provider=std::find_if(next.begin(),next.end(),[&](const auto& source) {
            return source.release.provider==incoming.release.provider;
        });
        if(same_provider==next.end()) next.push_back(std::move(incoming));
        else *same_provider=std::move(incoming);
        if(!djmeta::precision_cue_optional_editions_compatible(reference?&*reference:nullptr,next))
            throw std::invalid_argument("Offline references contain conflicting edition evidence.");
    }
    if(!current()) return;
    // The parent validates its original physical scope and can reenter.
    if(!state.studio_review_check) throw std::invalid_argument("Studio selection unavailable.");
    const auto check=state.studio_review_check;
    const auto blocker=check();
    if(!current()) return;
    if(!blocker.empty()) throw std::invalid_argument("Studio source or review changed; reopen Precision CUE.");
    if(djmeta::same_precision_cue_optional_sources(old,next)) return; // exact no-op
    auto next_basis=next.empty()?std::optional<djmeta::PrecisionCueRelease>{}:
        std::optional<djmeta::PrecisionCueRelease>{release};
    state.optional_sources=std::move(next);
    state.optional_basis=std::move(next_basis);
    invalidate_cue_copy(state);
    if(!precision_workspace_is_current(dialog,&state) || state.review_revision!=revision+1) return;
    show_text(dialog,clear?
        L"Offline references cleared. Preview reviewed mapping again. No files changed.":
        L"Offline reference imported for review only. Apple remains the CUE clock.\r\n"
        L"Preview reviewed mapping again, then inspect the per-track evidence. No files changed.");
    if(!precision_workspace_is_current(dialog,&state) || state.review_revision!=revision+1) return;
    update_optional_reference_controls(state);
}

void reset_disc_controls(Workspace& state) {
    invalidate_cue_copy(state);
    CheckDlgButton(state.dialog, IDC_PRECISION_EDITION_CONFIRMED, BST_UNCHECKED);
    state.release.reset();
    state.optional_sources.clear(); state.optional_basis.reset();
    state.reviewed_mapping.clear();
    state.mapping_undo.reset(); state.mapping_redo.reset();
    SendDlgItemMessageW(state.dialog, IDC_PRECISION_DISC_PICKER, CB_RESETCONTENT, 0, 0);
    SendDlgItemMessageW(state.dialog, IDC_PRECISION_MP3_PICKER, CB_RESETCONTENT, 0, 0);
    for (int id : {IDC_PRECISION_DISC_PICKER, IDC_PRECISION_MP3_PICKER,
                   IDC_PRECISION_ASSIGN_DISC, IDC_PRECISION_CLEAR_DISC, IDC_PRECISION_PREVIEW_ASSIGNED,
                   IDC_PRECISION_MAPPING_ACTIONS})
        EnableWindow(GetDlgItem(state.dialog, id), FALSE);
    update_optional_reference_controls(state);
    update_precision_mapping_progress(state);
}

// Dismissed results never authorize a CUE. An in-flight WinHTTP call may
// finish in the bounded background pool; no worker is joined on the UI thread.
void update_lookup_ui(Workspace& state, bool busy) noexcept {
    const HWND cancel = GetDlgItem(state.dialog, IDC_PRECISION_CANCEL_LOOKUP);
    const bool cancel_had_focus = GetFocus() == cancel;
    EnableWindow(GetDlgItem(state.dialog, IDC_PRECISION_SEARCH), !busy);
    EnableWindow(GetDlgItem(state.dialog, IDC_PRECISION_LOOKUP), !busy);
    EnableWindow(cancel, busy);
    if(busy) {
        EnableWindow(GetDlgItem(state.dialog,IDC_PRECISION_OPTIONAL_IMPORT),FALSE);
        EnableWindow(GetDlgItem(state.dialog,IDC_PRECISION_OPTIONAL_CLEAR),FALSE);
        EnableWindow(GetDlgItem(state.dialog,IDC_PRECISION_MAPPING_ACTIONS),FALSE);
        update_precision_mapping_progress(state);
    }
    // Keyboard users can immediately cancel; never leave focus on a
    // disabled button when a request completes or is dismissed.
    if (busy && cancel) SetFocus(cancel);
    else if (!busy && cancel_had_focus)
        SetFocus(GetDlgItem(state.dialog, IDC_PRECISION_APPLE_LINK));
}

void cancel_pending_lookup(Workspace& state, bool announce) {
    if (!state.job) return;
    state.input_revision.cancel_request();
    state.job->worker.request_stop();
    state.job.reset(); // The bounded global pool retains the worker.
    KillTimer(state.dialog, kPollTimer);
    update_lookup_ui(state, false);
    reset_disc_controls(state);
    clear_search_results(state);
    state.deezer_reference.reset();
    state.lookup_url.clear();
    if (announce) {
        show_text(state.dialog,
            L"Lookup cancelled. Pending results will not be displayed.\r\n"
            L"An already-started HTTPS request may finish in the background.\r\n"
            L"Review the exact album again; no CUE, audio or tags changed.");
        SetFocus(GetDlgItem(state.dialog, IDC_PRECISION_APPLE_LINK));
    }
}

void initialize_disc_controls(Workspace& state) {
    if (!state.release || state.release->tracks.empty())
        throw std::invalid_argument("Album has no disc tracklist");
    const unsigned count = state.release->tracks.back().disc_number;
    if (count == 0 || count != state.files.size())
        throw std::invalid_argument("Album disc count differs from selected MP3 count");
    state.reviewed_mapping.assign(count, state.files.size());
    state.mapping_undo.reset(); state.mapping_redo.reset();
    for (unsigned d = 0; d < count; ++d) {
        const std::wstring label = L"Disc " + std::to_wstring(d + 1);
        if (SendDlgItemMessageW(state.dialog, IDC_PRECISION_DISC_PICKER, CB_ADDSTRING,
                0, reinterpret_cast<LPARAM>(label.c_str())) < 0)
            throw std::runtime_error("Cannot populate disc picker");
    }
    for (const auto& file : state.files) {
        const auto label = from_utf8(file.basename);
        if (SendDlgItemMessageW(state.dialog, IDC_PRECISION_MP3_PICKER, CB_ADDSTRING,
                0, reinterpret_cast<LPARAM>(label.c_str())) < 0)
            throw std::runtime_error("Cannot populate MP3 picker");
    }
    SendDlgItemMessageW(state.dialog, IDC_PRECISION_DISC_PICKER, CB_SETCURSEL, 0, 0);
    SendDlgItemMessageW(state.dialog, IDC_PRECISION_MP3_PICKER, CB_SETCURSEL, static_cast<WPARAM>(-1), 0);
    for (int id : {IDC_PRECISION_DISC_PICKER, IDC_PRECISION_MP3_PICKER,
                   IDC_PRECISION_ASSIGN_DISC})
        EnableWindow(GetDlgItem(state.dialog, id), TRUE);
    EnableWindow(GetDlgItem(state.dialog, IDC_PRECISION_PREVIEW_ASSIGNED), FALSE);
    EnableWindow(GetDlgItem(state.dialog, IDC_PRECISION_CLEAR_DISC), FALSE);
    EnableWindow(GetDlgItem(state.dialog, IDC_PRECISION_MAPPING_ACTIONS), !state.job);
    update_optional_reference_controls(state);
    update_precision_mapping_progress(state);
}

// Only edit controls and in-memory assignments; never authorize export.
void update_disc_assignment_actions(Workspace& state) noexcept {
    const auto lease=g_precision_owner;
    const auto dialog=state.dialog;
    const auto revision=state.review_revision,action=state.action_revision;
    const auto still_current=[&] {
        return lease.get()==&state && precision_workspace_is_current(dialog,&state) &&
            state.review_revision==revision && state.action_revision==action;
    };
    if(!still_current()) return;
    const auto selected=SendDlgItemMessageW(dialog,IDC_PRECISION_DISC_PICKER,CB_GETCURSEL,0,0);
    if(!still_current()) return;
    const auto count=SendDlgItemMessageW(dialog,IDC_PRECISION_DISC_PICKER,CB_GETCOUNT,0,0);
    if(!still_current()) return;
    const bool current=!state.job && state.release && !state.release->tracks.empty() &&
        state.release->tracks.back().disc_number==state.reviewed_mapping.size() && !state.files.empty() &&
        count>=0 && static_cast<std::size_t>(count)==state.reviewed_mapping.size() &&
        state.reviewed_mapping.size()==state.files.size();
    const bool assigned=current && selected>=0 &&
        static_cast<std::size_t>(selected)<state.reviewed_mapping.size() &&
        state.reviewed_mapping[static_cast<std::size_t>(selected)]<state.files.size();
    const bool complete=current && std::all_of(state.reviewed_mapping.begin(),state.reviewed_mapping.end(),
        [&state](std::size_t index) { return index<state.files.size(); });
    EnableWindow(GetDlgItem(dialog,IDC_PRECISION_CLEAR_DISC),assigned?TRUE:FALSE);
    if(!still_current()) return;
    EnableWindow(GetDlgItem(dialog,IDC_PRECISION_MAPPING_ACTIONS),current?TRUE:FALSE);
    if(!still_current()) return;
    EnableWindow(GetDlgItem(dialog,IDC_PRECISION_PREVIEW_ASSIGNED),complete?TRUE:FALSE);
    if(still_current() && !state.reviewed_preview_ready) update_precision_mapping_progress(state);
}

std::wstring render_disc_assignment_summary(const Workspace& state,const std::vector<std::size_t>& mapping) {
    if(!state.release || state.files.empty() || state.files.size()>8 ||
       mapping.size()!=state.files.size())
        throw std::invalid_argument("No current disc assignment context.");
    const auto totals=provider_disc_totals(*state.release,state.files.size());
    std::vector<djmeta::PrecisionCuePhysicalDisc> physicals;
    for(const auto& file:state.files) physicals.push_back({file.basename,file.duration_ms});
    const bool complete=std::all_of(mapping.begin(),mapping.end(),
        [&state](std::size_t index) { return index<state.files.size(); });
    std::wstring summary=L"EXPLICIT DISC ASSIGNMENTS (NO WRITES)\r\n"
        L"Captured durations only; not a fresh source check or proof of mastering. "
        L"Choices below are not assignments or edition confirmation.\r\n";
    for(std::size_t d=0;d<mapping.size();++d) {
        const auto choices=djmeta::inspect_precision_cue_disc_choices(totals,physicals,mapping,d);
        summary+=L"\r\nDisc "+std::to_wstring(d+1)+L": ";
        const auto index=mapping[d];
        summary+=index<state.files.size()?from_utf8(state.files[index].basename):L"(choose an MP3)";
        summary+=L"\r\n  catalog total: "+std::to_wstring(totals[d])+L" ms\r\n";
        for(const auto& choice:choices) {
            const auto& file=state.files[choice.physical_index];
            summary+=L"  MP3 #"+std::to_wstring(choice.physical_index+1)+L" "+from_utf8(file.basename)+
                L"; captured MP3 duration: "+(file.duration_ms==0?std::wstring(L"unknown"):std::to_wstring(file.duration_ms)+L" ms");
            if(choice.measured_minus_catalog_ms) {
                const auto delta=*choice.measured_minus_catalog_ms;
                summary+=L"; MP3 minus catalog: "+std::wstring(delta>0?L"+":L"")+std::to_wstring(delta)+L" ms";
            } else summary+=L"; difference unknown";
            summary+=L"\r\n    "+from_utf8(djmeta::precision_cue_disc_choice_label(choice.status));
            if(choice.assigned_disc_index) summary+=L" (disc "+std::to_wstring(*choice.assigned_disc_index+1)+L")";
            summary+=L"\r\n";
        }
    }
    summary+=complete?L"\r\nAll discs assigned. Preview reviewed mapping to validate durations and current sources."
                     :L"\r\nAssign each disc explicitly before previewing. No choices were applied by this report.";
    return summary;
}

void show_disc_assignment_summary(Workspace& state) {
    show_text(state.dialog,render_disc_assignment_summary(state,state.reviewed_mapping));
}

// Parent review may reenter Studio and destroy this child synchronously.
// Own the callable and validate only captured HWND identity before accessing
// Workspace again. Normalize even non-std host exceptions for native dispatch.
void recheck_disc_mapping_parent(Workspace& state) {
    const HWND dialog=state.dialog;
    const auto owner=reinterpret_cast<LONG_PTR>(&state);
    const auto check=state.studio_review_check;
    if(!check) throw std::invalid_argument("Studio selection is unavailable.");
    std::wstring blocker;
    try {blocker=check();}
    catch(...) {throw std::invalid_argument("Studio selection could not be rechecked.");}
    if(!IsWindow(dialog) || g_precision_workspace!=dialog ||
       GetWindowLongPtrW(dialog,GWLP_USERDATA)!=owner)
        throw std::invalid_argument("Studio mapping workspace changed.");
    if(!blocker.empty()) throw std::invalid_argument(to_utf8(blocker));
}

void inspect_disc_assignment_choices(Workspace& state) {
    if(state.reviewed_preview_ready) return; // A chooser selection cannot replace a reviewed report or retire consent.
    if(state.job || !state.release || state.files.empty() ||
       state.reviewed_mapping.size()!=state.files.size() ||
       SendDlgItemMessageW(state.dialog,IDC_PRECISION_DISC_PICKER,CB_GETCOUNT,0,0)!=static_cast<LRESULT>(state.files.size()) ||
       SendDlgItemMessageW(state.dialog,IDC_PRECISION_MP3_PICKER,CB_GETCOUNT,0,0)!=static_cast<LRESULT>(state.files.size()))
        throw std::invalid_argument("Wait for a complete album and current disc controls.");
    const auto disc=SendDlgItemMessageW(state.dialog,IDC_PRECISION_DISC_PICKER,CB_GETCURSEL,0,0);
    const auto file=SendDlgItemMessageW(state.dialog,IDC_PRECISION_MP3_PICKER,CB_GETCURSEL,0,0);
    if(disc<0 || file<0 || static_cast<std::size_t>(disc)>=state.files.size() ||
       static_cast<std::size_t>(file)>=state.files.size())
        throw std::invalid_argument("Choose one current disc and MP3 to inspect durations.");
    recheck_disc_mapping_parent(state);
    show_disc_assignment_summary(state);
    SetDlgItemTextW(state.dialog,IDC_PRECISION_SOURCE_HINT,
        L"Captured duration choices inspected. Use Assign explicitly; mapping and edition confirmation were not changed.");
}

// One owned release/source identity snapshot for mapping commits and history.
DiscMappingUndo capture_disc_mapping_context(const Workspace& state) {
    if(!state.release) throw std::invalid_argument("No current album mapping context.");
    DiscMappingUndo context; context.release=*state.release;
    for(const auto& file:state.files)
        context.sources.push_back({file.basename,file.duration_ms,file.physical_absolute_path,file.snapshot});
    return context;
}

std::optional<DiscMappingUndo> prepare_disc_mapping_undo(
    const Workspace& state,const std::vector<std::size_t>& applied) {
    if(applied==state.reviewed_mapping) return state.mapping_undo; // Keep the last genuine edit across no-op clicks.
    if(!state.release) return std::nullopt;
    const auto totals=provider_disc_totals(*state.release,state.files.size());
    std::vector<djmeta::PrecisionCuePhysicalDisc> physicals;
    for(const auto& file:state.files) physicals.push_back({file.basename,file.duration_ms});
    try { (void)djmeta::restore_precision_cue_disc_mapping(totals,physicals,applied,state.reviewed_mapping,applied); }
    catch(const std::invalid_argument&) { return std::nullopt; } // Never retain an invalid preimage.
    auto undo=capture_disc_mapping_context(state);
    undo.previous=state.reviewed_mapping; undo.applied=applied;
    return undo;
}

bool disc_mapping_context_current(const Workspace& state,const DiscMappingUndo& change) {
    if(state.job || !state.release || state.files.empty() || state.files.size()>8 ||
       change.sources.size()!=state.files.size() ||
       !djmeta::same_precision_cue_release_review(change.release,*state.release) ||
       SendDlgItemMessageW(state.dialog,IDC_PRECISION_DISC_PICKER,CB_GETCOUNT,0,0)!=static_cast<LRESULT>(state.files.size()) ||
       SendDlgItemMessageW(state.dialog,IDC_PRECISION_MP3_PICKER,CB_GETCOUNT,0,0)!=static_cast<LRESULT>(state.files.size()))
        return false;
    for(std::size_t index=0;index<state.files.size();++index) {
        const auto& file=state.files[index]; const auto& captured=change.sources[index];
        if(file.basename!=captured.basename || file.duration_ms!=captured.duration_ms ||
           file.physical_absolute_path!=captured.path || file.snapshot.length!=captured.snapshot.length ||
           file.snapshot.last_write!=captured.snapshot.last_write || file.snapshot.volume_id!=captured.snapshot.volume_id ||
           file.snapshot.file_id!=captured.snapshot.file_id) return false;
    }
    return true;
}

bool disc_mapping_history_current(const Workspace& state,bool redo) {
    const auto& change=redo?state.mapping_redo:state.mapping_undo;
    return change && state.reviewed_mapping==(redo?change->previous:change->applied) &&
        disc_mapping_context_current(state,*change);
}

bool disc_mapping_undo_current(const Workspace& state) { return disc_mapping_history_current(state,false); }
bool disc_mapping_redo_current(const Workspace& state) { return disc_mapping_history_current(state,true); }

// All mapping edits publish their in-memory mapping/history before the
// first synchronous invalidation message. A nested retarget or newer review
// then owns the UI; the older commit must not touch its controls or report.
void present_committed_disc_mapping(Workspace& state,const std::wstring& report,
    std::optional<WPARAM> file,const wchar_t* hint=nullptr) {
    const auto lease=g_precision_owner;
    const auto dialog=state.dialog;
    if(lease.get()!=&state || !precision_workspace_is_current(dialog,&state)) return;
    const auto revision=state.review_revision+1,action=state.action_revision;
    const auto current=[&] {
        return precision_workspace_is_current(dialog,&state) &&
            state.review_revision==revision && state.action_revision==action;
    };
    invalidate_cue_copy(state);
    if(!current()) return;
    if(file) {
        SendDlgItemMessageW(dialog,IDC_PRECISION_MP3_PICKER,CB_SETCURSEL,*file,0);
        if(!current()) return;
    }
    update_disc_assignment_actions(state);
    if(!current()) return;
    show_text(dialog,report);
    if(current() && hint) SetDlgItemTextW(dialog,IDC_PRECISION_SOURCE_HINT,hint);
}

void apply_disc_mapping_history(Workspace& state,bool redo) {
    if(!disc_mapping_history_current(state,redo))
        throw std::invalid_argument("No current disc mapping history step; review the album again.");
    recheck_disc_mapping_parent(state);
    for(const auto& file:state.files)
        if(!djmeta::precision_cue_external_detail::physical_source_unchanged(file.snapshot,
            file.physical_absolute_path,file.physical_absolute_path.parent_path(),file.basename))
            throw std::invalid_argument("A physical MP3 changed; mapping history was not applied.");
    if(!disc_mapping_history_current(state,redo)) throw std::invalid_argument("Disc mapping history context changed.");
    const auto& change=redo?*state.mapping_redo:*state.mapping_undo;
    const auto totals=provider_disc_totals(*state.release,state.files.size());
    std::vector<djmeta::PrecisionCuePhysicalDisc> physicals;
    for(const auto& file:state.files) physicals.push_back({file.basename,file.duration_ms});
    auto restored=djmeta::restore_precision_cue_disc_mapping(totals,physicals,state.reviewed_mapping,
        redo?change.applied:change.previous,redo?change.previous:change.applied);
    std::optional<DiscMappingUndo> counterpart(change);
    const auto report=render_disc_assignment_summary(state,restored);
    const auto revision=state.review_revision,action=state.action_revision;
    const auto disc=SendDlgItemMessageW(state.dialog,IDC_PRECISION_DISC_PICKER,CB_GETCURSEL,0,0);
    if(!precision_workspace_is_current(state.dialog,&state) || state.review_revision!=revision ||
       state.action_revision!=action) return;
    const auto file=disc>=0 && static_cast<std::size_t>(disc)<restored.size()
        ?restored[static_cast<std::size_t>(disc)]:state.files.size();
    state.reviewed_mapping=std::move(restored);
    if(redo) { state.mapping_undo=std::move(counterpart); state.mapping_redo.reset(); }
    else { state.mapping_redo=std::move(counterpart); state.mapping_undo.reset(); }
    present_committed_disc_mapping(state,report,
        file<state.files.size()?static_cast<WPARAM>(file):static_cast<WPARAM>(-1),redo
        ?L"Last disc mapping edit redone. Preview and confirm the edition again; no review or write approval was restored."
        :L"Last disc mapping edit undone. Preview and confirm the edition again; no review or write approval was restored.");
}

void undo_disc_mapping(Workspace& state) { apply_disc_mapping_history(state,false); }
void redo_disc_mapping(Workspace& state) { apply_disc_mapping_history(state,true); }

std::vector<std::size_t> selected_disc_swap_proposal(const Workspace& state) {
    if(state.job || !state.release || state.files.empty() || state.files.size()>8 ||
       SendDlgItemMessageW(state.dialog,IDC_PRECISION_DISC_PICKER,CB_GETCOUNT,0,0)!=static_cast<LRESULT>(state.files.size()) ||
       SendDlgItemMessageW(state.dialog,IDC_PRECISION_MP3_PICKER,CB_GETCOUNT,0,0)!=static_cast<LRESULT>(state.files.size()))
        throw std::invalid_argument("Wait for the current album and disc controls.");
    const auto disc=SendDlgItemMessageW(state.dialog,IDC_PRECISION_DISC_PICKER,CB_GETCURSEL,0,0);
    const auto file=SendDlgItemMessageW(state.dialog,IDC_PRECISION_MP3_PICKER,CB_GETCURSEL,0,0);
    if(disc<0 || file<0) throw std::invalid_argument("Choose a disc and an assigned MP3 to swap.");
    std::vector<djmeta::PrecisionCuePhysicalDisc> physicals;
    for(const auto& source:state.files) physicals.push_back({source.basename,source.duration_ms});
    return djmeta::swap_precision_cue_disc_mapping(provider_disc_totals(*state.release,state.files.size()),
        physicals,state.reviewed_mapping,static_cast<std::size_t>(disc),static_cast<std::size_t>(file));
}

bool disc_mapping_swap_available(const Workspace& state) {
    try { (void)selected_disc_swap_proposal(state); return true; }
    catch(const std::exception&) { return false; }
}

void swap_selected_disc_assignment(Workspace& state) {
    auto proposed=selected_disc_swap_proposal(state);
    auto undo=prepare_disc_mapping_undo(state,proposed);
    if(!undo) throw std::invalid_argument("Disc swap has no valid current mapping preimage.");
    const auto disc=SendDlgItemMessageW(state.dialog,IDC_PRECISION_DISC_PICKER,CB_GETCURSEL,0,0);
    const auto file=SendDlgItemMessageW(state.dialog,IDC_PRECISION_MP3_PICKER,CB_GETCURSEL,0,0);
    recheck_disc_mapping_parent(state);
    for(const auto& source:state.files)
        if(!djmeta::precision_cue_external_detail::physical_source_unchanged(source.snapshot,
            source.physical_absolute_path,source.physical_absolute_path.parent_path(),source.basename))
            throw std::invalid_argument("A physical MP3 changed; disc assignments were not swapped.");
    if(!disc_mapping_context_current(state,*undo) || state.reviewed_mapping!=undo->previous ||
       SendDlgItemMessageW(state.dialog,IDC_PRECISION_DISC_PICKER,CB_GETCURSEL,0,0)!=disc ||
       SendDlgItemMessageW(state.dialog,IDC_PRECISION_MP3_PICKER,CB_GETCURSEL,0,0)!=file ||
       selected_disc_swap_proposal(state)!=proposed)
        throw std::invalid_argument("Disc swap context changed; choose the discs again.");
    const auto report=render_disc_assignment_summary(state,proposed);
    const auto selected_file=static_cast<WPARAM>(proposed[static_cast<std::size_t>(disc)]);
    state.reviewed_mapping=std::move(proposed);
    state.mapping_undo=std::move(undo); state.mapping_redo.reset();
    present_committed_disc_mapping(state,report,selected_file,
        L"Two disc assignments swapped. Preview and confirm the edition again; no files were changed and no approval was restored.");
}

HMENU create_disc_mapping_undo_menu(bool available,bool redo_available=false,bool swap_available=false) {
    const HMENU menu=CreatePopupMenu();
    if(menu && !AppendMenuW(menu,MF_STRING|(available?MF_ENABLED:MF_GRAYED),kPrecisionMappingUndoCommand,
        L"Undo last disc mapping change (review and confirmation stay discarded)")) {
        DestroyMenu(menu); return nullptr;
    }
    if(menu && !AppendMenuW(menu,MF_STRING|(redo_available?MF_ENABLED:MF_GRAYED),kPrecisionMappingRedoCommand,
        L"Redo last disc mapping change (review and confirmation stay discarded)")) {
        DestroyMenu(menu); return nullptr;
    }
    if(menu && !AppendMenuW(menu,MF_STRING|(swap_available?MF_ENABLED:MF_GRAYED),kPrecisionMappingSwapCommand,
        L"Swap this disc with the disc using the selected MP3 (preview and confirm again)")) {
        DestroyMenu(menu); return nullptr;
    }
    return menu;
}

// The menu may pump messages while it is open. A command chosen from an
// old menu must not act on a different release, mapping, disc or MP3.
struct PrecisionMappingMenuSnapshot {
    std::size_t review_revision=0,action_revision=0;
    LRESULT disc=CB_ERR,file=CB_ERR;
    DiscMappingUndo context;
    bool undo=false,redo=false,swap=false;
};
std::optional<PrecisionMappingMenuSnapshot> capture_precision_mapping_menu(Workspace& state) {
    const auto lease=g_precision_owner;
    const auto dialog=state.dialog;
    const auto revision=state.review_revision,action=state.action_revision;
    const auto current=[&] { return lease.get()==&state &&
        precision_workspace_is_current(dialog,&state) && state.review_revision==revision &&
        state.action_revision==action && !state.job && !state.completing_lookup &&
        state.release && !state.files.empty() && state.files.size()<=8 &&
        state.reviewed_mapping.size()==state.files.size(); };
    if(!current()) return std::nullopt;
    PrecisionMappingMenuSnapshot snapshot;
    snapshot.review_revision=revision; snapshot.action_revision=action;
    snapshot.context=capture_disc_mapping_context(state);
    snapshot.context.previous=state.reviewed_mapping;
    snapshot.disc=SendDlgItemMessageW(dialog,IDC_PRECISION_DISC_PICKER,CB_GETCURSEL,0,0);
    if(!current()) return std::nullopt;
    snapshot.file=SendDlgItemMessageW(dialog,IDC_PRECISION_MP3_PICKER,CB_GETCURSEL,0,0);
    if(!current() || !disc_mapping_context_current(state,snapshot.context) ||
       !current() || state.reviewed_mapping!=snapshot.context.previous) return std::nullopt;
    snapshot.undo=disc_mapping_undo_current(state);
    if(!current()) return std::nullopt;
    snapshot.redo=disc_mapping_redo_current(state);
    if(!current()) return std::nullopt;
    snapshot.swap=disc_mapping_swap_available(state);
    if(!current() || state.reviewed_mapping!=snapshot.context.previous) return std::nullopt;
    return snapshot;
}

bool dispatch_precision_mapping_menu_choice(Workspace& state,const PrecisionMappingMenuSnapshot& snapshot,
                                            unsigned command) {
    const auto lease=g_precision_owner;
    const auto dialog=state.dialog;
    const auto current=[&] { return lease.get()==&state &&
        precision_workspace_is_current(dialog,&state) &&
        state.review_revision==snapshot.review_revision &&
        state.action_revision==snapshot.action_revision &&
        !state.job && !state.completing_lookup && state.reviewed_mapping==snapshot.context.previous; };
    if(!current()) return false;
    const auto disc=SendDlgItemMessageW(dialog,IDC_PRECISION_DISC_PICKER,CB_GETCURSEL,0,0);
    if(!current() || disc!=snapshot.disc) return false;
    const auto file=SendDlgItemMessageW(dialog,IDC_PRECISION_MP3_PICKER,CB_GETCURSEL,0,0);
    if(!current() || file!=snapshot.file ||
       !disc_mapping_context_current(state,snapshot.context) || !current()) return false;
    const bool available=command==kPrecisionMappingUndoCommand ? snapshot.undo && disc_mapping_undo_current(state) :
        command==kPrecisionMappingRedoCommand ? snapshot.redo && disc_mapping_redo_current(state) :
        command==kPrecisionMappingSwapCommand ? snapshot.swap && disc_mapping_swap_available(state) : false;
    if(!available || !current()) return false;
    // Keep the original command handlers and their fresh parent/source checks.
    SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(command,0),0);
    return true;
}

void show_precision_mapping_menu(Workspace& state,HWND requested,LPARAM pointer) {
    const auto lease=g_precision_owner;
    const auto dialog=state.dialog;
    if(lease.get()!=&state || !precision_workspace_is_current(dialog,&state) ||
       state.mapping_menu_open || !IsWindowVisible(requested) || !IsWindowEnabled(requested)) return;
    state.mapping_menu_open=true;
    struct MenuScope { Workspace& state; ~MenuScope(){state.mapping_menu_open=false;} } scope{state};
    const auto snapshot=capture_precision_mapping_menu(state);
    if(!snapshot) return;
    const HMENU menu=create_disc_mapping_undo_menu(snapshot->undo,snapshot->redo,snapshot->swap);
    if(!menu) return;
    POINT point{};
    if(pointer==static_cast<LPARAM>(-1)) {
        RECT rect{};
        if(!GetWindowRect(requested,&rect)) { DestroyMenu(menu); return; }
        point={rect.left,rect.bottom};
    } else point={static_cast<short>(LOWORD(pointer)),static_cast<short>(HIWORD(pointer))};
    const auto command=TrackPopupMenu(menu,TPM_RETURNCMD|TPM_RIGHTBUTTON|TPM_NONOTIFY,
        point.x,point.y,0,dialog,nullptr);
    DestroyMenu(menu);
    if(command) (void)dispatch_precision_mapping_menu_choice(state,*snapshot,command);
}

void clear_selected_disc_assignment(Workspace& state) {
    const auto selected=SendDlgItemMessageW(state.dialog,IDC_PRECISION_DISC_PICKER,CB_GETCURSEL,0,0);
    const auto count=SendDlgItemMessageW(state.dialog,IDC_PRECISION_DISC_PICKER,CB_GETCOUNT,0,0);
    const auto files=SendDlgItemMessageW(state.dialog,IDC_PRECISION_MP3_PICKER,CB_GETCOUNT,0,0);
    if(state.job || !state.release || state.files.empty() || state.release->tracks.empty() ||
       state.release->tracks.back().disc_number!=state.reviewed_mapping.size() ||
       state.reviewed_mapping.size()!=state.files.size() || count<0 || files<0 ||
       static_cast<std::size_t>(count)!=state.reviewed_mapping.size() ||
       static_cast<std::size_t>(files)!=state.files.size() || selected<0 ||
       static_cast<std::size_t>(selected)>=state.reviewed_mapping.size())
        throw std::invalid_argument("Choose a current assigned disc after the album lookup finishes.");
    const auto assignment=state.reviewed_mapping[static_cast<std::size_t>(selected)];
    if(assignment>state.files.size())
        throw std::invalid_argument("Disc assignment changed; review the album again.");
    if(assignment==state.files.size()) { update_disc_assignment_actions(state); return; }
    auto proposed=state.reviewed_mapping;
    proposed[static_cast<std::size_t>(selected)]=state.files.size();
    const bool mapping_changed=proposed!=state.reviewed_mapping;
    auto undo=prepare_disc_mapping_undo(state,proposed);
    const auto report=render_disc_assignment_summary(state,proposed);
    state.reviewed_mapping=std::move(proposed);
    state.mapping_undo=std::move(undo);
    if(mapping_changed) state.mapping_redo.reset();
    present_committed_disc_mapping(state,report,static_cast<WPARAM>(-1),
        L"Disc assignment cleared. Assign each disc and preview again; no files were changed.");
}

void assign_selected_disc(Workspace& state) {
    if(state.job || !state.release || state.files.empty() || state.files.size()>8 ||
       state.release->tracks.empty() || state.release->tracks.back().disc_number!=state.files.size() ||
       state.reviewed_mapping.size()!=state.files.size() ||
       SendDlgItemMessageW(state.dialog,IDC_PRECISION_DISC_PICKER,CB_GETCOUNT,0,0)!=static_cast<LRESULT>(state.files.size()) ||
       SendDlgItemMessageW(state.dialog,IDC_PRECISION_MP3_PICKER,CB_GETCOUNT,0,0)!=static_cast<LRESULT>(state.files.size()))
        throw std::invalid_argument("Wait for a complete album and current disc controls.");
    const auto disc = SendDlgItemMessageW(state.dialog, IDC_PRECISION_DISC_PICKER,
                                           CB_GETCURSEL, 0, 0);
    const auto file = SendDlgItemMessageW(state.dialog, IDC_PRECISION_MP3_PICKER,
                                           CB_GETCURSEL, 0, 0);
    if (disc == CB_ERR || file == CB_ERR ||
        static_cast<std::size_t>(disc) >= state.reviewed_mapping.size() ||
        static_cast<std::size_t>(file) >= state.files.size())
        throw std::invalid_argument("Select one disc and one MP3");
    for (std::size_t d = 0; d < state.reviewed_mapping.size(); ++d)
        if (d != static_cast<std::size_t>(disc) &&
            state.reviewed_mapping[d] == static_cast<std::size_t>(file))
            throw std::invalid_argument("This MP3 is already assigned to another disc");
    // Validate a copy before committing the UI choice; partial matches may
    // consume the only file compatible with another disc.
    auto proposed = state.reviewed_mapping;
    proposed[static_cast<std::size_t>(disc)] = static_cast<std::size_t>(file);
    const auto totals = provider_disc_totals(*state.release, proposed.size());
    std::vector<djmeta::PrecisionCuePhysicalDisc> physicals;
    physicals.reserve(state.files.size());
    for (const auto& physical : state.files)
        physicals.push_back({physical.basename, physical.duration_ms});
    const auto validation = djmeta::validate_precision_cue_partial_disc_mapping(
        totals, physicals, proposed);
    if (validation.state != djmeta::PrecisionCueMatchState::Review) {
        if (std::find(validation.diagnostics.begin(), validation.diagnostics.end(),
                      "PARTIAL_DISC_MAPPING_NO_COMPLETION") != validation.diagnostics.end())
            throw std::invalid_argument(
                "This choice leaves no complete duration-compatible disc assignment");
        throw std::invalid_argument(
            "Disc assignment rejected: duplicate, invalid or incompatible MP3");
    }
    const auto previous=state.reviewed_mapping;
    const auto context=capture_disc_mapping_context(state);
    const HWND dialog=state.dialog;
    recheck_disc_mapping_parent(state);
    for(const auto& source:context.sources)
        if(!djmeta::precision_cue_external_detail::physical_source_unchanged(source.snapshot,
            source.path,source.path.parent_path(),source.basename))
            throw std::invalid_argument("A physical MP3 changed; disc assignment was not applied.");
    if(!disc_mapping_context_current(state,context) || state.reviewed_mapping!=previous ||
       SendDlgItemMessageW(dialog,IDC_PRECISION_DISC_PICKER,CB_GETCURSEL,0,0)!=disc ||
       SendDlgItemMessageW(dialog,IDC_PRECISION_MP3_PICKER,CB_GETCURSEL,0,0)!=file)
        throw std::invalid_argument("Disc assignment context changed; choose again.");
    const bool mapping_changed=proposed!=state.reviewed_mapping;
    auto undo=prepare_disc_mapping_undo(state,proposed);
    const auto report=render_disc_assignment_summary(state,proposed);
    state.mapping_undo=std::move(undo);
    if(mapping_changed) state.mapping_redo.reset();
    state.reviewed_mapping = std::move(proposed);
    present_committed_disc_mapping(state,report,std::nullopt);
}

void copy_reviewed_disc_cue(Workspace& state) {
    const auto copy_lease=g_precision_owner;
    if(copy_lease.get()!=&state || state.retired || state.copying_cue) return;
    state.copying_cue=true;
    struct CopyScope { Workspace& state; ~CopyScope() {state.copying_cue=false;} } scope{state};
    const HWND dialog=state.dialog;
    const auto owner=reinterpret_cast<LONG_PTR>(&state);
    const auto revision=state.review_revision;
    const auto action=state.action_revision;
    const auto decision = current_cue_review_decision(state);
    if(!IsWindow(dialog) || g_precision_workspace!=dialog ||
       GetWindowLongPtrW(dialog,GWLP_USERDATA)!=owner)
        throw std::invalid_argument("Precision CUE workspace changed.");
    if(state.action_revision!=action) return; // A nested selection/consent command supersedes this copy.
    if(state.review_revision!=revision) return; // Do not retire a newer review from an old command.
    if (!decision.copy_ready) {
        invalidate_cue_copy(state);
        state.retired_review_reason=decision.reason;
        SetDlgItemTextW(state.dialog, IDC_PRECISION_SOURCE_HINT, decision.reason.c_str());
        throw std::invalid_argument(to_utf8(decision.reason));
    }
    if (!state.release) throw std::invalid_argument("Review the release before copying CUE");
    const auto selection=decision.selected_disc;
    if (selection >= state.reviewed_cues.size())
        throw std::invalid_argument("Choose a reviewed disc to copy");
    const auto cue = state.reviewed_cues[selection];
    const auto current=[&] {
        return precision_workspace_is_current(dialog,&state) &&
            state.review_revision==revision && state.action_revision==action &&
            state.reviewed_preview_ready && selection<state.reviewed_cues.size() &&
            state.reviewed_cues[selection]==cue;
    };
    const auto wide = from_utf8(cue);
    if (wide.empty() || wide.size() > (std::numeric_limits<std::size_t>::max() / sizeof(wchar_t)) - 1)
        throw std::runtime_error("CUE clipboard text is invalid");
    struct ClipboardScope {
        HGLOBAL memory=nullptr;
        bool opened=false;
        ~ClipboardScope() { if(opened) CloseClipboard(); if(memory) GlobalFree(memory); }
    } clipboard;
    clipboard.memory=GlobalAlloc(GMEM_MOVEABLE, (wide.size() + 1) * sizeof(wchar_t));
    if (!clipboard.memory) throw std::runtime_error("Clipboard allocation failed");
    auto* buffer=static_cast<wchar_t*>(GlobalLock(clipboard.memory));
    if (!buffer) throw std::runtime_error("Clipboard lock failed");
    std::copy(wide.begin(),wide.end(),buffer);
    buffer[wide.size()]=L'\0';
    GlobalUnlock(clipboard.memory);
    if(!current()) return;
    if(!native_open_clipboard_bounded(dialog))
        throw std::runtime_error("Clipboard is busy; nothing was copied. Retry the copy.");
    clipboard.opened=true;
    if(!current()) return;
    // EmptyClipboard synchronously notifies its previous owner. A nested
    // consent/selection change must not publish the obsolete CUE bytes.
    if(!EmptyClipboard()) throw std::runtime_error("Could not empty clipboard");
    if(!current()) return;
    if(!SetClipboardData(CF_UNICODETEXT,clipboard.memory))
        throw std::runtime_error("Could not copy CUE text");
    clipboard.memory=nullptr; // Windows now owns the allocation.
    CloseClipboard();
    clipboard.opened=false;
    if(!current()) return;
    const auto status=L"Reviewed CUE copied (Unicode). Save manually as UTF-8 .cue; no files changed.";
    SetDlgItemTextW(dialog,IDC_PRECISION_SOURCE_HINT,status);
}

// Only this explicit user action can authorize one new external .cue.
// No overwrite path or audio/tag/embedded write API is used.
void save_reviewed_disc_cue(Workspace& state) {
    // Independent product-release fence: per-click consent is not owner approval.
    // This must run before snapshots, dialogs and the create-only backend.
    if (!djmeta::precision_cue_native_operation_allowed(
            djmeta::PrecisionCueNativeOperation::CreateExternalSingle))
        throw std::logic_error(
            "External CUE publication is locked pending separate owner release and host qualification");
    // Recompute the same decision used by the native review controls.
    // The independent owner-release fence above remains the first gate.
    if (!current_cue_review_decision(state).single_ready || !state.release)
        throw std::invalid_argument("Verify the exact edition, selected disc export evidence and owner release");
    const auto chosen = SendDlgItemMessageW(state.dialog, IDC_PRECISION_DISC_PICKER,
                                            CB_GETCURSEL, 0, 0);
    if (chosen == CB_ERR ||
        static_cast<std::size_t>(chosen) >= state.reviewed_exports.size() ||
        !state.reviewed_exports[static_cast<std::size_t>(chosen)])
        throw std::invalid_argument(
            "Only a reviewed disc with an absent sibling CUE can be saved");
    const auto& original = *state.reviewed_exports[static_cast<std::size_t>(chosen)];
    // The same full-release, every-index 75fps gate applies to a single
    // selected disc and to the previously qualified all-disc batch.
    if (const auto* diagnostic = djmeta::validate_precision_cue_selected_disc(
            original, *state.release, static_cast<std::size_t>(chosen))) {
        invalidate_cue_copy(state);
        throw std::invalid_argument(
            std::string("Selected album/disc CUE changed after preview: ") +
            diagnostic);
    }
    // The preview and target-absence evidence must still be current BEFORE
    // showing a confirmation containing the final fully qualified path.
    const auto fresh = djmeta::observe_precision_cue_external_review(original);
    if (!fresh.preflight.source_snapshot_current ||
        !fresh.preflight.target_snapshot_current ||
        fresh.source_snapshot_token != original.request.reviewed_source_snapshot_token ||
        fresh.target_snapshot_token != original.request.reviewed_target_snapshot_token) {
        invalidate_cue_copy(state);
        throw std::invalid_argument(
            "Source or target changed after preview. Review the album and disc again");
    }
    const auto proposal = djmeta::plan_precision_cue_external_export(
        original.request.plan, original.request.mp3_basename);
    if (!proposal.eligible)
        throw std::invalid_argument("Generated CUE no longer qualifies for export");
    const auto destination = original.request.qualified_sibling_directory /
        djmeta::precision_cue_external_detail::utf8_path(proposal.target_cue_basename);
    const std::wstring message =
        L"Create ONE new external CUE at:\r\n\r\n" + destination.wstring() +
        L"\r\n\r\nThis never replaces an existing file and never changes MP3s, "
        L"ID3 tags, ReplayGain, FLAC, embedded CUEs, or rekordbox.\r\n\r\n"
        L"The selected mix edition and disc mapping must be correct.\r\n"
        L"Proceed with this new .cue creation?";
    if (MessageBoxW(state.dialog, message.c_str(), L"Precision CUE - explicit create",
                    MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) != IDYES)
        return;
    // A deliberately distinct approval after the explicit modal user choice.
    // Fresh OS snapshots are collected AGAIN immediately before publication.
    auto confirmed = original;
    confirmed.request.explicitly_approved_for_external_create = true;
    confirmed.request.reviewed_preflight.explicit_user_approval = true;
    const auto created = djmeta::create_confirmed_precision_cue_selected_disc(
        std::move(confirmed), *state.release,
        static_cast<std::size_t>(chosen));
    using Status = djmeta::PrecisionCueExternalCreateStatus;
    switch (created.status) {
    case Status::Created:
        invalidate_cue_copy(state);
        SetDlgItemTextW(state.dialog, IDC_PRECISION_SOURCE_HINT,
            L"New external CUE created. No audio or tags changed. Reopen to review.");
        break;
    case Status::NoOp:
        invalidate_cue_copy(state);
        SetDlgItemTextW(state.dialog, IDC_PRECISION_SOURCE_HINT,
            L"Identical existing CUE retained (no-op). No audio or tags changed.");
        break;
    case Status::PublishedNeedsReview:
        invalidate_cue_copy(state);
        // A generic "nothing changed" error would be false after publish.
        show_text(state.dialog,
            L"WARNING: A new external CUE MAY ALREADY EXIST at the reviewed path.\r\n"
            L"Post-publication verification failed. Preserve the published target.\r\n"
            L"Do not delete, overwrite or automatically restore it.\r\n"
            L"Inspect the sibling .cue and physical MP3 manually.\r\n"
            L"No MP3, ID3, ReplayGain or embedded CUE write was attempted.");
        SetDlgItemTextW(state.dialog, IDC_PRECISION_SOURCE_HINT,
            L"CUE publication uncertain; preserve the target and inspect it.");
        break;
    default:
        invalidate_cue_copy(state);
        throw std::runtime_error(
            "External CUE NOT created: " + created.diagnostic +
            ". Refresh the reviewed preview; existing files were not overwritten");
    }
}

// A single explicit choice creates the complete reviewed multi-disc set.
// All paths and source SHA snapshots are preflighted before the confirmation.
// If an external actor changes a target during publication, some earlier
// CUEs MAY already exist; NEVER silently delete, restore or overwrite them.
void save_all_reviewed_disc_cues(Workspace& state) {
    // A synthetic WM_COMMAND or restored profile cannot bypass owner release.
    if (!djmeta::precision_cue_native_operation_allowed(
            djmeta::PrecisionCueNativeOperation::CreateExternalBatch))
        throw std::logic_error(
            "External CUE batch publication is locked pending separate owner release and host qualification");
    if (!current_cue_review_decision(state).batch_ready || !state.release ||
        state.reviewed_exports.size() < 2 ||
        state.reviewed_exports.size() != state.reviewed_mapping.size())
        throw std::invalid_argument(
            "Verify the exact multi-disc edition and review ALL physical MP3 mappings");
    std::vector<djmeta::PrecisionCueReviewedExternalCreate> batch;
    batch.reserve(state.reviewed_exports.size());
    for (const auto& item : state.reviewed_exports) {
        if (!item) throw std::invalid_argument(
            "Every disc must have an absent, reviewed sibling CUE target");
        batch.push_back(*item);
    }
    const auto before = djmeta::preflight_precision_cue_external_batch(
        batch, *state.release);
    using BatchState = djmeta::PrecisionCueExternalBatchState;
    if (before.state != BatchState::ReadyForConfirmation) {
        invalidate_cue_copy(state);
        throw std::invalid_argument(
            "Batch source, reviewed disc identity or target changed: " +
            before.diagnostic + ". Refresh the complete preview");
    }
    std::wstring question =
        L"Create all " + std::to_wstring(before.target_paths.size()) +
        L" NEW external CUE files?\r\n\r\n";
    for (std::size_t i = 0; i < before.target_paths.size(); ++i) {
        question += L"Disc " + std::to_wstring(i + 1) + L": " +
            before.target_paths[i].wstring() + L"\r\n";
    }
    question +=
        L"\r\nEach file is individually create-only: existing CUEs are NEVER "
        L"replaced, and MP3s/tags are NEVER modified.\r\n"
        L"This multi-file operation is not atomic. An I/O failure after an "
        L"earlier successful creation can leave a PARTIAL result. Published "
        L"CUEs will be preserved, not rolled back.\r\n"
        L"Proceed with ALL reviewed discs?";
    if (MessageBoxW(state.dialog, question.c_str(),
                    L"Precision CUE - create reviewed disc batch",
                    MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) != IDYES)
        return;
    const auto result = djmeta::create_confirmed_precision_cue_external_batch(
        std::move(batch), *state.release, true);
    invalidate_cue_copy(state);
    if (result.state == BatchState::CreatedAll) {
        SetDlgItemTextW(state.dialog, IDC_PRECISION_SOURCE_HINT,
            L"All reviewed external CUEs created and verified. No audio or tags changed.");
        show_text(state.dialog,
            L"Batch complete: " + std::to_wstring(result.created_count) +
            L" new external CUEs created. Reopen or refresh the album "
            L"to re-inspect the new files. No physical media/tags changed.");
        return;
    }
    // Keep the exact path/creation history visible even after approval
    // invalidation. A blanket "nothing happened" report is unsafe when
    // earlier discs were published or a postimage check failed.
    std::wstring outcome = L"EXTERNAL CUE BATCH DID NOT COMPLETE.\r\n";
    outcome += L"Diagnostic: " + from_utf8(result.diagnostic) + L"\r\n";
    outcome += L"Verified newly created: " +
        std::to_wstring(result.created_count) + L" of " +
        std::to_wstring(before.target_paths.size()) + L"\r\n\r\n";
    for (std::size_t i = 0; i < before.target_paths.size(); ++i) {
        const wchar_t* status = L"NOT ATTEMPTED";
        if (i < result.created_count)
            status = L"CREATED AND VERIFIED - RETAIN";
        else if (result.state == BatchState::PublishedNeedsReview &&
                 i == result.failed_disc_index)
            status = L"MAY BE PUBLISHED - INSPECT AND RETAIN";
        else if (i == result.failed_disc_index &&
                 result.state != BatchState::RejectedBeforeCreate)
            status = L"CREATE FAILED / BLOCKED - INSPECT";
        else if (result.state == BatchState::RejectedBeforeCreate)
            status = L"NOT CREATED (BATCH PREFLIGHT REJECTED)";
        outcome += L"Disc " + std::to_wstring(i + 1) + L": " + status +
            L"\r\n" + before.target_paths[i].wstring() + L"\r\n";
    }
    outcome += L"\r\nDo NOT delete, overwrite or automatically restore targets. "
               L"Inspect all listed paths before a fresh review.\r\n"
               L"No MP3, ID3, ReplayGain or embedded CUE was modified.";
    SetDlgItemTextW(state.dialog, IDC_PRECISION_SOURCE_HINT,
        result.state == BatchState::RejectedBeforeCreate
            ? L"CUE batch blocked before creation; inspect targets and refresh."
            : L"PARTIAL / UNCERTAIN CUE batch: preserve files and inspect.");
    show_text(state.dialog, outcome);

}

void start_search(Workspace& state) {
    if(state.retired || state.completing_lookup) return;
    if (state.job && !state.job->ready.load(std::memory_order_acquire))
        return;
    const auto query = to_utf8(url_entry(state.dialog));
    if (query.find("://") != std::string::npos)
        throw std::invalid_argument(
            "Search requires artist and album text, not a provider URL. "
            "For an Apple or Deezer album URL use Look up selected.");
    djmeta::ApplePrecisionCueHttpRequest request;
    request.kind = djmeta::ApplePrecisionCueHttpKind::AlbumSearch;
    request.parameter = query;
    request.storefront = "DE";
    request.user_initiated = true;
    (void)djmeta::apple_precision_cue_http_path(request);
    require_lookup_slot();
    reset_disc_controls(state);
    clear_search_results(state);
    state.deezer_reference.reset();
    auto job = std::make_shared<LookupJob>();
    job->kind = PrecisionCueJobKind::AppleSearch;
    job->worker = std::jthread([job, request](std::stop_token stop) {
        try {
            if (stop.stop_requested()) throw std::runtime_error("Lookup cancelled");
            const auto json = djmeta::fetch_apple_precision_cue_json(request);
            if (stop.stop_requested()) throw std::runtime_error("Lookup cancelled");
            job->hits = djmeta::parse_apple_precision_cue_album_search(json);
        } catch (const std::exception& error) {
            job->error = error.what();
        } catch (...) {
            job->error = "Unexpected Apple search response";
        }
        job->ready.store(true, std::memory_order_release);
    });
    state.lookup_url = query;
    state.input_revision.begin_request();
    g_lookup_pool.jobs.push_back(job);
    state.job = std::move(job);
    update_lookup_ui(state, true);
    show_text(state.dialog, L"Searching official Apple album catalog...\r\n"
                            L"Choose an exact candidate; search results never authorize a CUE.");
    SetTimer(state.dialog, kPollTimer, 250, nullptr);
}

void start_lookup(Workspace& state) {
    if(state.retired || state.completing_lookup) return;
    if (state.job && !state.job->ready.load(std::memory_order_acquire))
        return;
    const auto input = to_utf8(url_entry(state.dialog));
    djmeta::ApplePrecisionCueHttpRequest request;
    request.kind = djmeta::ApplePrecisionCueHttpKind::AlbumLookup;
    request.user_initiated = true;
    std::optional<djmeta::ApplePrecisionCueAlbumHit> selected_album;
    const bool deezer_link =
        input.starts_with("https://www.deezer.com/") ||
        input.starts_with("https://deezer.com/");
    // Preserve the integrated Studio provider authorization boundary before
    // allocating a worker or invalidating existing reviewed state.
    if (deezer_link)
        throw std::invalid_argument(
            "Deezer online lookup is disabled in Music Metadata Studio until "
            "developer API access and deployment rights are verified. "
            "Use Apple Music search or an exact Apple album link; no Deezer request was sent.");
    if (deezer_link && (!state.deezer_reference ||
        state.search_query != input || state.search_hits.empty())) {
        djmeta::DeezerPrecisionCueHttpRequest deezer_request;
        deezer_request.album_id = djmeta::deezer_precision_cue_album_id(input);
        deezer_request.user_initiated = true;
        (void)djmeta::deezer_precision_cue_http_path(deezer_request);
        require_lookup_slot();
        reset_disc_controls(state);
        clear_search_results(state);
        state.deezer_reference.reset();
        auto job = std::make_shared<LookupJob>();
        job->kind = PrecisionCueJobKind::DeezerSearch;
        job->worker = std::jthread([job, deezer_request](std::stop_token stop) {
            try {
                if (stop.stop_requested()) throw std::runtime_error("Lookup cancelled");
                const auto json = djmeta::fetch_deezer_precision_cue_json(deezer_request);
                if (stop.stop_requested()) throw std::runtime_error("Lookup cancelled");
                djmeta::PrecisionCueRelease reference;
                try {
                    reference = djmeta::parse_deezer_precision_cue_album(
                        json, deezer_request.album_id);
                } catch (const std::invalid_argument& error) {
                    const std::string_view reason(error.what());
                    if (reason != "Deezer paginated tracklist requires review" &&
                        reason != "Deezer incomplete album tracklist")
                        throw;
                    const auto count = djmeta::deezer_precision_cue_declared_track_count(
                        json, deezer_request.album_id);
                    std::vector<std::string> pages;
                    for (std::size_t index = 0; index < count; index += 100) {
                        // Sleep only on the background worker, never foobar's UI.
                        for (unsigned tick = 0; tick < 32; ++tick) {
                            if (stop.stop_requested()) throw std::runtime_error("Lookup cancelled");
                            std::this_thread::sleep_for(std::chrono::milliseconds(100));
                        }
                        auto page_request = deezer_request;
                        page_request.track_page = true;
                        page_request.track_index = index;
                        pages.push_back(djmeta::fetch_deezer_precision_cue_json(page_request));
                        if (stop.stop_requested()) throw std::runtime_error("Lookup cancelled");
                    }
                    reference = djmeta::parse_deezer_precision_cue_album_pages(
                        json, deezer_request.album_id, pages);
                }
                djmeta::ApplePrecisionCueHttpRequest apple_search;
                apple_search.kind = djmeta::ApplePrecisionCueHttpKind::AlbumSearch;
                apple_search.parameter = reference.album_title;
                apple_search.storefront = "DE";
                apple_search.user_initiated = true;
                if (stop.stop_requested()) throw std::runtime_error("Lookup cancelled");
                const auto apple_json = djmeta::fetch_apple_precision_cue_json(apple_search);
                if (stop.stop_requested()) throw std::runtime_error("Lookup cancelled");
                job->hits = djmeta::parse_apple_precision_cue_album_search(apple_json);
                job->deezer_reference = std::move(reference);
            } catch (const std::exception& error) {
                job->error = error.what();
            } catch (...) {
                job->error = "Deezer/Apple official catalog lookup failed";
            }
            job->ready.store(true, std::memory_order_release);
        });
        state.lookup_url = input;
        state.input_revision.begin_request();
        g_lookup_pool.jobs.push_back(job);
        state.job = std::move(job);
        update_lookup_ui(state, true);
        show_text(state.dialog,
            L"Reading the official Deezer album identity, then searching Apple's "
            L"high-resolution duration catalog. No audio is downloaded.\r\n"
            L"Choose the exact matching Apple edition before preview.");
        SetTimer(state.dialog, kPollTimer, 250, nullptr);
        return;
    }
    if (deezer_link) {
        // Deezer's whole-second durations never supply frame-accurate markers.
        // A user must choose one Apple candidate, and the complete lookup must
        // match the independent Deezer tracklist before preview is allowed.
        (void)djmeta::deezer_precision_cue_album_id(input);
        const auto choice = SendDlgItemMessageW(state.dialog,
            IDC_PRECISION_ALBUM_RESULTS, CB_GETCURSEL, 0, 0);
        if (choice == CB_ERR ||
            static_cast<std::size_t>(choice) >= state.search_hits.size())
            throw std::invalid_argument("Choose one Apple edition for the Deezer album");
        const auto& hit = state.search_hits[static_cast<std::size_t>(choice)];
        request.parameter = hit.collection_id;
        selected_album = hit;
        request.storefront = "DE";
    } else if (input.starts_with("https://")) {
        const auto parsed = djmeta::parse_apple_precision_cue_album_link(input);
        request.parameter = parsed.collection_id;
        request.storefront = parsed.storefront.empty() ? "DE" : parsed.storefront;
    } else {
        if (input != state.search_query || state.search_hits.empty())
            throw std::invalid_argument(
                "Search for artist and album, then explicitly choose an Apple release");
        const auto choice = SendDlgItemMessageW(state.dialog,
            IDC_PRECISION_ALBUM_RESULTS, CB_GETCURSEL, 0, 0);
        if (choice == CB_ERR ||
            static_cast<std::size_t>(choice) >= state.search_hits.size())
            throw std::invalid_argument("Choose one exact Apple album candidate");
        request.parameter =
            state.search_hits[static_cast<std::size_t>(choice)].collection_id;
        selected_album = state.search_hits[static_cast<std::size_t>(choice)];
        request.storefront = "DE";
    }
    // Search hits never authorize a CUE: fetch the full ordered tracklist
    // in a second, explicitly initiated, rate-limited request.
    (void)djmeta::apple_precision_cue_http_path(request);
    require_lookup_slot();
    reset_disc_controls(state);
    auto job = std::make_shared<LookupJob>();
    job->kind = PrecisionCueJobKind::AppleLookup;
    job->selected_album = std::move(selected_album);
    if (deezer_link) job->deezer_reference = state.deezer_reference;
    job->worker = std::jthread([job, request](std::stop_token stop) {
        try {
            if (stop.stop_requested()) throw std::runtime_error("Lookup cancelled");
            const auto json = djmeta::fetch_apple_precision_cue_json(request);
            if (stop.stop_requested()) throw std::runtime_error("Lookup cancelled");
            auto looked_up = djmeta::parse_apple_precision_cue_lookup(json, request.parameter);
            if (job->selected_album &&
                !djmeta::apple_precision_cue_selection_matches_lookup(
                    *job->selected_album, looked_up))
                throw std::invalid_argument(
                    "Selected Apple album changed between search and lookup "
                    "(title, artist, release ID or track count); search again");
            if (job->deezer_reference) {
                const auto match = djmeta::match_precision_cue_releases(
                    *job->deezer_reference, {looked_up});
                if (match.state != djmeta::PrecisionCueMatchState::Selected)
                    throw std::invalid_argument(
                        djmeta::describe_precision_cue_match_failure(
                            match, *job->deezer_reference, looked_up));
                // Per-track tolerance does not protect a 30-track continuous
                // mix against accumulated whole-second catalog drift. Apple
                // supplies index timing; Deezer is identity evidence only.
                const auto timing = djmeta::audit_precision_cue_source_consensus({
                    {looked_up, 1}, {*job->deezer_reference, 1000}
                });
                const auto catalog_gate =
                    djmeta::classify_precision_cue_deezer_apple_preview(timing);
                if (catalog_gate ==
                        djmeta::PrecisionCueDeezerApplePreviewGate::Blocked) {
                    std::string reason =
                        "Apple/Deezer cumulative durations or edition metadata disagree. "
                        "Preview blocked; Deezer whole-second durations cannot determine CUE frames.";
                    if (timing.first_coarse_conflict) {
                        const auto& first = *timing.first_coarse_conflict;
                        // Only bounded ordinal and numeric data; no untrusted
                        // provider titles are reflected in an error dialog.
                        reason += " First incompatible disc " +
                            std::to_string(first.disc_number) + ", track " +
                            std::to_string(first.track_number) +
                            ": Deezer minus Apple track delta " +
                            std::to_string(first.signed_track_delta_ms) +
                            " ms; cumulative delta " +
                            std::to_string(first.signed_cumulative_delta_ms) +
                            " ms (allowed +/-" +
                            std::to_string(first.allowed_cumulative_delta_ms) +
                            " ms cumulative).";
                    }
                    if (std::find(timing.diagnostics.begin(), timing.diagnostics.end(),
                                  "RELEASE_DATE_PRECISION_REQUIRES_REVIEW") !=
                        timing.diagnostics.end())
                        reason += " Catalog date precision also requires review.";
                    throw std::invalid_argument(reason);
                }
            }
            job->release = std::move(looked_up);
        } catch (const std::exception& error) {
            job->error = error.what();
        } catch (...) {
            job->error = "Unexpected Apple API adapter error";
        }
        job->ready.store(true, std::memory_order_release);
    });
    state.lookup_url = input;
    state.input_revision.begin_request();
    g_lookup_pool.jobs.push_back(job);
    state.job = std::move(job);
    update_lookup_ui(state, true);
    show_text(state.dialog, L"Requesting official Apple album metadata...\r\n"
                            L"foobar2000 remains usable. No files are modified.");
    SetTimer(state.dialog, kPollTimer, 250, nullptr);
}

INT_PTR CALLBACK precision_dialog_proc(HWND dialog, UINT message, WPARAM wp, LPARAM lp) {
    if (message == WM_INITDIALOG) {
        auto* state = reinterpret_cast<Workspace*>(lp);
        const auto init_lease=g_pending_workspace;
        if (!state || init_lease.get()!=state || g_precision_owner) return FALSE;
        state->dialog = dialog;
        g_pending_workspace.reset();
        g_precision_owner=init_lease;
        g_precision_workspace = dialog;
        SetWindowLongPtrW(dialog, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(state));
        // DS_CONTROL participates in the single registered Studio dialog.
        state->dark.AddDialogWithControls(dialog);
        if(state->retired) return FALSE;
        try {
            state->track_grid=load_precision_track_grid_layout();
            state->track_sort_column=state->track_grid.sort_column==0 &&
                !state->track_grid.sort_descending?-1:state->track_grid.sort_column;
            state->track_sort_descending=state->track_grid.sort_descending;
            state->track_table_initialized=initialize_precision_track_table(*state);
        }
        catch(...) { if(!state->retired) EnableWindow(GetDlgItem(dialog,IDC_PRECISION_TRACK_TABLE),FALSE); }
        if(state->retired) return FALSE;
        align_precision_form(*state);
        if(state->retired) return FALSE;
        capture_precision_window_layout(*state);
        // Studio owns geometry and persistence; never restore popup bounds here.
        install_precision_tooltips(*state);
        if(state->retired) return FALSE;
        for(const auto* label:{L"Disc order",L"Reference findings first",L"Reference findings only",L"No reference only",
                L"Catalog differences",L"All advisory findings"})
            SendDlgItemMessageW(dialog,IDC_PRECISION_TRACK_FILTER,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(label));
        SendDlgItemMessageW(dialog,IDC_PRECISION_TRACK_FILTER,CB_SETCURSEL,0,0);
        if(state->retired) return FALSE;
        update_lookup_ui(*state, false);
        if(state->retired) return FALSE;
        reset_disc_controls(*state);
        if(state->retired) return FALSE;
        show_text(dialog, L"Paste an Apple Music or Deezer album URL, or enter artist and album terms and Search albums.\r\n"
                          L"Select the exact candidate before Look up selected. All local files are read only.");
        return TRUE;
    }
    const auto dispatch_lease=g_precision_owner;
    auto* state = reinterpret_cast<Workspace*>(GetWindowLongPtrW(dialog, GWLP_USERDATA));
    if (!state || dispatch_lease.get()!=state || state->retired) return FALSE;
    // The parent also forwards loss of activation. A child HWND does not
    // necessarily receive the top-level modeless window's activation events.
    if(native_workspace_dismisses_tooltip(message,wp) ||
       message==WM_DPICHANGED_AFTERPARENT) {
        dismiss_precision_tooltips(*state);
        if(!precision_workspace_is_current(dialog,state)) return TRUE;
    }
    if (message == WM_DPICHANGED_AFTERPARENT) {
        // The dialog manager scales DS_CONTROL fonts/controls with Studio.
        // Re-align scaled native text fields, then rebase anchors at the
        // new DPI before subsequent parent resizes.
        align_precision_form(*state);
        if(!precision_workspace_is_current(dialog,state)) return TRUE;
        capture_precision_window_layout(*state);
        if(state->tooltips && IsWindow(state->tooltips))
            SendMessageW(state->tooltips,TTM_SETMAXTIPWIDTH,0,
                MulDiv(360,native_window_dpi(dialog),96));
        return TRUE;
    }
    if (message == WM_SHOWWINDOW) {
        if (wp) update_reviewed_actions(*state);
    }
    if (message == WM_SIZE && wp != SIZE_MINIMIZED) {
        resize_precision_window_controls(*state);
        return TRUE;
    }
    if (message == WM_TIMER && wp == kPollTimer) {
        const auto job=state->job;
        if(state->completing_lookup || !job || !job->ready.load(std::memory_order_acquire))
            return TRUE;
        // Nested native control notifications may cancel this result or
        // close the child. Keep both owners alive; consume the job only once.
        state->completing_lookup=true;
        struct CompletionScope {
            Workspace& state;
            ~CompletionScope() {state.completing_lookup=false;}
        } completion{*state};
        KillTimer(dialog,kPollTimer);
        const auto still_owned=[&] {return precision_lookup_owned(*state,*job);};
        const auto still_current=[&] {return precision_lookup_current(*state,*job);};
        const auto discard=[&] {
            // New starts are suppressed while this completion unwinds.
            if(state->retired || (state->job && state->job!=job)) return;
            reset_disc_controls(*state);
            if(state->retired) return;
            clear_search_results(*state);
            if(state->retired) return;
            state->deezer_reference.reset();
        };
        update_lookup_ui(*state,false);
        if(!still_owned()) return TRUE;
        try {
            if (!still_current() || to_utf8(url_entry(dialog)) != state->lookup_url) {
                discard();
                if(still_owned()) show_error(dialog,"Album text or selected release changed during provider request; retry");
            } else if (!job->error.empty()) {
                show_error(dialog,job->error);
            } else if (job->kind != PrecisionCueJobKind::AppleLookup) {
                if(!publish_catalog_candidates(*state,*job) || !still_current()) {
                    discard();
                } else {
                    show_text(dialog, state->search_hits.empty()
                        ? L"No Apple albums found. Refine the album search or use an Apple link."
                        : state->deezer_reference
                            ? L"Deezer album identity loaded (seconds only). Choose the exact "
                              L"Apple edition and click Look up selected. Full tracklist, "
                              L"disc order, mix versions and durations must cross-match."
                            : L"Choose the exact Apple album candidate in the list, then click "
                              L"Look up selected. The full tracklist must still pass review. "
                              L"Wait 3.1 seconds between Apple requests.");
                }
            } else {
                state->release = std::move(job->release);
                initialize_disc_controls(*state);
                if(!still_current()) {discard();} else {
                    try {show_candidate(*state,*state->release);}
                    catch(const std::invalid_argument& error) {
                        if(std::string(error.what()).find("Ambiguous MP3-to-disc assignment")==std::string::npos) throw;
                        if(still_current()) show_text(dialog,
                            L"Multiple MP3-to-disc assignments fit the catalog durations.\r\n"
                            L"Choose each disc and its MP3, click Assign disc, then Preview reviewed mapping.\r\n"
                            L"No files are changed.");
                    }
                    if(!still_current()) discard();
                }
            }
        } catch(const std::exception& error) {
            if(still_owned()) show_error(dialog,error.what());
        } catch(...) {
            if(still_owned()) show_error(dialog,"Provider completion could not be displayed; review again.");
        }
        if(still_owned()) state->job.reset();
        if(precision_workspace_is_current(dialog,state) && !state->job) {
            update_optional_reference_controls(*state,true); // retain completion guard
            if(precision_workspace_is_current(dialog,state) && !state->reviewed_preview_ready)
                update_precision_mapping_progress(*state);
            if(precision_workspace_is_current(dialog,state))
                EnableWindow(GetDlgItem(dialog,IDC_PRECISION_MAPPING_ACTIONS),
                    state->release && !state->files.empty() &&
                    state->reviewed_mapping.size()==state->files.size());
        }
        return TRUE;
    }
    if (message == kNativeQueryKeyMessage) {
        const HWND query=GetDlgItem(dialog,IDC_PRECISION_APPLE_LINK);
        const HWND albums=GetDlgItem(dialog,IDC_PRECISION_ALBUM_RESULTS);
        const HWND source=reinterpret_cast<HWND>(lp);
        const bool candidate=source==albums;
        // Both actual controls own IME handling. A hidden/disabled result
        // list, open dropdown or unrelated HWND cannot activate an edition.
        if((source!=query && !candidate) || !IsWindowVisible(source) ||
           (candidate && (!IsWindowEnabled(albums) ||
                          SendMessageW(albums,CB_GETDROPPEDSTATE,0,0))))
            return TRUE;
        const bool pending=state->job!=nullptr;
        int request_id=candidate ? IDC_PRECISION_LOOKUP : IDC_PRECISION_SEARCH;
        if(!candidate && wp==VK_RETURN && !pending) {
            // Select a button from bounded text only. Its existing handler
            // owns empty/long/Unicode validation and the inline error boundary.
            // Escape must work even when the input is empty or invalid.
            wchar_t input[513]{};
            GetDlgItemTextW(dialog,IDC_PRECISION_APPLE_LINK,input,513);
            if(std::wstring_view(input).find(L"://")!=std::wstring_view::npos)
                request_id=IDC_PRECISION_LOOKUP;
        }
        const int action_id=pending ? IDC_PRECISION_CANCEL_LOOKUP : request_id;
        const HWND action=GetDlgItem(dialog,action_id);
        const auto key_action=native_query_key_action(static_cast<UINT>(wp),
            (GetKeyState(VK_CONTROL)&0x8000)!=0,
            (GetKeyState(VK_SHIFT)&0x8000)!=0,
            (GetKeyState(VK_MENU)&0x8000)!=0,
            true,pending,false,action && IsWindowEnabled(action)!=FALSE);
        if(key_action==NativeQueryKeyAction::Search) {
            if(candidate) {
                const auto row=SendMessageW(albums,CB_GETCURSEL,0,0);
                const auto count=SendMessageW(albums,CB_GETCOUNT,0,0);
                if(row==CB_ERR || count<0 ||
                   static_cast<std::size_t>(row)>=state->search_hits.size() ||
                   static_cast<std::size_t>(count)!=state->search_hits.size()) {
                    show_text(dialog,L"Choose one exact album candidate before lookup. No request was started.");
                    return TRUE;
                }
            }
            SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(request_id,BN_CLICKED),
                reinterpret_cast<LPARAM>(GetDlgItem(dialog,request_id)));
        } else if(key_action==NativeQueryKeyAction::Cancel ||
                key_action==NativeQueryKeyAction::Close)
            SendMessageW(dialog,WM_COMMAND,MAKEWPARAM(IDCANCEL,BN_CLICKED),0);
        return TRUE;
    }
    if(message==WM_CONTEXTMENU) {
        const HWND requested=reinterpret_cast<HWND>(wp);
        if(requested==GetDlgItem(dialog,IDC_PRECISION_DISC_PICKER) ||
           requested==GetDlgItem(dialog,IDC_PRECISION_MP3_PICKER) ||
           requested==GetDlgItem(dialog,IDC_PRECISION_MAPPING_ACTIONS)) {
            try { show_precision_mapping_menu(*state,requested,lp); }
            catch(...) { /* Unavailable mapping context never dispatches a menu action. */ }
            return TRUE;
        }
    }
    if(message==WM_NOTIFY && lp) {
        const auto* header=reinterpret_cast<const NMHDR*>(lp);
        if(header->idFrom==IDC_PRECISION_TRACK_TABLE &&
           header->hwndFrom==GetDlgItem(dialog,IDC_PRECISION_TRACK_TABLE)) {
            // The dialog owns only these two notifications. Other list-view
            // messages (in particular LVN_ITEMCHANGING and custom draw) must
            // retain the default result, not be consumed as handled.
            if(header->code!=LVN_COLUMNCLICK && header->code!=LVN_ITEMCHANGED)
                return FALSE;
            if(state->track_navigation_busy) return FALSE;
            try {
                if(header->code==LVN_COLUMNCLICK) {
                    const auto column=reinterpret_cast<const NMLISTVIEW*>(lp)->iSubItem;
                    if(state->reviewed_preview_ready && state->structured_review &&
                       column>=0 && column<kPrecisionTrackColumns) {
                        ++state->action_revision;
                        state->track_sort_descending=state->track_sort_column==column && !state->track_sort_descending;
                        state->track_sort_column=column;
                        reproject_precision_track_view(*state);
                    }
                } else if(header->code==LVN_ITEMCHANGED) {
                    const auto* item=reinterpret_cast<const NMLISTVIEW*>(lp);
                    if((item->uChanged&LVIF_STATE) && (item->uNewState&LVIS_SELECTED) &&
                       !(item->uOldState&LVIS_SELECTED))
                        navigate_precision_table_selection(*state,item->iItem);
                }
            } catch(...) { if(!state->retired) reset_precision_track_navigation(*state); }
            // These notifications have no veto result. Do not retain a
            // nonzero DWLP_MSGRESULT from a previous nested dialog message.
            if(!precision_workspace_is_current(dialog,state)) return FALSE;
            SetWindowLongPtrW(dialog,DWLP_MSGRESULT,0);
            return TRUE;
        }
    }
    if (message == WM_COMMAND) {
        if(LOWORD(wp)==IDC_PRECISION_MAPPING_ACTIONS && HIWORD(wp)==BN_CLICKED) {
            const auto button=GetDlgItem(dialog,IDC_PRECISION_MAPPING_ACTIONS);
            if(reinterpret_cast<HWND>(lp)==button) {
                try { show_precision_mapping_menu(*state,button,static_cast<LPARAM>(-1)); }
                catch(...) { /* Unavailable mapping context never dispatches a menu action. */ }
            }
            return TRUE;
        }
        if(LOWORD(wp)==kPrecisionMappingSwapCommand) {
            try { swap_selected_disc_assignment(*state); }
            catch(const std::exception& error) {
                const auto hint=L"Mapping swap blocked: "+from_utf8(error.what());
                if(!state->retired) SetDlgItemTextW(dialog,IDC_PRECISION_SOURCE_HINT,hint.c_str());
            }
            return TRUE;
        }
        if(LOWORD(wp)==kPrecisionMappingUndoCommand || LOWORD(wp)==kPrecisionMappingRedoCommand) {
            const bool redo=LOWORD(wp)==kPrecisionMappingRedoCommand;
            try { if(redo) redo_disc_mapping(*state); else undo_disc_mapping(*state); }
            catch(const std::exception& error) {
                const auto hint=std::wstring(redo?L"Mapping redo blocked: ":L"Mapping undo blocked: ")+from_utf8(error.what());
                if(!state->retired) SetDlgItemTextW(dialog,IDC_PRECISION_SOURCE_HINT,hint.c_str());
            }
            return TRUE;
        }
        if((LOWORD(wp)==IDC_PRECISION_OPTIONAL_IMPORT || LOWORD(wp)==IDC_PRECISION_OPTIONAL_CLEAR) &&
           HIWORD(wp)==BN_CLICKED) {
            try { edit_precision_optional_references(*state,LOWORD(wp)==IDC_PRECISION_OPTIONAL_CLEAR); }
            catch(const std::exception& error) {
                if(!state->retired) {
                    const auto hint=L"Reference unchanged: "+from_utf8(error.what());
                    SetDlgItemTextW(dialog,IDC_PRECISION_SOURCE_HINT,hint.c_str());
                }
            } catch(...) {
                if(!state->retired) SetDlgItemTextW(dialog,IDC_PRECISION_SOURCE_HINT,L"Reference unavailable; no change applied.");
            }
            return TRUE;
        }
        if(LOWORD(wp)==IDC_PRECISION_OPTIONAL_FORMAT && HIWORD(wp)==BN_CLICKED) {
            if(state->copying_cue || state->editing_optional_sources || state->rendering_candidate ||
               state->job || state->completing_lookup) return TRUE;
            state->copying_cue=true;
            struct CopyFormatScope {Workspace& state; ~CopyFormatScope(){state.copying_cue=false;}} scope{*state};
            try {
                native_copy_audit_text_to_clipboard(dialog,
                    L"@precision-cue-offline-v1\tspotify-web-ms\r\n"
                    L"album\tREPLACE-ID\tREPLACE-ALBUM\tREPLACE-ARTIST\t\t\r\n"
                    L"track\t1\t1\t123456\tREPLACE-TRACK\tREPLACE-ARTIST\r\n");
                if(!state->retired) SetDlgItemTextW(dialog,IDC_PRECISION_SOURCE_HINT,
                    L"Example copied. Replace all fields; formats: spotify-web-ms, amazon-web-s, amazon-device-ms. Import only reviewed complete data.");
            } catch(...) {
                if(!state->retired) SetDlgItemTextW(dialog,IDC_PRECISION_SOURCE_HINT,L"Could not copy reference format; retry.");
            }
            return TRUE;
        }
        if (LOWORD(wp) == IDC_PRECISION_APPLE_LINK && HIWORD(wp) == EN_CHANGE) {
            cancel_pending_lookup(*state, false);
            state->input_revision.input_changed();
            reset_disc_controls(*state);
            clear_search_results(*state);
            state->deezer_reference.reset();
            return TRUE;
        }
        if (LOWORD(wp) == IDC_PRECISION_ALBUM_RESULTS && HIWORD(wp) == CBN_SELCHANGE) {
            state->input_revision.input_changed();
            reset_disc_controls(*state);
            return TRUE;
        }
        if (LOWORD(wp) == IDC_PRECISION_CANCEL_LOOKUP && HIWORD(wp) == BN_CLICKED) {
            cancel_pending_lookup(*state, true);
            return TRUE;
        }
        if (LOWORD(wp) == IDC_PRECISION_SEARCH && HIWORD(wp) == BN_CLICKED) {
            try { start_search(*state); }
            catch (const std::exception& error) { if(!state->retired) show_error(dialog, error.what()); }
            return TRUE;
        }
        if (LOWORD(wp) == IDC_PRECISION_EDITION_CONFIRMED && HIWORD(wp) == BN_CLICKED) {
            ++state->action_revision;
            update_reviewed_actions(*state);
            return TRUE;
        }
        if (LOWORD(wp) == IDC_PRECISION_SAVE_CUE && HIWORD(wp) == BN_CLICKED) {
            const auto revision=state->review_revision,action=state->action_revision;
            const bool locked=!djmeta::precision_cue_native_operation_allowed(
                djmeta::PrecisionCueNativeOperation::CreateExternalSingle);
            try { save_reviewed_disc_cue(*state); }
            catch (const std::exception& error) {
                show_precision_operation_failure(*state,revision,action,locked,L"Create blocked: ",error.what());
            }
            return TRUE;
        }
        if (LOWORD(wp) == IDC_PRECISION_SAVE_ALL_CUES && HIWORD(wp) == BN_CLICKED) {
            const auto revision=state->review_revision,action=state->action_revision;
            const bool locked=!djmeta::precision_cue_native_operation_allowed(
                djmeta::PrecisionCueNativeOperation::CreateExternalBatch);
            try { save_all_reviewed_disc_cues(*state); }
            catch (const std::exception& error) {
                show_precision_operation_failure(*state,revision,action,locked,L"Create blocked: ",error.what());
            }
            return TRUE;
        }
        if (LOWORD(wp) == IDC_PRECISION_COPY_CUE && HIWORD(wp) == BN_CLICKED) {
            const auto revision=state->review_revision,action=state->action_revision;
            try { copy_reviewed_disc_cue(*state); }
            catch (const std::exception& error) {
                show_precision_operation_failure(*state,revision,action,true,L"Copy failed: ",error.what());
            }
            return TRUE;
        }
        if (LOWORD(wp) == IDC_PRECISION_LOOKUP && HIWORD(wp) == BN_CLICKED) {
            try { start_lookup(*state); }
            catch (const std::exception& error) { if(!state->retired) show_error(dialog, error.what()); }
            return TRUE;
        }
        if(LOWORD(wp)==IDC_PRECISION_TRACK_FILTER && HIWORD(wp)==CBN_SELCHANGE) {
            if(state->track_navigation_busy) return TRUE;
            ++state->action_revision;
            state->track_sort_column=-1;
            state->track_sort_descending=false;
            try { reproject_precision_track_view(*state); }
            catch(...) { if(!state->retired) reset_precision_track_navigation(*state); }
            return TRUE;
        }
        if(LOWORD(wp)==IDC_PRECISION_TRACK_PICKER && HIWORD(wp)==CBN_SELCHANGE) {
            try { navigate_precision_track_selection(*state); }
            catch(...) { if(!state->retired) reset_precision_track_navigation(*state); }
            return TRUE;
        }
        if (LOWORD(wp) == IDC_PRECISION_DISC_PICKER && HIWORD(wp) == CBN_SELCHANGE) {
            const auto action=++state->action_revision;
            const auto revision=state->review_revision;
            const auto current=[&] {
                return precision_workspace_is_current(dialog,state) &&
                    state->review_revision==revision && state->action_revision==action;
            };
            const auto disc = SendDlgItemMessageW(dialog, IDC_PRECISION_DISC_PICKER,
                                                   CB_GETCURSEL, 0, 0);
            if(!current()) return TRUE;
            const auto selected = disc >= 0 &&
                static_cast<std::size_t>(disc) < state->reviewed_mapping.size()
                ? state->reviewed_mapping[static_cast<std::size_t>(disc)]
                : state->files.size();
            SendDlgItemMessageW(dialog, IDC_PRECISION_MP3_PICKER, CB_SETCURSEL,
                selected < state->files.size() ? static_cast<WPARAM>(selected)
                                               : static_cast<WPARAM>(-1), 0);
            if(!current()) return TRUE;
            if(disc>=0) navigate_precision_disc_report(*state,static_cast<std::size_t>(disc));
            if(!precision_workspace_is_current(dialog,state) || state->action_revision!=action) return TRUE;
            try { rebuild_precision_track_navigation(*state); }
            catch(...) { if(!state->retired) reset_precision_track_navigation(*state); }
            if(!precision_workspace_is_current(dialog,state) || state->action_revision!=action) return TRUE;
            update_disc_assignment_actions(*state);
            if(precision_workspace_is_current(dialog,state) && state->action_revision==action)
                update_reviewed_actions(*state);
            return TRUE;
        }
        if (LOWORD(wp) == IDC_PRECISION_MP3_PICKER && HIWORD(wp) == CBN_SELCHANGE) {
            try { inspect_disc_assignment_choices(*state); }
            catch(const std::exception& error) {
                const auto hint=L"Mapping choices blocked: "+from_utf8(error.what());
                if(!state->retired) SetDlgItemTextW(dialog,IDC_PRECISION_SOURCE_HINT,hint.c_str());
            }
            return TRUE;
        }
        if (LOWORD(wp) == IDC_PRECISION_CLEAR_DISC && HIWORD(wp) == BN_CLICKED) {
            try { clear_selected_disc_assignment(*state); }
            catch (const std::exception& error) {
                const auto hint=L"Assignment unchanged: "+from_utf8(error.what());
                if(!state->retired) SetDlgItemTextW(dialog,IDC_PRECISION_SOURCE_HINT,hint.c_str());
            }
            return TRUE;
        }
        if (LOWORD(wp) == IDC_PRECISION_ASSIGN_DISC && HIWORD(wp) == BN_CLICKED) {
            try { assign_selected_disc(*state); }
            catch (const std::exception& error) {
                if(IsWindow(dialog) && g_precision_workspace==dialog &&
                   GetWindowLongPtrW(dialog,GWLP_USERDATA)==reinterpret_cast<LONG_PTR>(state))
                    show_error(dialog,error.what());
            }
            return TRUE;
        }
        if (LOWORD(wp) == IDC_PRECISION_PREVIEW_ASSIGNED && HIWORD(wp) == BN_CLICKED) {
            try {
                if (!state->release) throw std::invalid_argument("No album loaded");
                show_candidate(*state, *state->release, state->reviewed_mapping);
            } catch (const std::exception& error) { if(!state->retired) show_error(dialog, error.what()); }
            return TRUE;
        }
        if (LOWORD(wp) == IDCANCEL && HIWORD(wp) == BN_CLICKED) {
            // ESC sends IDCANCEL without a button HWND; Close has its HWND.
            if (lp == 0 && state->job) {
                cancel_pending_lookup(*state, true);
                return TRUE;
            }
            SendMessageW(GetParent(dialog), kPrecisionCueBackToStudio, 0,
                reinterpret_cast<LPARAM>(dialog));
            return TRUE;
        }
    }
    if (message == WM_CLOSE) {
        SendMessageW(GetParent(dialog), kPrecisionCueBackToStudio, 0,
            reinterpret_cast<LPARAM>(dialog));
        return TRUE;
    }
    if (message == WM_DESTROY) {
        // Read normal/maximized placement before NCDESTROY invalidates the HWND.
        // Only the outer Studio workspace persists window geometry. This
        // child owns its independent visual-only table profile.
        try {
            if(const auto layout=capture_precision_track_grid(*state))
                store_precision_track_grid_layout(*layout);
        } catch(...) { /* Invalid display configuration cannot block close. */ }
        return TRUE;
    }
    if (message == WM_NCDESTROY) {
        state->retired=true;
        KillTimer(dialog, kPollTimer);
        state->input_revision.cancel_request();
        if (state->job) state->job->worker.request_stop();
        state->job.reset(); // The pool retains live workers; never join on close.
        if (state->tooltips && IsWindow(state->tooltips)) DestroyWindow(state->tooltips);
        if (g_precision_workspace == dialog) g_precision_workspace = nullptr;
        SetWindowLongPtrW(dialog, GWLP_USERDATA, 0);
        if(g_precision_owner==dispatch_lease) g_precision_owner.reset();
        // Active dispatch leases release state only after nested teardown unwinds.
        return TRUE;
    }
    return FALSE;
}

// The same creation path is exercised by the original-host QA. An owned
// DS_CONTROL child keeps one top-level Studio window and cannot outlive it.
HWND create_precision_dialog(HWND studio, std::unique_ptr<Workspace> state) {
    if (!studio || !IsWindow(studio))
        throw std::invalid_argument("Precision CUE requires an open Studio workspace");
    if(g_pending_workspace || g_precision_owner)
        throw std::runtime_error("Precision CUE workspace creation already active");
    const std::shared_ptr<Workspace> owner(std::move(state));
    Workspace* const raw=owner.get();
    g_pending_workspace=owner;
    const HWND window = CreateDialogParamW(
        core_api::get_my_instance(), MAKEINTRESOURCEW(IDD_PRECISION_CUE_PREVIEW),
        studio, precision_dialog_proc, reinterpret_cast<LPARAM>(raw));
    if(g_pending_workspace==owner) g_pending_workspace.reset();
    if (!window || !precision_workspace_is_current(window,raw)) {
        if(window && IsWindow(window) && GetParent(window)==studio &&
           GetWindowLongPtrW(window,GWLP_USERDATA)==reinterpret_cast<LONG_PTR>(raw))
            DestroyWindow(window);
        throw std::runtime_error("Failed to create Precision CUE native preview");
    }
    const HWND query=GetDlgItem(window,IDC_PRECISION_APPLE_LINK);
    if(!query || !SetWindowSubclass(query,native_query_edit_keyboard_proc,1,
            reinterpret_cast<DWORD_PTR>(&raw->query_keyboard))) {
        DestroyWindow(window);
        throw std::runtime_error("Failed to initialize Precision CUE keyboard input");
    }
    const HWND albums=GetDlgItem(window,IDC_PRECISION_ALBUM_RESULTS);
    if(!albums || !SetWindowSubclass(albums,native_query_combo_keyboard_proc,1,
            reinterpret_cast<DWORD_PTR>(&raw->album_keyboard))) {
        DestroyWindow(window);
        throw std::runtime_error("Failed to initialize Precision CUE candidate keyboard input");
    }
    return window;
}

void open_precision_workspace(HWND studio, metadb_handle_list_cref handles, StudioCueReviewCheck review_check,
                              StudioCuePreviewNotice preview_notice,const std::vector<std::size_t>& source_ids) {
    if (!studio || !IsWindow(studio)) return;
    // Never retarget a surviving popup belonging to another workspace.
    if (g_precision_workspace && IsWindow(g_precision_workspace) &&
        GetParent(g_precision_workspace) != studio)
        DestroyWindow(g_precision_workspace);
    if (g_precision_workspace && IsWindow(g_precision_workspace)) {
        // A second context-menu invocation is a NEW selection, not an
        // authorization to reuse the previous MP3, album or reviewed CUE.
        // Cancel only the UI's interest in an in-flight lookup; the job pool
        // still owns and safely joins its worker independently of the HWND.
        const auto active_lease=g_precision_owner;
        const HWND active_dialog=g_precision_workspace;
        auto* active = reinterpret_cast<Workspace*>(
            GetWindowLongPtrW(active_dialog, GWLP_USERDATA));
        if (!active || active_lease.get()!=active || active->retired || active->completing_lookup) return;
        {
            KillTimer(g_precision_workspace, kPollTimer);
            active->input_revision.cancel_request();
            if (active->job) active->job->worker.request_stop();
            active->job.reset();
            reset_disc_controls(*active);
            clear_search_results(*active);
            active->deezer_reference.reset();
            active->lookup_url.clear();
            active->studio_review_check = std::move(review_check);
            active->studio_preview_notice = std::move(preview_notice);
            active->files.clear(); // A rejected new selection cannot reuse old files.
            update_lookup_ui(*active, false);
            try {
                auto captured=capture_files(handles,source_ids); // physical read-only revalidation
                if(!precision_workspace_is_current(active_dialog,active)) return;
                active->files=std::move(captured);
                show_text(active_dialog,
                    L"Selection refreshed from the marked Studio tracks.\r\n"
                    L"Previous edition, disc assignments and CUE approval were cleared.\r\n"
                    L"Look up the exact album again; no media or CUE was changed.");
            } catch (const std::exception& error) {
                if(precision_workspace_is_current(active_dialog,active)) show_error(active_dialog,error.what());
            }
        }
        if(!precision_workspace_is_current(active_dialog,active)) return;
        ShowWindow(active_dialog, SW_SHOW);
        if(precision_workspace_is_current(active_dialog,active))
            SetFocus(GetDlgItem(active_dialog, IDC_PRECISION_APPLE_LINK));
        return;
    }
    try {
        auto state = std::make_unique<Workspace>();
        state->studio_review_check = std::move(review_check);
        state->studio_preview_notice = std::move(preview_notice);
        // A rejected physical selection is NOT a failed native HWND load.
        // Distinguish these cases in the real Win32/x64 host diagnostics
        // without logging a user's audio path, basename or private tags.
        // Continue to reject unqualified sources before any CUE operation.
        try {
            state->files = capture_files(handles,source_ids);
        } catch (const std::exception& error) {
            // Public Windows runner logs may include window TITLES but must
            // never contain the user's path or metadata values. Classify the
            // qualification gate using fixed, privacy-safe categories. The
            // existing fail-closed safety check remains exactly unchanged.
            const std::string why(error.what());
            const char* const category=
                why.find("between one and eight")!=std::string::npos
                    ? "Precision CUE - Reject selection count" :
                why.find("virtual CUE subsongs")!=std::string::npos
                    ? "Precision CUE - Reject virtual subsong" :
                why.find("requires a physical local drive MP3 path")!=std::string::npos
                    ? (why.find("path form=file-uri")!=std::string::npos
                        ? "Precision CUE - Reject file-uri path" :
                       why.find("path form=drive-absolute")!=std::string::npos
                        ? "Precision CUE - Reject drive-absolute path" :
                       why.find("path form=slash-drive-absolute")!=std::string::npos
                        ? "Precision CUE - Reject slash-drive path" :
                       why.find("path form=extended-device-path")!=std::string::npos
                        ? "Precision CUE - Reject device path" :
                       why.find("path form=unc-path")!=std::string::npos
                        ? "Precision CUE - Reject UNC path" :
                       why.find("path form=rooted-no-drive")!=std::string::npos
                        ? "Precision CUE - Reject rooted path" :
                       why.find("path form=relative-or-unknown")!=std::string::npos
                        ? "Precision CUE - Reject relative path" :
                       why.find("path form=other-uri")!=std::string::npos
                        ? (why.find("scheme=virtual-unpack")!=std::string::npos
                            ? "Precision CUE - Reject virtual unpack" :
                           why.find("scheme=remote-http")!=std::string::npos
                            ? "Precision CUE - Reject remote stream" :
                           why.find("scheme=virtual-archive")!=std::string::npos
                            ? "Precision CUE - Reject archive stream" :
                            "Precision CUE - Reject unsupported scheme") :
                        "Precision CUE - Reject unknown path form") :
                why.find("symlinks/aliases unsupported")!=std::string::npos
                    ? "Precision CUE - Reject noncanonical source" :
                why.find("identity could not be verified")!=std::string::npos
                    ? "Precision CUE - Reject file identity" :
                why.find("changed during metadata inspection")!=std::string::npos
                    ? "Precision CUE - Reject source race" :
                why.find("Duplicate or case-ambiguous MP3")!=std::string::npos
                    ? "Precision CUE - Reject duplicate names" :
                why.find("One physical MP3 appears more than once")!=std::string::npos
                    ? "Precision CUE - Reject physical alias" :
                why.find("physical MP3 identities are incomplete")!=std::string::npos
                    ? "Precision CUE - Reject invalid identity" :
                    "Precision CUE - Reject metadata inspection";
            std::string caption(category);
            if (why.find("requires a physical local drive MP3 path")!=std::string::npos) {
                const auto start=why.find("scheme-token=");
                if(start!=std::string::npos) {
                    const auto first=start+std::string("scheme-token=").size();
                    const auto last=why.find(',',first);
                    const auto token=why.substr(first,last==std::string::npos
                        ? std::string::npos:last-first);
                    // Only protocol syntax; revalidate before putting it in
                    // a window title that the public runner may record.
                    if(token.size()<=18 && !token.empty() &&
                       djmeta::precision_cue_foobar_safe_scheme_token(
                           token+"://") == token)
                        caption+=" ["+token+"]";
                }
            }
            popup_message::g_show(error.what(),caption.c_str());
            return;
        }
        const HWND window = create_precision_dialog(studio, std::move(state));
        ShowWindow(window, SW_SHOW);
        UpdateWindow(window);
    } catch (const std::exception& error) {
        popup_message::g_show(error.what(),
            "Precision CUE - Native workspace failed");
    }
}

#ifdef MMS_DIALOG_DISPATCH_QA
#include "../../tests/precision_original_dialog_qa.inl"
#endif

} // namespace

#ifdef MMS_DIALOG_DISPATCH_QA
void run_precision_original_dialog_qa(HWND studio, void (*invalidate)(HWND),
                                     const std::function<std::wstring(bool)>& check_plan,
                                     StudioCuePreviewNotice preview_notice,
                                     const std::function<void(std::size_t,bool)>& history_qa,
                                     const std::function<std::wstring()>& audit_qa) {
    run_precision_dialog_qa_impl(studio,invalidate,check_plan,std::move(preview_notice),history_qa,audit_qa);
}
#endif

void open_studio_precision_cue_generator(HWND studio, metadb_handle_list_cref handles, StudioCueReviewCheck review_check,
                              StudioCuePreviewNotice preview_notice,const std::vector<std::size_t>& source_ids) {
    open_precision_workspace(studio, handles, std::move(review_check), std::move(preview_notice),source_ids);
}

HWND studio_precision_cue_view(HWND studio) {
    return studio && g_precision_workspace && IsWindow(g_precision_workspace) &&
        GetParent(g_precision_workspace) == studio ? g_precision_workspace : nullptr;
}

void dismiss_studio_precision_cue_tooltips(HWND studio) noexcept {
    const HWND pane=studio_precision_cue_view(studio);
    if(!pane) return;
    const auto lease=g_precision_owner;
    if(!lease || !precision_workspace_is_current(pane,lease.get())) return;
    dismiss_precision_tooltips(*lease);
}

// Explicit Studio Audit/Copy audit shares the current native CUE decision.
// Fixed status text only: never copy provider data, paths, raw CUE text or
// callback diagnostics into the path-free batch receipt. No new approval.
std::wstring studio_precision_cue_audit_summary(HWND studio,std::wstring* structured_summary,
    std::vector<StudioCueSourceAuditRow>* source_rows) {
    if(structured_summary) structured_summary->clear();
    if(source_rows) source_rows->clear();
    const HWND pane=studio_precision_cue_view(studio);
    if(!pane) return L"Precision CUE: no active preview.";
    const auto audit_lease=g_precision_owner;
    auto* state=reinterpret_cast<Workspace*>(GetWindowLongPtrW(pane,GWLP_USERDATA));
    if(!state || audit_lease.get()!=state || state->retired) return L"Precision CUE: review evidence unavailable.";
    if(state->job) return L"Precision CUE: lookup pending; no current postimage.";
    try {
        const auto revision=state->review_revision;
        const auto action=state->action_revision;
        bool source_review_current=false;
        const auto decision=current_cue_review_decision(*state,&source_review_current);
        const auto current=[&] {
            return precision_workspace_is_current(pane,state) &&
                state->review_revision==revision && state->action_revision==action &&
                state->reviewed_preview_ready && state->structured_review.has_value() && !state->job;
        };
        // A read-only structured review is meaningful BEFORE consent, and
        // also when an existing sibling blocks creation. Never convert these
        // rows into readiness; preserve the independent dispatch decision.
        if((structured_summary || source_rows) && source_review_current && current()) {
            const auto evidence=*state->structured_review;
            const auto old_targets=state->structured_targets;
            const auto old_ordinals=state->structured_source_ordinals;
            const auto files=state->files;
            const auto mapping=state->reviewed_mapping;
            const auto cues=state->reviewed_cues;
            const auto release=state->release;
            const auto reference=state->deezer_reference;
            const auto optional=state->optional_sources;
            std::vector<StudioCueSourceAuditRow> staged;
            bool fresh=true;
            try {
                if(!release || evidence.state==djmeta::PrecisionCueStudioHandoffState::Blocked ||
                   evidence.rows.size()!=release->tracks.size() ||
                   evidence.optional_provider_evidence.size()!=optional.size() || files.empty() ||
                   mapping.size()!=files.size() || cues.size()!=files.size() ||
                   old_targets.size()!=files.size() || old_ordinals.size()!=files.size() ||
                   precision_review_mapping_blocker(*state))
                    throw std::invalid_argument("Structured review shape changed");
                djmeta::PrecisionCuePreviewRequest request;
                request.apple_only_review=!reference.has_value();
                if(reference) request.reference=*reference;
                request.candidates={*release};
                request.reviewed_physical_index_by_disc=mapping;
                std::vector<djmeta::PrecisionCueStudioSourceView> sources;
                std::set<std::size_t> ordinals;
                for(const auto& file:files) {
                    if(file.studio_source_index==static_cast<std::size_t>(-1) ||
                       file.studio_source_index!=old_ordinals[sources.size()] ||
                       !ordinals.insert(file.studio_source_index).second)
                        throw std::invalid_argument("Studio source ordinal changed");
                    request.physical_discs.push_back({file.basename,file.duration_ms});
                    request.physical_source_identity_by_selection.push_back(precision_studio_identity(file));
                    sources.push_back(probe_precision_studio_source(file));
                    if(!current()) return L"Precision CUE: review evidence unavailable.";
                    if(sources.back().measured_duration_ms!=file.duration_ms)
                        throw std::invalid_argument("Studio source duration changed");
                }
                const auto assembled=djmeta::make_precision_cue_release_preview(request);
                if(assembled.discs.size()!=files.size() || assembled.physical_index_by_disc!=mapping)
                    throw std::invalid_argument("Structured plan changed");
                staged.resize(files.size());
                for(std::size_t disc=0;disc<mapping.size();++disc) {
                    const auto source=mapping[disc];
                    if(source>=files.size() || assembled.discs[disc].external_cue_utf8!=cues[disc])
                        throw std::invalid_argument("Structured CUE bytes changed");
                    const auto& file=files[source];
                    const auto observed=djmeta::inspect_precision_cue_existing_target(
                        assembled.discs[disc],file.physical_absolute_path,file.basename);
                    if(!current()) return L"Precision CUE: review evidence unavailable.";
                    if(observed.state!=old_targets[disc].state ||
                       observed.observed_different_cue!=old_targets[disc].observed_different_cue ||
                       observed.state==djmeta::PrecisionCueExistingTargetState::Unqualified)
                        throw std::invalid_argument("Structured reference changed or unavailable");
                    auto& row=staged[source];
                    row.source_index=file.studio_source_index;
                    row.disc_number=disc+1;
                    row.review_required=evidence.state==djmeta::PrecisionCueStudioHandoffState::RowsRequireReview;
                }
                for(const auto& row:evidence.rows) {
                    const auto source=row.physical_selection_index;
                    if(source>=sources.size() || row.disc_number==0 || row.disc_number>mapping.size() ||
                       mapping[row.disc_number-1]!=source ||
                       row.physical_source_identity!=sources[source].physical_source_identity ||
                       row.measured_physical_disc_duration_ms!=sources[source].measured_duration_ms ||
                       row.optional_track_evidence.size()!=optional.size())
                        throw std::invalid_argument("Structured source binding changed");
                    for(std::size_t n=0;n<optional.size();++n)
                        if(row.optional_track_evidence[n].provider!=optional[n].release.provider ||
                           row.optional_track_evidence[n].provider_release_id!=optional[n].release.provider_release_id ||
                           row.optional_track_evidence[n].format!=optional[n].format)
                            throw std::invalid_argument("Structured offline evidence binding changed");
                    auto& item=staged[source];
                    ++item.tracks;
                    using Ref=djmeta::PrecisionCueStudioReferenceState;
                    switch(row.reference_state) {
                    case Ref::NotProvided: ++item.reference_not_provided; break;
                    case Ref::ExactFrameNotAudioProof: ++item.reference_exact; break;
                    case Ref::WithinOneFrameNotAudioProof: ++item.reference_within_one; break;
                    case Ref::ReviewRequired: ++item.reference_review; break;
                    case Ref::Unqualified: ++item.reference_unqualified; break;
                    }
                    if(row.reference_has_extra_index_or_pregap) ++item.structure_review;
                    if(row.reference_album_metadata_conflict || row.reference_track_metadata_conflict)
                        ++item.text_review;
                }
                for(const auto& item:staged)
                    if(!item.tracks) throw std::invalid_argument("Structured source has no tracks");
                std::sort(staged.begin(),staged.end(),[](const auto& a,const auto& b) {
                    return a.source_index<b.source_index;
                });
            } catch(...) { fresh=false; }
            if(!current()) return L"Precision CUE: review evidence unavailable.";
            // No host calls after this final exact model comparison.
            if(!release || !state->release || !djmeta::same_precision_cue_release_review(*release,*state->release) ||
               reference.has_value()!=state->deezer_reference.has_value() ||
               (reference && !djmeta::same_precision_cue_release_review(*reference,*state->deezer_reference)) ||
               !djmeta::same_precision_cue_optional_sources(optional,state->optional_sources) ||
               !djmeta::same_precision_cue_optional_sources(optional,state->reviewed_optional_sources) ||
               state->reviewed_mapping!=mapping || state->reviewed_cues!=cues || state->files.size()!=files.size() ||
               state->structured_source_ordinals!=old_ordinals) fresh=false;
            if(fresh) for(std::size_t i=0;i<files.size();++i) {
                const auto& a=files[i]; const auto& b=state->files[i];
                if(a.studio_source_index!=b.studio_source_index || a.basename!=b.basename ||
                   a.duration_ms!=b.duration_ms || a.physical_absolute_path!=b.physical_absolute_path ||
                   a.snapshot.length!=b.snapshot.length || a.snapshot.last_write!=b.snapshot.last_write ||
                   a.snapshot.volume_id!=b.snapshot.volume_id || a.snapshot.file_id!=b.snapshot.file_id) { fresh=false; break; }
            }
            if(fresh) {
                if(structured_summary) *structured_summary=L"Precision CUE structured review: "+
                    std::to_wstring(evidence.rows.size())+L" track rows, "+
                    std::to_wstring(staged.size())+L" physical sources; "+
                    (evidence.state==djmeta::PrecisionCueStudioHandoffState::RowsRequireReview?
                        L"REVIEW required; ":L"read-only evidence; ")+
                    L"inspect the current Precision CUE tab. No write permission."+
                    (optional.empty()?std::wstring{}:L" Offline references: "+std::to_wstring(optional.size())+L" (review only).");
                if(source_rows) *source_rows=std::move(staged);
            } else if(structured_summary)
                *structured_summary=L"Precision CUE structured review: stale or unavailable; preview again.";
        }
        if(decision.all_postimages_current)
            return L"Precision CUE: all disc postimages verified; read-only.";
        if(decision.copy_ready)
            return L"Precision CUE: selected disc verified; full disc set not verified.";
        return L"Precision CUE: blocked or not confirmed; inspect the Precision CUE tab.";
    } catch(...) {
        if(structured_summary) structured_summary->clear();
        if(source_rows) source_rows->clear();
        return L"Precision CUE: review evidence unavailable.";
    }
}

// Resolve only the still-live report named by this session event. History
// is not a snapshot store and can never recreate an edition or an approval.
HWND studio_precision_cue_history_view(HWND studio,std::size_t sequence) noexcept {
    const HWND pane=studio_precision_cue_view(studio);
    const auto navigation_lease=g_precision_owner;
    auto* state=pane?reinterpret_cast<Workspace*>(GetWindowLongPtrW(pane,GWLP_USERDATA)):nullptr;
    if(!state || navigation_lease.get()!=state || state->retired || sequence==0 || sequence!=state->history_preview_sequence ||
       !state->reviewed_preview_ready) return nullptr;
    const auto* owner=state;
    const auto revision=state->review_revision;
    const auto action=state->action_revision;
    const auto current=[&] {
        return precision_workspace_is_current(pane,owner) &&
            state->review_revision==revision && state->action_revision==action &&
            state->history_preview_sequence==sequence && state->reviewed_preview_ready;
    };
    try {
        recheck_disc_mapping_parent(*state);
        if(!current()) return nullptr;
        if(!precision_release_review_current(*state)) {
            update_reviewed_actions(*state); return nullptr;
        }
        if(precision_review_mapping_blocker(*state))
            throw std::invalid_argument("Reviewed mapping changed");
        if(!precision_reviewed_disc_plans_current(*state)) {
            update_reviewed_actions(*state); return nullptr;
        }
        for(const auto& file:state->files)
            if(!djmeta::precision_cue_external_detail::physical_source_unchanged(
                file.snapshot,file.physical_absolute_path,
                file.physical_absolute_path.parent_path(),file.basename))
                throw std::invalid_argument("Physical source changed");
        for(const auto& reviewed:state->reviewed_exports) {
            if(!reviewed) continue; // An explicitly unqualified read-only report remains inspectable.
            const auto& request=reviewed->request;
            const auto proposal=djmeta::plan_precision_cue_external_export(request.plan,request.mp3_basename);
            const auto target=request.qualified_sibling_directory /
                djmeta::precision_cue_external_detail::utf8_path(proposal.target_cue_basename);
            if(!proposal.eligible || !djmeta::precision_cue_target_is_absent(target) ||
               djmeta::precision_cue_absent_target_token(target)!=request.reviewed_target_snapshot_token)
                throw std::invalid_argument("Reviewed target changed");
        }
        const auto disc=SendDlgItemMessageW(pane,IDC_PRECISION_DISC_PICKER,CB_GETCURSEL,0,0);
        if(!current()) return nullptr;
        if(disc<0 || !navigate_precision_disc_report(*state,static_cast<std::size_t>(disc)))
            throw std::invalid_argument("Report display changed");
        if(!current()) return nullptr;
        update_reviewed_actions(*state);
        return current()?pane:nullptr;
    } catch(...) {
        if(!current()) return nullptr;
        invalidate_cue_copy(*state);
        try { update_reviewed_actions(*state); } catch(...) {}
        return nullptr;
    }
}

void close_studio_precision_cue_generator(HWND studio) {
    if (studio && g_precision_workspace && IsWindow(g_precision_workspace) &&
        GetParent(g_precision_workspace) == studio)
        DestroyWindow(g_precision_workspace);
}

} // namespace djmeta_foobar
