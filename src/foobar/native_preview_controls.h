#pragma once

// SDK-independent native Win32 layout adapter shared by production dialogs
// and resource-backed runtime tests. IDs come from the real dialog resource.
#include "resource.h"
#include "session_preview_history.h"
#include <windows.h>
#include <commctrl.h>
#include <algorithm>
#include <array>
#include <initializer_list>
#include <iterator>
#include <limits>
#include <cstddef>
#include <numeric>
#include <optional>
#include <set>
#include <vector>
#include <string>
#include <string_view>
#include <stdexcept>

namespace djmeta_foobar {

// One production-owned column specification is used by the actual foobar
// History ListView and the resource-backed Windows integration test.
struct NativeHistoryColumn { const wchar_t* label; int width; };
inline constexpr std::array<NativeHistoryColumn,6> kNativeHistoryColumns{{
    {L"Step",54}, {L"Action",153}, {L"Scope",143},
    {L"Tracks",76}, {L"Items",76}, {L"Source #",100}
}};
inline bool native_setup_history_columns(HWND list) {
    if(!IsWindow(list) || !ListView_GetHeader(list) ||
       Header_GetItemCount(ListView_GetHeader(list))!=0) return false;
    for(std::size_t i=0;i<kNativeHistoryColumns.size();++i) {
        LVCOLUMNW column{};
        column.mask=LVCF_TEXT|LVCF_WIDTH|LVCF_SUBITEM;
        column.pszText=const_cast<LPWSTR>(kNativeHistoryColumns[i].label);
        column.cx=kNativeHistoryColumns[i].width;
        column.iSubItem=static_cast<int>(i);
        if(SendMessageW(list,LVM_INSERTCOLUMNW,static_cast<WPARAM>(i),
                        reinterpret_cast<LPARAM>(&column))!=
           static_cast<LRESULT>(i)) return false;
    }
    return true;
}
// Use the same explicit LVIF_TEXT / SETITEM path as native evidence rows.
// SETITEMTEXT can leave subitems blank in the original host. Require exact
// GETITEM readback; an accepted message alone is not visible UI evidence.
inline bool native_set_history_text_cell(
    HWND list,int row,int column,const std::wstring& label) {
    if(!IsWindow(list) || row<0 || row>=ListView_GetItemCount(list) ||
       column<1 || column>=static_cast<int>(kNativeHistoryColumns.size()) ||
       label.empty() || label.size()>128) return false;
    LVITEMW item{};
    item.mask=LVIF_TEXT;
    item.iItem=row;
    item.iSubItem=column;
    item.pszText=const_cast<LPWSTR>(label.c_str());
    if(!SendMessageW(list,LVM_SETITEMW,0,reinterpret_cast<LPARAM>(&item)))
        return false;
    std::array<wchar_t,129> displayed{};
    LVITEMW readback{};
    readback.mask=LVIF_TEXT;
    readback.iItem=row;
    readback.iSubItem=column;
    readback.pszText=displayed.data();
    readback.cchTextMax=static_cast<int>(displayed.size());
    return SendMessageW(list,LVM_GETITEMW,0,reinterpret_cast<LPARAM>(&readback)) &&
        std::wstring_view(displayed.data())==label;
}
// The displayed source is an exact, bounded ordinal only; never a path or
// replayable provider ID. LVIF_TEXT leaves the immutable sequence in LPARAM.
inline bool native_set_history_source_cell(
    HWND list,int row,const PreviewHistoryEvent& event,std::size_t batch_size) {
    return native_set_history_text_cell(
        list,row,5,preview_history_source_label(event,batch_size));
}

 // A History filter must never preserve selection by a recycled row index.
 // Capture the immutable event sequences ACTUALLY rendered before a refresh,
 // even if the bounded session log has since evicted earlier events.
 inline bool native_history_rows_match(
     HWND list,const std::vector<std::size_t>& sequences) noexcept {
     if(!IsWindow(list) || sequences.size()>SessionPreviewHistory::limit ||
        ListView_GetItemCount(list)!=static_cast<int>(sequences.size()))
         return false;
     std::set<std::size_t> seen;
     for(std::size_t row=0;row<sequences.size();++row) {
         if(sequences[row]==0 || !seen.insert(sequences[row]).second)
             return false;
         LVITEMW item{};
         item.mask=LVIF_PARAM;
         item.iItem=static_cast<int>(row);
         if(!SendMessageW(list,LVM_GETITEMW,0,
                          reinterpret_cast<LPARAM>(&item)) ||
            item.lParam<=0 ||
            static_cast<std::size_t>(item.lParam)!=sequences[row])
             return false;
     }
     return true;
 }
 inline std::optional<std::size_t> native_history_selected_sequence(
     HWND list,const std::vector<std::size_t>& sequences) noexcept {
     if(!native_history_rows_match(list,sequences) ||
        ListView_GetSelectedCount(list)!=1)
         return std::nullopt;
     const int row=ListView_GetNextItem(list,-1,LVNI_SELECTED);
     if(row<0 || static_cast<std::size_t>(row)>=sequences.size())
         return std::nullopt;
     return sequences[static_cast<std::size_t>(row)];
 }
// Mouse double-click and keyboard Return must activate the ONE actually
// selected History event. Focus alone or a recycled row is not consent to
// navigate another physical source. All displayed LPARAMs are checked first.
inline int native_history_activation_row(
    HWND list,const std::vector<std::size_t>& sequences,
    UINT notification,int clicked_row,unsigned key=0) noexcept {
    if(!native_history_rows_match(list,sequences) ||
       ListView_GetSelectedCount(list)!=1) return -1;
    const int selected=ListView_GetNextItem(list,-1,LVNI_SELECTED);
    if(selected<0 || static_cast<std::size_t>(selected)>=sequences.size())
        return -1;
    if(notification==NM_DBLCLK)
        return clicked_row==selected ? selected : -1;
    if(notification==LVN_KEYDOWN && key==VK_RETURN)
        return ListView_GetNextItem(list,-1,LVNI_FOCUSED)==selected
            ? selected : -1;
    return -1;
}

 // Restore only to the exact verified sequence on the rebuilt ListView.
 // Failed native state changes clear the attempted selection; never focus an
 // unrelated action or interpret a partially selected row as user intent.
 inline bool native_history_restore_sequence(
     HWND list,const std::vector<std::size_t>& sequences,
     std::size_t sequence) noexcept {
     if(sequence==0 || !native_history_rows_match(list,sequences) ||
        ListView_GetSelectedCount(list)!=0)
         return false;
     const auto found=std::find(sequences.begin(),sequences.end(),sequence);
     if(found==sequences.end()) return false;
     const int row=static_cast<int>(std::distance(sequences.begin(),found));
     LVITEMW item{};
     item.state=LVIS_SELECTED|LVIS_FOCUSED;
     item.stateMask=LVIS_SELECTED|LVIS_FOCUSED;
     if(!SendMessageW(list,LVM_SETITEMSTATE,static_cast<WPARAM>(row),
                      reinterpret_cast<LPARAM>(&item)))
         return false;
     if(!native_history_rows_match(list,sequences) ||
        ListView_GetSelectedCount(list)!=1 ||
        ListView_GetNextItem(list,-1,LVNI_SELECTED)!=row ||
        ListView_GetNextItem(list,-1,LVNI_FOCUSED)!=row) {
         ListView_SetItemState(list,-1,0,LVIS_SELECTED|LVIS_FOCUSED);
         return false;
     }
     ListView_EnsureVisible(list,row,FALSE);
     return true;
 }

// History deep links target an exact physical source in the CURRENT visible
// owner-data track grid. Never infer an identity from a caption, row number,
// provider result or previous filtered order. A missing/duplicate identity
// leaves the existing selection untouched (no implicit review decision).
// Resolve a captured physical source against the ENTIRE owner-data row map.
// A duplicate anywhere in that map makes the current ListView ambiguous, even
// if the requested source happens to occur only once. Preflight is pure and
// never changes the current review selection or invokes a metadata writer.
inline std::optional<int> native_history_unique_source_row(
    const std::vector<std::size_t>& view_order,
    std::size_t source_index,std::size_t displayed_count) {
    if(view_order.empty() ||
       view_order.size()>static_cast<std::size_t>((std::numeric_limits<int>::max)()) ||
       view_order.size()!=displayed_count)
        return std::nullopt;
    std::set<std::size_t> seen;
    std::optional<int> row;
    for(std::size_t i=0;i<view_order.size();++i) {
        if(!seen.insert(view_order[i]).second)
            return std::nullopt;
        if(view_order[i]==source_index)
            row=static_cast<int>(i);
    }
    return row;
}

// All cross-tab physical-source activations must resolve a complete, unique
// owner-data permutation against the CURRENT captured queue. An otherwise
// unique target is unsafe when a different visible row is out of range.
inline std::optional<int> native_verified_physical_source_row(
    HWND list,const std::vector<std::size_t>& view_order,
    std::size_t source_index,std::size_t physical_count) {
    if(!IsWindow(list) || physical_count==0 ||
       source_index>=physical_count) return std::nullopt;
    const int count=ListView_GetItemCount(list);
    if(count<=0 || view_order.size()!=static_cast<std::size_t>(count) ||
       std::any_of(view_order.begin(),view_order.end(),
           [physical_count](std::size_t source) {
               return source>=physical_count;
           })) return std::nullopt;
    return native_history_unique_source_row(
        view_order,source_index,static_cast<std::size_t>(count));
}

// A history jump is a read-only navigation transaction. Reject malformed
// source maps before any HWND mutation; if the ListView refuses the requested
// selection, restore the previous selection/focus when its row map is still
// identical. Never silently accept a partially applied navigation.
inline std::optional<int> native_focus_history_source(
    HWND list,const std::vector<std::size_t>& view_order,
    std::size_t source_index) {
    if(!IsWindow(list)) return std::nullopt;
    const auto captured_order=view_order;
    const int count=ListView_GetItemCount(list);
    if(count<0) return std::nullopt;
    const auto row=native_history_unique_source_row(
        captured_order,source_index,static_cast<std::size_t>(count));
    if(!row) return std::nullopt;

    std::vector<int> previous_selected;
    for(int selected=ListView_GetNextItem(list,-1,LVNI_SELECTED);
        selected!=-1;
        selected=ListView_GetNextItem(list,selected,LVNI_SELECTED)) {
        if(selected<0 || selected>=count) return std::nullopt;
        previous_selected.push_back(selected);
    }
    const int previous_focus=ListView_GetNextItem(list,-1,LVNI_FOCUSED);
    if(previous_focus>=count) return std::nullopt;

    // No selection events are needed when the exact physical source is
    // already the sole selected and focused row.
    if(previous_selected.size()==1 && previous_selected[0]==*row &&
       previous_focus==*row && view_order==captured_order &&
       ListView_GetItemCount(list)==count) {
        ListView_EnsureVisible(list,*row,FALSE);
        return row;
    }

    // The Windows ListView_SetItemState macro is a statement block, not a
    // Boolean expression. Use the underlying LVM_SETITEMSTATE message when
    // a transactional success/failure result is required.
    const auto set_state=[list](int item,UINT state,UINT mask) {
        LVITEMW value{};
        value.state=state;
        value.stateMask=mask;
        return SendMessageW(list,LVM_SETITEMSTATE,
            static_cast<WPARAM>(item),reinterpret_cast<LPARAM>(&value))!=FALSE;
    };
    const auto restore=[&]() {
        if(!IsWindow(list) || ListView_GetItemCount(list)!=count ||
           view_order!=captured_order) return;
        ListView_SetItemState(list,-1,0,LVIS_SELECTED|LVIS_FOCUSED);
        for(const int selected:previous_selected)
            ListView_SetItemState(list,selected,LVIS_SELECTED,LVIS_SELECTED);
        if(previous_focus>=0)
            ListView_SetItemState(list,previous_focus,LVIS_FOCUSED,LVIS_FOCUSED);
    };
    if(!set_state(-1,0,LVIS_SELECTED|LVIS_FOCUSED) ||
       !set_state(*row,LVIS_SELECTED|LVIS_FOCUSED,
                  LVIS_SELECTED|LVIS_FOCUSED) ||
       !IsWindow(list) || ListView_GetItemCount(list)!=count ||
       view_order!=captured_order ||
       ListView_GetSelectedCount(list)!=1 ||
       ListView_GetNextItem(list,-1,LVNI_SELECTED)!=*row ||
       (ListView_GetItemState(list,*row,LVIS_FOCUSED)&LVIS_FOCUSED)==0) {
        restore();
        return std::nullopt;
    }
    ListView_EnsureVisible(list,*row,FALSE);
    return row;
}

// CUE FILE jumps and History/album navigation share one physical identity
// transaction: reject stale, duplicate or out-of-range owner-data mappings
// BEFORE changing the native selection or focus.
inline std::optional<int> native_focus_verified_physical_source(
    HWND list,const std::vector<std::size_t>& view_order,
    std::size_t source_index,std::size_t physical_count) {
    const auto expected=native_verified_physical_source_row(
        list,view_order,source_index,physical_count);
    if(!expected) return std::nullopt;
    const auto focused=native_focus_history_source(list,view_order,source_index);
    return focused && *focused==*expected ? focused : std::nullopt;
}

// Online selections belong to an immutable source, not to the visible tab.
// Returning to the local Review page must NOT disable a conflict cross-check
// just because the online comparison controls are hidden there.
inline constexpr bool native_recheck_preserved_online_selection(
    bool has_verified_snapshot,std::size_t online_source,
    std::size_t review_source,std::size_t selected_count) noexcept {
    return has_verified_snapshot && online_source==review_source &&
           selected_count!=0;
}

// A raw destination observation belongs to one exact source and route. No
// host-independent comparison may promote it to a final FileOps approval.
inline constexpr bool native_joint_raw_observation_matches(
    std::size_t saved_source,std::size_t current_source,
    std::string_view saved_candidate,std::string_view current_candidate,
    std::string_view saved_key,std::string_view current_key,
    std::string_view saved_guard,std::string_view current_guard) noexcept {
    return saved_source==current_source &&
           !saved_candidate.empty() && saved_candidate==current_candidate &&
           !saved_key.empty() && saved_key==current_key &&
           !saved_guard.empty() && saved_guard==current_guard;
}

// A keyboard WM_CONTEXTMENU carries (-1,-1), not a pointer location.
// Place the column picker at its header so Shift+F10 remains usable when
// the mouse is on another monitor. Mouse right-click keeps its exact point.
inline POINT native_column_menu_point(HWND header, LPARAM pointer) {
    if(pointer!=static_cast<LPARAM>(-1))
        return {static_cast<SHORT>(LOWORD(pointer)),
                static_cast<SHORT>(HIWORD(pointer))};
    RECT bounds{};
    if(header && GetWindowRect(header,&bounds) &&
       bounds.right>bounds.left && bounds.bottom>bounds.top)
        return {bounds.left+(std::min)(12L,bounds.right-bounds.left-1),
                bounds.top+(std::min)(12L,bounds.bottom-bounds.top-1)};
    POINT fallback{};
    GetCursorPos(&fallback);
    return fallback;
}

// Only normal, unminimized windows yield genuine screen coordinates.
// An iconic WINDOWPLACEMENT normal rectangle is always workspace-based;
// retaining the last observed normal screen rectangle avoids switching
// coordinate systems when the user closes a minimized normal window.
inline bool native_capture_normal_screen_bounds(HWND dialog,RECT& screen) {
    if(!IsWindow(dialog) || IsIconic(dialog) || IsZoomed(dialog)) return false;
    RECT observed{};
    if(!GetWindowRect(dialog,&observed) ||
       observed.right<=observed.left || observed.bottom<=observed.top)
        return false;
    screen=observed;
    return true;
}

// GetWindowPlacement flags cannot be relied on to describe a minimized
// window's previous zoom state. WM_SIZE remembers the last non-iconic state.
inline constexpr bool native_workspace_saved_maximized(
    bool zoomed_now,bool iconic_now,bool last_nonminimized_maximized) noexcept {
    return zoomed_now || (iconic_now && last_nonminimized_maximized);
}

// The resource-backed Win32 production dialog and the Windows smoke test
// use the SAME restore adapter. A maximized dialog's normal rectangle came
// from GetWindowPlacement (workspace coordinates). Only SetWindowPlacement
// may consume those values; SetWindowPos expects screen coordinates.
inline bool native_restore_saved_workspace_bounds(
    HWND dialog,const RECT& restore_rect,bool maximized) {
    if(!IsWindow(dialog) || restore_rect.right<=restore_rect.left ||
       restore_rect.bottom<=restore_rect.top)
        return false;
    if(maximized) {
        WINDOWPLACEMENT placement{};
        placement.length=sizeof(placement);
        if(!GetWindowPlacement(dialog,&placement)) return false;
        placement.flags=0;
        placement.rcNormalPosition=restore_rect;
        placement.showCmd=SW_SHOWMAXIMIZED;
        return SetWindowPlacement(dialog,&placement)!=FALSE;
    }
    return SetWindowPos(dialog,nullptr,restore_rect.left,restore_rect.top,
                        restore_rect.right-restore_rect.left,
                        restore_rect.bottom-restore_rect.top,
                        SWP_NOZORDER|SWP_NOACTIVATE)!=FALSE;
}

/*
 * This small Win32 event/identity adapter is called by the production
 * dialog procedure as well as the resource-backed Windows smoke test.
 * All identities refer to underlying sources, never to sorted UI rows.
 * No host SDK or filesystem write API is needed here.
 */
// Preserve official API relevance order until a user explicitly sorts.
template<class CellText>
std::vector<std::size_t> native_candidate_view_order(
    std::size_t count, int sort_column, bool descending, CellText cell_text) {
    std::vector<std::size_t> order(count);
    std::iota(order.begin(),order.end(),std::size_t{0});
    if(sort_column>=0 && sort_column<5)
        std::stable_sort(order.begin(),order.end(),[&](auto left,auto right) {
            const auto a=cell_text(left,sort_column);
            const auto b=cell_text(right,sort_column);
            return descending?a>b:a<b;
        });
    return order;
}

// Explicit user gestures may discard a source-bound online field preview,
// but only after a default-No confirmation. A normal ListView click is
// separately vetoed and can never silently drop Include/date decisions.
inline constexpr bool native_online_preview_requires_explicit_discard(
    std::size_t current_source,std::size_t target_source,
    std::size_t included_fields,bool changing_provider=false) noexcept {
    return included_fields!=0 &&
        (changing_provider || current_source!=target_source);
}

// Prevent silent loss of exact-source online Include decisions. A normal
// ListView can veto before commit; LVS_OWNERDATA requires a post-change
// restoration using the same policy (including range notifications).
inline bool native_online_source_selection_veto(
    const NMLISTVIEW& change,const std::vector<std::size_t>& source_order,
    std::size_t current_source,bool has_included_fields,
    bool rebuilding) noexcept {
    if(!has_included_fields || rebuilding ||
       !(change.uChanged & LVIF_STATE) ||
       ((change.uOldState ^ change.uNewState)&LVIS_SELECTED)==0)
        return false;
    if(change.iItem<0 ||
       static_cast<std::size_t>(change.iItem)>=source_order.size())
        return true;
    const auto source=source_order[static_cast<std::size_t>(change.iItem)];
    if(source==current_source)
        return (change.uOldState & LVIS_SELECTED)!=0 &&
               (change.uNewState & LVIS_SELECTED)==0;
    return (change.uNewState & LVIS_SELECTED)!=0;
}

enum class NativeOnlineMarkRestore { Unchanged, Restored, Invalid };

// Restore only prohibited selected-bit transitions in the notified span.
// The caller suppresses recursive selection notifications for this operation.
// Neither focus nor a row ordinal is allowed to replace a provider source.
inline NativeOnlineMarkRestore native_restore_online_master_marks(
    HWND list,const std::vector<std::size_t>& source_order,
    std::size_t current_source,int first,int last,UINT old_state,UINT new_state) {
    if(((old_state^new_state)&LVIS_SELECTED)==0)
        return NativeOnlineMarkRestore::Unchanged;
    if(!list || first<0 || last<first ||
       static_cast<std::size_t>(last)>=source_order.size() ||
       static_cast<std::size_t>(ListView_GetItemCount(list))!=source_order.size())
        return NativeOnlineMarkRestore::Invalid;
    auto result=NativeOnlineMarkRestore::Unchanged;
    const UINT old_mark=old_state&LVIS_SELECTED;
    for(int row=first;row<=last;++row) {
        NMLISTVIEW change{};
        change.iItem=row; change.uChanged=LVIF_STATE;
        change.uOldState=old_state; change.uNewState=new_state;
        if(!native_online_source_selection_veto(
               change,source_order,current_source,true,false)) continue;
        if((ListView_GetItemState(list,row,LVIS_SELECTED)&LVIS_SELECTED)!=old_mark) {
            ListView_SetItemState(list,row,old_mark,LVIS_SELECTED);
            if((ListView_GetItemState(list,row,LVIS_SELECTED)&LVIS_SELECTED)!=old_mark)
                return NativeOnlineMarkRestore::Invalid;
        }
        result=NativeOnlineMarkRestore::Restored;
    }
    return result;
}

// Only an internally produced Physical #N summary from an explicitly loaded
// official exact-edition album may navigate to the captured source ordinal.
// Provider tags, pasted labels, sorted UI indices and partial strings cannot.
inline std::optional<std::size_t> native_verified_album_source_target(
    std::string_view group,std::string_view reason,
    bool edition_loaded,bool current_source_snapshot,
    std::size_t total_sources) noexcept {
    if(!edition_loaded || !current_source_snapshot ||
       total_sources<2 || total_sources>128 ||
       (reason!="discogs_live_release_group" &&
        reason!="musicbrainz_live_release_group" &&
        reason!="local_physical_group") ||
       !group.starts_with("Physical #"))
        return std::nullopt;
    const auto digits=group.substr(sizeof("Physical #")-1);
    if(digits.empty() || digits.size()>3 || digits.front()=='0')
        return std::nullopt;
    std::size_t number=0;
    for(const char digit:digits) {
        if(digit<'0' || digit>'9') return std::nullopt;
        number=number*10+static_cast<std::size_t>(digit-'0');
    }
    if(number==0 || number>total_sources) return std::nullopt;
    return number-1;
}

// A track activation only dispatches an online request from Find & compare.
// Review/File locations use the same gesture as navigation to Find, not as
// implicit network consent. Beatport + Crates has no licensed catalog-search
// transport, so a track gesture never fetches a public URL from clipboard.
inline bool native_track_activation_starts_online_search(
    int source_tab_index, bool beatport_browser_mode) noexcept {
    return source_tab_index == 0 && !beatport_browser_mode;
}

// In the Beatport + Crates mode, Find-tab activation is explicit consent to
// open the existing Crates browser hand-off, not permission to call a gated
// Beatport catalog API or silently read a clipboard URL. From Review/File
// pages even this browser action must remain navigation-only.
inline bool native_track_activation_starts_crates_handoff(
    int source_tab_index, bool beatport_browser_mode) noexcept {
    return source_tab_index == 0 && beatport_browser_mode;
}

// Once a source/rules/physical guard marks the workspace STALE, no delayed
// network completion, tab refresh or candidate-selection callback may make
// source-dependent actions appear executable again. Refresh is separate.
inline constexpr bool native_workspace_action_ready(
    bool stale_snapshot, bool eligible) noexcept {
    return !stale_snapshot && eligible;
}

inline constexpr const wchar_t* kNativeStaleWorkspaceHint =
    L"Source metadata, file identity or rules changed. Results are stale. "
    L"Refresh snapshot to discard old decisions; no files were changed.";

inline constexpr const wchar_t* native_workspace_display_hint(
    bool stale_snapshot, const wchar_t* normal_text) noexcept {
    return stale_snapshot ? kNativeStaleWorkspaceHint : normal_text;
}

// A master ID, unverified candidate, stale context or pending request
// can never enable release-track inspection.
inline bool native_release_loadable(
    bool live, bool loaded, bool source_matches, bool request_pending,
    std::string_view selected_id, const std::vector<std::string>& exact_ids,
    int selected_count) {
    // The Load button must not pick an arbitrary first row or an edition
    // duplicated across provider pages. A click is not an identity decision.
    return live && !loaded && source_matches && !request_pending &&
        selected_count==1 && !selected_id.empty() &&
        std::count_if(exact_ids.begin(),exact_ids.end(),
            [selected_id](const std::string& id) {
                return std::string_view(id)==selected_id;
            })==1;
}

enum class NativeRoutePreviewScope { Selected, Visible, All };
// Query edits invalidate a selected online raw destination. The native File
// locations queue is owner-data: refresh it once at the valid->invalid edge,
// before a subsequent edit can expose the old collision snapshot. Both the
// production WM_COMMAND handler and the resource-backed HWND test use this
// transition; neither callback can authorize a writer.
template<class Invalidate,class Refresh>
bool native_dispatch_online_query_edit(UINT message, WPARAM wp,
    bool route_was_valid,
    Invalidate&& invalidate, Refresh&& refresh) {
    if(message!=WM_COMMAND || LOWORD(wp)!=IDC_METADATA_MB_QUERY ||
       HIWORD(wp)!=EN_CHANGE) return false;
    invalidate();
    if(route_was_valid) refresh();
    return true;
}
inline void native_set_location_ownerdata_count(HWND list,std::size_t count) {
    if(!list || count>static_cast<std::size_t>((std::numeric_limits<int>::max)()))
        throw std::invalid_argument("File locations row count invalid.");
    ListView_SetItemCountEx(list,static_cast<int>(count),
        LVSICF_NOINVALIDATEALL | LVSICF_NOSCROLL);
}
inline constexpr bool native_route_preview_snapshot_ready(
    bool stale, bool refreshing, int tab_index) noexcept {
    return !stale && !refreshing && tab_index==2;
}
// One command decoder for the production HWND and the native fixture.
inline std::optional<NativeRoutePreviewScope> native_route_preview_command_scope(
    UINT message, WPARAM wp) noexcept {
    if(message!=WM_COMMAND || HIWORD(wp)!=BN_CLICKED) return std::nullopt;
    switch(LOWORD(wp)) {
    case IDC_BATCH_APPLY_SELECTED: return NativeRoutePreviewScope::Selected;
    case IDC_BATCH_APPLY_VISIBLE: return NativeRoutePreviewScope::Visible;
    case IDC_BATCH_APPLY_ALL: return NativeRoutePreviewScope::All;
    default: return std::nullopt;
    }
}

// Source IDs, not sorted/filtered ListView row indices, are routing authority.
inline std::vector<std::size_t> native_route_preview_source_ids(
    NativeRoutePreviewScope scope,std::size_t count,
    const std::vector<std::size_t>& visible,
    const std::vector<std::size_t>& selected_rows) {
    if(count==0 || count>100000)
        throw std::invalid_argument("ROUTE_SCOPE_BATCH_INVALID");
    if(scope==NativeRoutePreviewScope::All) {
        std::vector<std::size_t> ids(count);
        std::iota(ids.begin(),ids.end(),std::size_t{0});
        return ids;
    }
    std::vector<bool> seen(count,false);
    for(auto id:visible) {
        if(id>=count || seen[id])
            throw std::invalid_argument("ROUTE_SCOPE_VISIBLE_IDENTITY_INVALID");
        seen[id]=true;
    }
    std::vector<std::size_t> ids;
    if(scope==NativeRoutePreviewScope::Visible) ids=visible;
    else if(scope==NativeRoutePreviewScope::Selected) {
        std::vector<bool> used(visible.size(),false);
        for(auto row:selected_rows) {
            if(row>=visible.size() || used[row])
                throw std::invalid_argument("ROUTE_SCOPE_SELECTED_ROW_INVALID");
            used[row]=true;
            ids.push_back(visible[row]);
        }
    } else throw std::invalid_argument("ROUTE_SCOPE_UNKNOWN");
    if(ids.empty()) throw std::invalid_argument("ROUTE_SCOPE_EMPTY");
    return ids;
}
enum class PreviewCommand {
    None, Accept, Reject, Reset, ManualValue, TrackFilterChanged, FocusFilterChanged, VisibleWhitespaceChanged
};

inline PreviewCommand native_preview_command(UINT message, WPARAM wp) {
    if (message != WM_COMMAND) return PreviewCommand::None;
    if (HIWORD(wp) == BN_CLICKED) {
        switch (LOWORD(wp)) {
        case IDC_METADATA_ACCEPT: return PreviewCommand::Accept;
        case IDC_METADATA_REJECT: return PreviewCommand::Reject;
        case IDC_METADATA_RESET: return PreviewCommand::Reset;
        case IDC_METADATA_USE_VALUE: return PreviewCommand::ManualValue;
        case IDC_METADATA_VISIBLE_WHITESPACE: return PreviewCommand::VisibleWhitespaceChanged;
        default: break;
        }
    }
    if (HIWORD(wp) == CBN_SELCHANGE) {
        switch (LOWORD(wp)) {
        case IDC_METADATA_TRACK_FILTER: return PreviewCommand::TrackFilterChanged;
        case IDC_METADATA_FILTER: return PreviewCommand::FocusFilterChanged;
        default: break;
        }
    }
    return PreviewCommand::None;
}

// Read-only discovery/CUE inspection depends on one selected physical source.
// A full 54k-source scan before each online search blocks the host UI.
// Full batch validation still precedes every batch decision/Apply action;
// selected-source physical writers separately freeze and verify exact evidence.
enum class NativeWorkspaceCheckScope { None, SelectedSource, FullBatch };

inline constexpr NativeWorkspaceCheckScope native_workspace_command_check_scope(
    PreviewCommand command, UINT message, WPARAM wp) noexcept {
    if (message != WM_COMMAND || HIWORD(wp) != BN_CLICKED)
        return NativeWorkspaceCheckScope::None;
    switch(command) {
    case PreviewCommand::Accept:
    case PreviewCommand::Reject:
    case PreviewCommand::Reset:
    case PreviewCommand::ManualValue:
        return NativeWorkspaceCheckScope::FullBatch;
    default:
        break;
    }
    switch(LOWORD(wp)) {
    case IDC_BATCH_APPLY_SELECTED:
    case IDC_BATCH_APPLY_VISIBLE:
    case IDC_BATCH_APPLY_ALL:
    case IDC_BATCH_AUDIT:
    case IDC_BATCH_COPY_AUDIT:
    case IDC_BATCH_COPY_ISSUES:
    case IDC_BATCH_NEXT_ISSUE:
    case IDC_BATCH_UNDO:
        return NativeWorkspaceCheckScope::FullBatch;
    case IDC_METADATA_MB_SEARCH:
    case IDC_METADATA_MB_LOAD_RELEASE:
    case IDC_METADATA_DISCOGS_NEXT_PAGE:
    case IDC_METADATA_INSPECT_CUE:
    case IDC_METADATA_IMPORT_CANDIDATE:
    case IDC_ONLINE_WRITE_SELECTED:
        return NativeWorkspaceCheckScope::SelectedSource;
    default:
        return NativeWorkspaceCheckScope::None;
    }
}

// OpenClipboard is exclusive and can transiently fail while another
// application is reading the desktop clipboard. Never retry a mutation,
// never pump messages, and never retry an unknown failure. Only acquisition
// has a small bounded contention budget.
enum class NativeClipboardOpenResult { Opened, Busy, Failed };
template<typename TryOpen,typename Wait>
bool native_clipboard_open_with_contention_retry(TryOpen&& try_open,Wait&& wait) {
    constexpr unsigned max_attempts=4;
    for(unsigned attempt=0;attempt<max_attempts;++attempt) {
        const auto result=try_open();
        if(result==NativeClipboardOpenResult::Opened) return true;
        if(result!=NativeClipboardOpenResult::Busy || attempt+1==max_attempts)
            return false;
        wait(10u);
    }
    return false;
}
inline bool native_open_clipboard_bounded(HWND owner) {
    return native_clipboard_open_with_contention_retry([&] {
        if(!IsWindow(owner)) return NativeClipboardOpenResult::Failed;
        SetLastError(ERROR_SUCCESS);
        if(OpenClipboard(owner)) return NativeClipboardOpenResult::Opened;
        return GetLastError()==ERROR_ACCESS_DENIED
            ? NativeClipboardOpenResult::Busy : NativeClipboardOpenResult::Failed;
    },[](DWORD milliseconds) { Sleep(milliseconds); });
}

// Bounded read-only text exports; content depends on the explicit caller.
inline bool native_audit_clipboard_text_is_safe(std::wstring_view text) noexcept {
    return !text.empty() && text.size()<=16u*1024u*1024u &&
           text.find(L'\0')==std::wstring_view::npos;
}
inline void native_copy_audit_text_to_clipboard(HWND owner,
    std::wstring_view text,std::optional<std::wstring_view> expected=std::nullopt) {
    if(!native_audit_clipboard_text_is_safe(text) ||
       (expected && !native_audit_clipboard_text_is_safe(*expected)))
        throw std::invalid_argument("Audit clipboard payload invalid or too large");
    if(!native_open_clipboard_bounded(owner))
        throw std::runtime_error("Cannot open clipboard for batch audit; retry the copy.");
    struct Close { ~Close(){CloseClipboard();} } closer;
    if(expected) {
        // Compare and replace under one Windows clipboard lock, so another
        // application cannot substitute new text between intake and output.
        const auto current=GetClipboardData(CF_UNICODETEXT);
        const auto bytes=current?GlobalSize(current):0;
        if(!current || expected->size()>32767 || bytes>65536 || bytes%sizeof(wchar_t)!=0 ||
           bytes/sizeof(wchar_t)<=expected->size())
            throw std::runtime_error("Clipboard input changed; copy the draft again.");
        const auto* current_text=static_cast<const wchar_t*>(GlobalLock(current));
        if(!current_text) throw std::runtime_error("Cannot verify current clipboard input.");
        struct Unlock { HANDLE value; ~Unlock(){GlobalUnlock(value);} } unlock{current};
        if(!std::equal(expected->begin(),expected->end(),current_text) ||
           current_text[expected->size()]!=L'\0')
            throw std::runtime_error("Clipboard input changed; copy the draft again.");
    }
    HGLOBAL handle=GlobalAlloc(GMEM_MOVEABLE,(text.size()+1)*sizeof(wchar_t));
    if(!handle) throw std::bad_alloc();
    auto* memory=static_cast<wchar_t*>(GlobalLock(handle));
    if(!memory) {
        GlobalFree(handle);
        throw std::runtime_error("Cannot allocate audit clipboard payload");
    }
    std::copy(text.begin(),text.end(),memory);
    memory[text.size()]=L'\0';
    GlobalUnlock(handle);
    if(!EmptyClipboard() || !SetClipboardData(CF_UNICODETEXT,handle)) {
        GlobalFree(handle);
        throw std::runtime_error("Cannot copy batch audit");
    }
    // Windows owns the handle after successful SetClipboardData.
}

// Display-only escaping of invisible metadata characters. Never pass the
// decorated output to the normalization engine or foobar tag/file adapters.
// No escaping is performed when the mode is disabled.
inline std::wstring preview_whitespace_text(std::wstring_view original, bool show) {
    if (!show) return std::wstring(original);
    std::wstring display;
    display.reserve(original.size());
    for (wchar_t ch : original) {
        switch (ch) {
        case L' ': display.push_back(L'\u00b7'); break;      // middle dot
        case L'\t': display.push_back(L'\u2192'); break;    // tab arrow
        case L'\r': display.push_back(L'\u21b5'); break;    // carriage return
        case L'\n': display.push_back(L'\u00b6'); break;    // paragraph mark
        case L'\u00a0': display.append(L"[NBSP]"); break;
        case L'\u202f': display.append(L"[NNBSP]"); break;
        case L'\u200b': display.append(L"[ZWSP]"); break;
        case L'\ufeff': display.append(L"[BOM]"); break;
        // Directional controls can visually reorder source, target and
        // provenance text. Expose them only in the optional display view;
        // never transform the actual value used for review or comparison.
        case L'\u200e': display.append(L"[LRM]"); break;
        case L'\u200f': display.append(L"[RLM]"); break;
        case L'\u202a': display.append(L"[LRE]"); break;
        case L'\u202b': display.append(L"[RLE]"); break;
        case L'\u202c': display.append(L"[PDF]"); break;
        case L'\u202d': display.append(L"[LRO]"); break;
        case L'\u202e': display.append(L"[RLO]"); break;
        case L'\u2066': display.append(L"[LRI]"); break;
        case L'\u2067': display.append(L"[RLI]"); break;
        case L'\u2068': display.append(L"[FSI]"); break;
        case L'\u2069': display.append(L"[PDI]"); break;
        case L'\u2060': display.append(L"[WJ]"); break;
        case L'\u2028': display.append(L"[LS]"); break;
        case L'\u2029': display.append(L"[PS]"); break;
        case L'\0': display.append(L"[NUL]"); break;
        case L'\x1b': display.append(L"[ESC]"); break;
        case L'\x7f': display.append(L"[DEL]"); break;
        default: display.push_back(ch); break;
        }
    }
    return display;
}

// Owner-data ListViews do not implement type-to-find without
// LVN_ODFINDITEM. Search cached Unicode display names through the *current*
// filtered/sorted view while preserving the source identity separately.
// This code never searches raw filesystem URLs or edits a metadata value.
inline int find_native_track_prefix(
    const std::vector<std::size_t>& view_order,
    const std::vector<std::wstring>& track_names,
    std::wstring_view prefix, int first_row, bool wrap) {
    if (prefix.empty() || prefix.size() > 16384 ||
        view_order.empty() || view_order.size() > 2147483647u)
        return -1;
    const int size = static_cast<int>(view_order.size());
    int start = first_row < 0 ? 0 : first_row;
    if (start >= size) {
        if (!wrap) return -1;
        start = 0;
    }
    const auto matches = [&](int view_index) {
        const auto source = view_order[static_cast<std::size_t>(view_index)];
        if (source >= track_names.size()) return false;
        const auto& name = track_names[source];
        if (name.size() < prefix.size()) return false;
        return CompareStringOrdinal(name.data(), static_cast<int>(prefix.size()),
                                    prefix.data(), static_cast<int>(prefix.size()),
                                    TRUE) == CSTR_EQUAL;
    };
    for (int row = start; row < size; ++row)
        if (matches(row)) return row;
    if (wrap)
        for (int row = 0; row < start; ++row)
            if (matches(row)) return row;
    return -1;
}

// Resolve the actual ListView LVN_ITEMCHANGED notification. Synthetic
// view-row events and refresh-generated changes must not retarget reviews.
inline std::optional<std::size_t> native_selected_track_change(
    const NMLISTVIEW& change, const std::vector<std::size_t>& view_order,
    bool refreshing) {
    if (refreshing || change.iItem < 0 ||
        (change.uChanged & LVIF_STATE) == 0 ||
        (change.uNewState & LVIS_SELECTED) == 0 ||
        (change.uOldState & LVIS_SELECTED) != 0)
        return std::nullopt;
    const auto row = static_cast<std::size_t>(change.iItem);
    if (row >= view_order.size()) return std::nullopt;
    return view_order[row];
}

// A committed owner-data selection can outlive an earlier ITEMCHANGING
// veto (for example after a host-driven rebind). Discard the old source's
// provider evidence first, then rebuild its projected File/CUE queues once.
// An ordinary source switch without an online overlay needs no batch scan.
template<class Discard,class Refresh>
inline bool native_refresh_online_candidate_selection(
    std::size_t current_source,std::size_t next_source,bool had_projection,
    Discard&& discard,Refresh&& refresh) {
    if(current_source==next_source) return false;
    discard(next_source);
    if(had_projection) refresh();
    return true;
}

// Deselecting a master row changes the batch scope count without choosing
// a new current source. Refresh only the caption, never retarget the detail
// grid or perform a network/source revalidation on this notification.
inline bool native_master_track_deselected(
    const NMLISTVIEW& change, bool rebuilding) noexcept {
    return !rebuilding && change.iItem>=0 &&
           (change.uChanged & LVIF_STATE)!=0 &&
           (change.uOldState & LVIS_SELECTED)!=0 &&
           (change.uNewState & LVIS_SELECTED)==0;
}

inline std::vector<std::size_t> selected_native_view_ids(
    HWND list, const std::vector<std::size_t>& view_order) {
    std::vector<std::size_t> ids;
    if (!list) return ids;
    int row = -1;
    while ((row = ListView_GetNextItem(list, row, LVNI_SELECTED)) >= 0) {
        if (static_cast<std::size_t>(row) < view_order.size())
            ids.push_back(view_order[static_cast<std::size_t>(row)]);
    }
    return ids;
}

// Display-only group headers use a sentinel outside the captured proposal
// range. Resolve a native multi-selection to actionable proposal rows only.
inline std::vector<std::size_t> selected_native_proposal_ids(
    HWND list, const std::vector<std::size_t>& view_order,
    std::size_t proposal_count) {
    auto ids=selected_native_view_ids(list,view_order);
    ids.erase(std::remove_if(ids.begin(),ids.end(),
        [proposal_count](std::size_t id) { return id>=proposal_count; }),
        ids.end());
    return ids;
}

// Display only: use the same ordinal as the native review scope combo and
// apply_review_action. Never infer the action target from the detail source.
inline constexpr const wchar_t* native_review_action_scope_hint(int scope) noexcept {
    switch(scope) {
    case 0: return L"Action: selected proposals.";
    case 1: return L"Action: marked tracks (all their proposals).";
    case 2: return L"Action: ALL captured tracks, including hidden.";
    case 3: return L"Action: visible tracks (all their proposals).";
    case 4: return L"Action: selected field on visible physical tracks.";
    case 5: return L"Action: selected field on all physical tracks, including hidden.";
    default: return L"Choose a review action scope.";
    }
}

// The detail grid always shows ONE current source even when the master grid
// marks many sources for a later scoped review action. Keep that distinction
// visible without scanning a 54k-row selection on each LVN_ITEMCHANGED.
inline std::wstring native_review_scope_hint(
    std::size_t selected_tracks, std::size_t music_changes,
    std::size_t extended_changes, std::size_t review_required,
    bool no_visible_proposals) {
    if(selected_tracks==0)
        return L"No tracks marked. Select a track to review; no tags were written.";
    std::wstring hint;
    if(selected_tracks==1) {
        hint=L"Current track: ";
    } else {
        hint=std::to_wstring(selected_tracks)+
            L" tracks marked. Right side shows current track: ";
    }
    hint+=std::to_wstring(music_changes)+L" music, "+
          std::to_wstring(extended_changes)+L" other; "+
          std::to_wstring(review_required)+L" need review. ";
    hint+=selected_tracks>1
        ? L"Action scope below controls the target. Preview only."
        : L"Preview only; no tags were written.";
    if(no_visible_proposals)
        hint+=L" No proposals for this track in this view.";
    return hint;
}

// Preserve multiselection and focus after sorting/filtering a virtual grid.
// The caller must supply the new item count before restoring selections.
inline void restore_native_view_selection(
    HWND list, const std::vector<std::size_t>& view_order,
    const std::vector<std::size_t>& selected_ids, std::size_t focused_id) {
    if (!list) return;
    const std::set<std::size_t> selected(selected_ids.begin(), selected_ids.end());
    ListView_SetItemState(list, -1, 0, LVIS_SELECTED | LVIS_FOCUSED);
    for (std::size_t row = 0; row < view_order.size(); ++row) {
        const bool chosen = selected.count(view_order[row]) != 0;
        if (!chosen && view_order[row] != focused_id) continue;
        const UINT state = (chosen ? LVIS_SELECTED : 0u) |
                           (view_order[row] == focused_id ? LVIS_FOCUSED : 0u);
        ListView_SetItemState(list, static_cast<int>(row), state,
                              LVIS_SELECTED | LVIS_FOCUSED);
    }
}

// Passive activation and read-only online commands verify the visible source;
// invalid selected indices fall back to full verification. Batch decisions
// and batch Apply check every source and physical guard. No approval is
// inferred from a selected-source lookup.
// Indexes are stable source identities, independent of sorted ListView rows.
inline constexpr bool native_workspace_should_validate_entry(
    std::size_t source_index, std::size_t selected_source_index,
    std::size_t source_count, bool full_source_check) noexcept {
    return full_source_check || selected_source_index >= source_count ||
           source_index == selected_source_index;
}

// WM_SIZE on minimization reports a zero client area. The real dialog
// must retain its last usable child geometry, tooltips and preview columns
// until a restored/maximized size with nonzero dimensions arrives.
// This is a presentation-only guard, shared with native HWND regression.
inline constexpr bool native_workspace_should_relayout_on_size(
    WPARAM size_kind, unsigned client_width, unsigned client_height) noexcept {
    return size_kind != SIZE_MINIMIZED &&
           client_width > 0 && client_height > 0;
}

// ListView infotips belong to the ListView, not to the workspace help
// tooltip HWND. Dismiss both kinds when a page is hidden or the workspace
// loses activation, otherwise a row-specific popup can outlive its row.
inline void native_workspace_pop_tooltips(
    HWND help, std::initializer_list<HWND> lists) {
    if(help && IsWindow(help)) SendMessageW(help,TTM_POP,0,0);
    for(HWND list:lists) {
        if(!list || !IsWindow(list)) continue;
        const HWND tip=ListView_GetToolTips(list);
        if(tip && tip!=help && IsWindow(tip)) SendMessageW(tip,TTM_POP,0,0);
    }
}

// Native tooltips are popup HWNDs. Hiding a modeless workspace while a
// bounded network worker completes must dismiss the popup first: the parent
// HWND survives and ordinary TTF_SUBCLASS mouse-leave may never arrive.
// Also dismiss on activation loss, cancellation and explicit UI commands.
// This policy does not create timers, hook foobar globally or block playback.
inline constexpr bool native_workspace_dismisses_tooltip(
    UINT message, WPARAM wp) noexcept {
    switch(message) {
    case WM_CLOSE:
    case WM_CANCELMODE:
    case WM_MOVE:
    case WM_SIZE:
    case WM_ENTERSIZEMOVE:
    case WM_CAPTURECHANGED:
    case WM_KILLFOCUS:
    case WM_MOUSELEAVE:
        return true;
    case WM_SHOWWINDOW:
    case WM_NCACTIVATE:
    case WM_ENABLE:
        return wp == FALSE;
    case WM_ACTIVATE:
        return LOWORD(wp) == WA_INACTIVE;
    case WM_COMMAND:
        return HIWORD(wp) == BN_CLICKED || HIWORD(wp) == CBN_SELCHANGE;
    default:
        return false;
    }
}

// The empty candidate view must explain the SELECTED discovery path. A
// Beatport clipboard instruction under MusicBrainz/Discogs looked like a
// mandatory extra step and concealed lawful pasted Deezer/Spotify evidence.
inline constexpr const wchar_t* native_empty_online_candidate_hint(
    bool discogs_selected, bool beatport_offline_selected) noexcept {
    if (beatport_offline_selected)
        return L"Beatport: click Find in Crates, then paste a public Beatport "
               L"track URL or structured @beatport-track-facts and choose "
               L"Import clipboard. Comparison only; no tags or files change.";
    if (discogs_selected)
        return L"Discogs: click Search for the selected track, then inspect an "
               L"exact release. Structured clipboard evidence can also be "
               L"imported, but pasted provider claims are unverified. Read-only.";
    return L"MusicBrainz: click Search for the selected title/album, then "
           L"inspect an exact release. Deezer or Spotify facts can be compared "
           L"via Import clipboard with @provider=deezer or @provider=spotify; "
           L"pasted content is unverified and read-only.";
}

// One search action serves three very different authorized transports.
// A static Beatport-only tooltip on the MusicBrainz/Discogs Search button
// wrongly describes how that button acts after changing providers. Keep
// provider help pure and backed by immutable storage for tooltip HWNDs.
inline constexpr const wchar_t* native_search_action_tooltip(
    bool discogs_selected, bool beatport_offline_selected) noexcept {
    if (beatport_offline_selected)
        return L"Beatport offline: search is an explicit public track URL "
               L"lookup. Paste one canonical URL or leave the box empty "
               L"to use a URL you just copied from Crates. No catalog login.";
    if (discogs_selected)
        return L"Search Discogs with the current title/artist/version or "
               L"exact release/master URL. Use Broaden/Next page explicitly. "
               L"Your personal token is never stored.";
    return L"Search MusicBrainz with title/album plus available source "
           L"identity and guarded fallback strategies. This is evidence, "
           L"not an approved metadata change.";
}

// Query EDIT is an explicit keyboard action surface in the same native
// modeless workspace: Enter searches only when idle; Escape cancels an active
// lookup (or closes the idle window). IME composition and modifier chords
// remain ordinary text editing. Never launch a provider request from focus.
enum class NativeQueryKeyAction : unsigned { None=0, Search=1, Cancel=2, Close=3 };
inline constexpr UINT kNativeQueryKeyMessage = WM_APP + 0x353;
struct NativeQueryKeyboardState { bool ime_composing=false; };
inline constexpr NativeQueryKeyAction native_query_key_action(
    UINT key, bool ctrl, bool shift, bool alt, bool find_tab,
    bool pending, bool cancelling, bool action_enabled) noexcept {
    if(!find_tab || ctrl || shift || alt) return NativeQueryKeyAction::None;
    if(key==VK_RETURN)
        return !pending && !cancelling && action_enabled
            ? NativeQueryKeyAction::Search : NativeQueryKeyAction::None;
    if(key==VK_ESCAPE) {
        if(pending)
            return !cancelling && action_enabled
                ? NativeQueryKeyAction::Cancel : NativeQueryKeyAction::None;
        return NativeQueryKeyAction::Close;
    }
    return NativeQueryKeyAction::None;
}
// Installed on the REAL search EDIT in production and the resource-backed
// Win32 test. Parent verifies current tab/request state before dispatch.
// Subclass lifetime is tied to its HWND; no timer or retained SDK pointer.
inline LRESULT CALLBACK native_query_edit_keyboard_proc(
    HWND edit, UINT message, WPARAM wp, LPARAM lp,
    UINT_PTR subclass_id, DWORD_PTR data) {
    auto* state=reinterpret_cast<NativeQueryKeyboardState*>(data);
    if(message==WM_IME_STARTCOMPOSITION && state)
        state->ime_composing=true;
    if(message==WM_IME_ENDCOMPOSITION && state)
        state->ime_composing=false;
    const bool special=wp==VK_RETURN || wp==VK_ESCAPE;
    // Keep Enter/Escape routed to the EDIT even during IME composition.
    // Otherwise IsDialogMessage may activate the default Close button while
    // the user is merely confirming a Japanese/Chinese/Korean candidate.
    if(message==WM_GETDLGCODE && special && state)
        return DefSubclassProc(edit,message,wp,lp)|DLGC_WANTMESSAGE;
    if(message==WM_KEYDOWN && special &&
       state && !state->ime_composing) {
        const HWND parent=GetParent(edit);
        if(parent && IsWindow(parent))
            SendMessageW(parent,kNativeQueryKeyMessage,wp,
                         reinterpret_cast<LPARAM>(edit));
        return 0;
    }
    if(message==WM_CHAR && (wp==L'\r' || wp==L'\x1b') &&
       state && !state->ime_composing)
        return 0; // no beep or duplicate default-button command
    if(message==WM_NCDESTROY)
        RemoveWindowSubclass(edit,native_query_edit_keyboard_proc,subclass_id);
    return DefSubclassProc(edit,message,wp,lp);
}

// A closed result combo activates its selected candidate. While dropped,
// Enter/Escape belong exclusively to the native list (commit/cancel choice),
// never to a provider request or parent-page navigation.
inline LRESULT CALLBACK native_query_combo_keyboard_proc(
    HWND combo,UINT message,WPARAM wp,LPARAM lp,
    UINT_PTR subclass_id,DWORD_PTR data) {
    auto* state=reinterpret_cast<NativeQueryKeyboardState*>(data);
    if(message==WM_IME_STARTCOMPOSITION && state) state->ime_composing=true;
    if(message==WM_IME_ENDCOMPOSITION && state) state->ime_composing=false;
    const bool special=wp==VK_RETURN || wp==VK_ESCAPE;
    if(message==WM_GETDLGCODE && special && state)
        return DefSubclassProc(combo,message,wp,lp)|DLGC_WANTMESSAGE;
    if(message==WM_KEYDOWN && special && state && !state->ime_composing) {
        if(SendMessageW(combo,CB_GETDROPPEDSTATE,0,0))
            return DefSubclassProc(combo,message,wp,lp);
        const HWND parent=GetParent(combo);
        if(parent && IsWindow(parent))
            SendMessageW(parent,kNativeQueryKeyMessage,wp,reinterpret_cast<LPARAM>(combo));
        return 0;
    }
    if(message==WM_CHAR && (wp==L'\r' || wp==L'\x1b') &&
       state && !state->ime_composing) return 0;
    if(message==WM_NCDESTROY)
        RemoveWindowSubclass(combo,native_query_combo_keyboard_proc,subclass_id);
    return DefSubclassProc(combo,message,wp,lp);
}

// Native review divider keyboard contract. Ctrl+Shift+Left/Right adjusts
// the SOURCE pane in 24 logical pixels; Ctrl+Shift+Home resets to the
// centered, DPI-aware split. Never changes row selection or source identity.
enum class NativeReviewSplitAction : unsigned {
    None=0, NarrowSource=1, WidenSource=2, Reset=3
};
inline constexpr UINT kNativeReviewSplitMessage = WM_APP + 0x352;
inline constexpr NativeReviewSplitAction native_review_split_key_action(
    UINT key, bool ctrl, bool shift, bool alt, bool active) noexcept {
    if(!active || !ctrl || !shift || alt) return NativeReviewSplitAction::None;
    if(key==VK_LEFT) return NativeReviewSplitAction::NarrowSource;
    if(key==VK_RIGHT) return NativeReviewSplitAction::WidenSource;
    if(key==VK_HOME) return NativeReviewSplitAction::Reset;
    return NativeReviewSplitAction::None;
}
inline constexpr bool native_review_split_valid_action(
    NativeReviewSplitAction action) noexcept {
    return action==NativeReviewSplitAction::NarrowSource ||
           action==NativeReviewSplitAction::WidenSource ||
           action==NativeReviewSplitAction::Reset;
}
inline constexpr int native_review_split_next_offset(
    int previous, NativeReviewSplitAction action) noexcept {
    const int bounded=(std::clamp)(previous,-2000,2000);
    switch(action) {
    case NativeReviewSplitAction::NarrowSource:
        return (std::max)(-2000,bounded-24);
    case NativeReviewSplitAction::WidenSource:
        return (std::min)(2000,bounded+24);
    case NativeReviewSplitAction::Reset:
        return 0;
    default:
        return bounded;
    }
}
// Installed on the actual native ListViews in production and in HWND tests.
// Intercept before ListView arrow-key selection changes; no synthetic
// WM_NOTIFY pointers, timers, tag actions or host-side callbacks.
inline LRESULT CALLBACK native_review_split_keyboard_proc(
    HWND list, UINT message, WPARAM wp, LPARAM lp,
    UINT_PTR subclass_id, DWORD_PTR) {
    if(message==WM_KEYDOWN) {
        const auto action=native_review_split_key_action(
            static_cast<UINT>(wp),
            (GetKeyState(VK_CONTROL)&0x8000)!=0,
            (GetKeyState(VK_SHIFT)&0x8000)!=0,
            (GetKeyState(VK_MENU)&0x8000)!=0,
            IsWindowVisible(list)!=FALSE);
        if(action!=NativeReviewSplitAction::None) {
            const HWND parent=GetParent(list);
            if(parent && IsWindow(parent))
                SendMessageW(parent,kNativeReviewSplitMessage,
                             static_cast<WPARAM>(action),0);
            return 0;
        }
    }
    if(message==WM_NCDESTROY)
        RemoveWindowSubclass(list,native_review_split_keyboard_proc,subclass_id);
    return DefSubclassProc(list,message,wp,lp);
}

// Keep the two real master/detail ListViews balanced across a resize.
// Rectangles use the dialog client coordinate system and remain separate
// from review identity, normalization and write logic.
struct ReviewSplitGeometry {
    RECT master{};
    RECT detail{};
};
inline ReviewSplitGeometry review_split_geometry(
    RECT master, RECT detail, int width_delta, int height_delta,
    int preferred_offset = 0, int min_master = 160, int min_detail = 180) {
    const int gap = detail.left - master.right;
    const int base_right = master.right + width_delta / 2;
    const int left_limit = master.left + min_master;
    const int right_limit = detail.right + width_delta - gap - min_detail;
    // A very narrow host rectangle keeps the existing proportional split;
    // otherwise a dragged divider cannot collapse either ListView.
    const int boundary = right_limit >= left_limit
        ? (std::clamp)(base_right + preferred_offset, left_limit, right_limit)
        : base_right;
    const int master_delta = boundary - master.right;
    master.right = boundary;
    master.bottom += height_delta;
    detail.left += master_delta;
    detail.right += width_delta;
    detail.bottom += height_delta;
    return {master, detail};
}

inline bool review_split_gap_hit(RECT master, RECT detail, int x, int y) noexcept {
    return x >= master.right && x < detail.left &&
           y >= (std::max)(master.top, detail.top) &&
           y < (std::min)(master.bottom, detail.bottom);
}

inline bool apply_review_split_geometry(HWND master_list, HWND detail_list,
                                        RECT original_master, RECT original_detail,
                                        int width_delta, int height_delta, int preferred_offset = 0) {
    if (!IsWindow(master_list) || !IsWindow(detail_list)) return false;
    const auto next = review_split_geometry(original_master, original_detail,
                                             width_delta, height_delta,
                                             preferred_offset);
    const UINT flags = SWP_NOZORDER | SWP_NOACTIVATE;
    return SetWindowPos(master_list, nullptr, next.master.left, next.master.top,
                        next.master.right - next.master.left,
                        next.master.bottom - next.master.top, flags) != FALSE &&
           SetWindowPos(detail_list, nullptr, next.detail.left, next.detail.top,
                        next.detail.right - next.detail.left,
                        next.detail.bottom - next.detail.top, flags) != FALSE;
}

// Single atomic move for all native dialog controls.  Moving siblings one by
// one during WM_SIZE left stale button invalidation/overlap artifacts. The
// original rectangles are always the unresized resource geometry, so repeated
// drag-resizes cannot accumulate rounding drift.
struct NativePreviewResizeChild {
    HWND window = nullptr;
    RECT original{};
    bool stretch_width = false;
    bool stretch_height = false;
    bool shift_down = false;
    bool shift_right = false;
};

inline bool apply_native_preview_resize(
    const std::vector<NativePreviewResizeChild>& children,
    HWND master_list, HWND detail_list, int width_delta, int height_delta,
    int preferred_offset = 0, int min_master = 160, int min_detail = 180) {
    if (children.empty() || children.size() > 256) return false;
    const RECT* master = nullptr;
    const RECT* detail = nullptr;
    for (const auto& child : children) {
        if (child.window == master_list) master = &child.original;
        if (child.window == detail_list) detail = &child.original;
    }
    const auto split = master && detail
        ? review_split_geometry(*master, *detail, width_delta, height_delta,
                                preferred_offset, min_master, min_detail)
        : ReviewSplitGeometry{};
    HDWP defer = BeginDeferWindowPos(static_cast<int>(children.size()));
    if (!defer) return false;
    for (const auto& child : children) {
        if (!IsWindow(child.window)) continue;
        const RECT& source = child.window == master_list && master ? split.master :
                             child.window == detail_list && detail ? split.detail :
                             child.original;
        const bool split_child = child.window == master_list || child.window == detail_list;
        const int x = source.left + (!split_child && child.shift_right ? width_delta : 0);
        const int y = source.top + (!split_child && child.shift_down ? height_delta : 0);
        const int w = source.right - source.left +
            (!split_child && child.stretch_width ? width_delta : 0);
        const int h = source.bottom - source.top +
            (!split_child && child.stretch_height ? height_delta : 0);
        defer = DeferWindowPos(defer, child.window, nullptr, x, y,
            (std::max)(8, w), (std::max)(8, h),
            SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOCOPYBITS);
        if (!defer) return false;
    }
    return EndDeferWindowPos(defer) != FALSE;
}

// Content-aware FIRST-OPEN column fitting. Samples at most 96 displayed
// names, not the user's full foobar library. Never call for a track change or
// overwrite a custom profile layout. Returns logical 96-DPI units.
inline int fit_initial_track_title_column(HWND list,
    const std::vector<std::wstring>& labels,int dpi) {
    if(!list || dpi<96) return 265;
    RECT area{};
    if(!GetClientRect(list,&area)) return 265;
    const int available=(std::max)(MulDiv(165,dpi,96),
        static_cast<int>(area.right-area.left)-MulDiv(225,dpi,96));
    int desired=static_cast<int>(SendMessageW(list,LVM_GETSTRINGWIDTHW,0,
        reinterpret_cast<LPARAM>(L"Track")))+MulDiv(34,dpi,96);
    const std::size_t max_samples=(std::min)(labels.size(),std::size_t(96));
    for(std::size_t i=0;i<max_samples;++i) {
        const auto& label=labels[i];
        if(label.empty()) continue;
        const int measured=static_cast<int>(SendMessageW(list,LVM_GETSTRINGWIDTHW,0,
            reinterpret_cast<LPARAM>(label.c_str())));
        if(measured>0) desired=(std::max)(desired,measured+MulDiv(30,dpi,96));
    }
    const int min_px=MulDiv(165,dpi,96);
    const int max_px=(std::max)(min_px,(std::min)(available,MulDiv(600,dpi,96)));
    const int actual=(std::clamp)(desired,min_px,max_px);
    return (std::max)(48,MulDiv(actual,96,dpi));
}

inline bool align_label_to_input(HWND dialog, int label_id, int input_id) {
    const HWND label = GetDlgItem(dialog, label_id);
    const HWND input = GetDlgItem(dialog, input_id);
    if (!label || !input) return false;
    RECT label_rect{}, input_rect{};
    if (!GetWindowRect(label, &label_rect) ||
        !GetWindowRect(input, &input_rect)) return false;

    // A combo box's RC height includes its drop-down list. Use the editable
    // field's actual screen rectangle, not the expanded list rectangle.
    COMBOBOXINFO combo{};
    combo.cbSize = sizeof(combo);
    if (GetComboBoxInfo(input, &combo)) {
        // COMBOBOXINFO.rcItem is LOCAL to the combo itself, not a desktop
        // rectangle! The previous code compared y=3..20 with a screen
        // y≈700 action, shifting label/control disastrously on a moved dialog.
        input_rect=combo.rcItem;
        MapWindowPoints(input,HWND_DESKTOP,
                        reinterpret_cast<POINT*>(&input_rect),2);
    }

    MapWindowPoints(HWND_DESKTOP, dialog,
                    reinterpret_cast<POINT*>(&label_rect), 2);
    MapWindowPoints(HWND_DESKTOP, dialog,
                    reinterpret_cast<POINT*>(&input_rect), 2);
    const int label_height = label_rect.bottom - label_rect.top;
    const int target_y = input_rect.top +
        ((input_rect.bottom - input_rect.top) - label_height) / 2;
    return SetWindowPos(label, nullptr, label_rect.left, target_y, 0, 0,
                        SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE) != 0;
}

// Align real native input text rows rather than assuming edit/combo fonts
// occupy the same vertical pixels as themed pushbutton captions. Repeated
// WM_SIZE calls use current control geometry, so alignment is idempotent.
// A multi-select ListView can have a first selected row DIFFERENT from
// the one the user actually activates. Resolve the explicit mouse/keyboard
// target only when THAT target is selected. Empty-space and unrelated
// selection notifications must not authorize a provider request.
inline int native_selected_release_activation_row(
    UINT notification, int clicked_row, int focused_row,
    bool clicked_selected, bool focused_selected, UINT key = 0) noexcept {
    if (notification == NM_DBLCLK)
        return clicked_row >= 0 && clicked_selected ? clicked_row : -1;
    if (notification == LVN_KEYDOWN && key == VK_RETURN)
        return focused_row >= 0 && focused_selected ? focused_row : -1;
    return -1;
}

// The existing Load release command consumes the first selected ListView row.
// Retarget it to the explicitly activated identity BEFORE dispatch, otherwise
// a multi-selection could load the wrong edition. Preserve the complete
// selection/focus snapshot until the native transition is verified. A failed
// ListView operation must not leave a different edition selected for Load.
inline bool native_focus_exact_release_row(HWND list, int target_row) {
    if (!list || target_row < 0) return false;
    const int count=ListView_GetItemCount(list);
    // Release browsing is bounded; never enumerate an unrelated 54k-track grid.
    if (count<=0 || count>4096 || target_row>=count ||
        (ListView_GetItemState(list,target_row,LVIS_SELECTED)&
         LVIS_SELECTED)==0)
        return false;
    std::vector<int> selected;
    int row=-1;
    while ((row=ListView_GetNextItem(list,row,LVNI_SELECTED))>=0) {
        if (row>=count) return false;
        selected.push_back(row);
    }
    if (selected.size()!=static_cast<std::size_t>(
            ListView_GetSelectedCount(list))) return false;
    const int prior_focus=ListView_GetNextItem(list,-1,LVNI_FOCUSED);
    if (prior_focus>=count) return false;
    if (selected.size()==1 && selected[0]==target_row &&
        prior_focus==target_row)
        return true; // Already exact: no redundant selection notifications.
    const auto set_state=[list](int index,UINT state,UINT mask) {
        LVITEMW item{};
        item.state=state;
        item.stateMask=mask;
        return SendMessageW(list,LVM_SETITEMSTATE,
            static_cast<WPARAM>(index),
            reinterpret_cast<LPARAM>(&item))!=FALSE;
    };
    const auto restore=[&]() {
        bool restored=set_state(-1,0,LVIS_SELECTED|LVIS_FOCUSED);
        for(const int original:selected)
            restored=set_state(original,LVIS_SELECTED,LVIS_SELECTED)&&restored;
        if(prior_focus>=0)
            restored=set_state(prior_focus,LVIS_FOCUSED,LVIS_FOCUSED)&&restored;
        return restored;
    };
    if(!set_state(-1,0,LVIS_SELECTED|LVIS_FOCUSED) ||
       !set_state(target_row,LVIS_SELECTED|LVIS_FOCUSED,
                  LVIS_SELECTED|LVIS_FOCUSED)) {
        restore();
        return false;
    }
    if(ListView_GetSelectedCount(list)==1 &&
       ListView_GetNextItem(list,-1,LVNI_SELECTED)==target_row &&
       ListView_GetNextItem(list,-1,LVNI_FOCUSED)==target_row)
        return true;
    restore();
    return false;
}

// LVN_ITEMACTIVATE is the ListView's platform-native user intent for
// double-click and keyboard activation. Never allow it to trigger network
// access on an unrelated tab, physical-recording hit or loaded track list.
inline bool may_activate_musicbrainz_release(UINT notification,
    bool live, bool release_search, bool release_loaded, bool source_matches,
    unsigned key = 0) {
    // LVN_ITEMACTIVATE is not consistently emitted for owner-data ListViews.
    // Use exactly one mouse event OR an explicit Return key notification.
    return (notification==NM_DBLCLK ||
            (notification==LVN_KEYDOWN && key==VK_RETURN)) &&
           live && release_search && !release_loaded && source_matches;
}

inline bool align_native_action_row(HWND dialog, int input_id,
                                     int button_id, bool combo,
                                     int optical_offset_px = 0) {
    const HWND input=GetDlgItem(dialog,input_id);
    const HWND button=GetDlgItem(dialog,button_id);
    if (!input || !button) return false;
    RECT input_rect{}, button_rect{}, outer_rect{};
    if (!GetWindowRect(input,&outer_rect) ||
        !GetWindowRect(button,&button_rect)) return false;
    input_rect=outer_rect;
    if (combo) {
        COMBOBOXINFO info{};
        info.cbSize=sizeof(info);
        if (!GetComboBoxInfo(input,&info)) return false;
        input_rect=info.rcItem;
        // Local combo edit item to desktop, THEN compare with GetWindowRect.
        MapWindowPoints(input,HWND_DESKTOP,
                        reinterpret_cast<POINT*>(&input_rect),2);
    }
    const int actual_middle=input_rect.top+(input_rect.bottom-input_rect.top)/2;
    const int button_middle=button_rect.top+(button_rect.bottom-button_rect.top)/2;
    const int delta=button_middle+optical_offset_px-actual_middle;
    if (delta == 0) return true;
    // Convert the current SCREEN rect to dialog CLIENT coordinates before
    // SetWindowPos. Using screen y here would shove controls off-screen on
    // moved/maximized windows, and x=0 would lose the search-field offset.
    MapWindowPoints(HWND_DESKTOP,dialog,
                    reinterpret_cast<POINT*>(&outer_rect),2);
    return SetWindowPos(input,nullptr,outer_rect.left,outer_rect.top+delta,0,0,
                        SWP_NOSIZE|SWP_NOZORDER|SWP_NOACTIVATE)!=FALSE;
}

// Structural bounds for the two-level MusicBrainz browser. The caption
// belongs to its own positive-height line and MUST NOT collide with the
// nested ListView's column header at 100%-200% DPI.
struct MusicBrainzPaneBounds {
    RECT hits{};
    RECT caption{};
    RECT details{};
};
inline MusicBrainzPaneBounds musicbrainz_pane_bounds(RECT frame,int dpi) {
    const int height=(std::max<int>)(0,frame.bottom-frame.top);
    const int detail_height=(std::clamp)(height/3,98,210);
    const int gap=(std::max)(26,MulDiv(29,dpi,96));
    const int top_height=(std::max)(70,height-detail_height-gap);
    const int upper_end=frame.top+top_height;
    return {
        {frame.left,frame.top,frame.right,upper_end},
        {frame.left,upper_end+5,frame.right,upper_end+23},
        {frame.left,upper_end+gap,frame.right,frame.bottom}
    };
}

// Set *all* fields with explicit LVIF_TEXT rather than relying on a
// ListView_SetItemText macro binding that can silently leave subitems blank.
// Caller keeps metadata data in its own immutable candidate model.
inline bool insert_native_preview_detail_row(HWND list, int index,
    const std::wstring& field, const std::wstring& original,
    const std::wstring& proposed, const std::wstring& status,
    LPARAM source_row=-1) {
    if (!list || index<0) return false;
    LVITEMW first{};
    first.mask=LVIF_TEXT|LVIF_PARAM;
    first.lParam=source_row;
    first.iItem=index;
    first.iSubItem=0;
    first.pszText=const_cast<LPWSTR>(field.c_str());
    const int inserted=static_cast<int>(SendMessageW(
        list,LVM_INSERTITEMW,0,reinterpret_cast<LPARAM>(&first)));
    if (inserted<0) return false;
    const std::wstring* values[]={&original,&proposed,&status};
    for(int column=1;column<4;++column) {
        LVITEMW item{};
        item.mask=LVIF_TEXT;
        item.iItem=inserted;
        item.iSubItem=column;
        item.pszText=const_cast<LPWSTR>(values[column-1]->c_str());
        if (!SendMessageW(list,LVM_SETITEMW,0,
                          reinterpret_cast<LPARAM>(&item))) {
            ListView_DeleteItem(list,inserted);
            return false;
        }
    }
    return true;
}


// Exact-edition field identity is the immutable LVIF_PARAM source index.
// A visible row changes under sort; -1/-2 are synthetic non-field rows.
inline std::optional<std::size_t> native_evidence_source_row(
    HWND list,int visible,std::size_t source_count) noexcept {
    if(!list || visible<0 || visible>=ListView_GetItemCount(list))
        return std::nullopt;
    LVITEMW item{}; item.mask=LVIF_PARAM; item.iItem=visible;
    if(!SendMessageW(list,LVM_GETITEMW,0,reinterpret_cast<LPARAM>(&item)) ||
       item.lParam<0 ||
       item.lParam>=1024 ||
       static_cast<std::size_t>(item.lParam)>=source_count)
        return std::nullopt;
    return static_cast<std::size_t>(item.lParam);
}
struct NativeEvidenceSortContext {
    std::vector<std::wstring> sort_values;
    bool descending=false;
};
inline int CALLBACK native_evidence_compare(LPARAM lhs,LPARAM rhs,
                                            LPARAM opaque) noexcept {
    const auto& c=*reinterpret_cast<const NativeEvidenceSortContext*>(opaque);
    const bool left=lhs>=0 && static_cast<std::size_t>(lhs)<c.sort_values.size();
    const bool right=rhs>=0 && static_cast<std::size_t>(rhs)<c.sort_values.size();
    if(left!=right) return left?-1:1;
    if(!left) return lhs==rhs?0:lhs>rhs?-1:1;
    const auto& a=c.sort_values[static_cast<std::size_t>(lhs)];
    const auto& b=c.sort_values[static_cast<std::size_t>(rhs)];
    const int comparison=CompareStringOrdinal(a.c_str(),-1,b.c_str(),-1,TRUE);
    if(comparison==CSTR_LESS_THAN) return c.descending?1:-1;
    if(comparison==CSTR_GREATER_THAN) return c.descending?-1:1;
    return lhs==rhs?0:lhs<rhs?-1:1;
}
inline bool native_sort_evidence_details(HWND list,int column,bool descending) {
    if(!list || column<0 || column>=4) return false;
    const int count=ListView_GetItemCount(list);
    if(count<0 || count>1026) return false;
    NativeEvidenceSortContext context;
    context.sort_values.resize(static_cast<std::size_t>(count));
    context.descending=descending;
    std::vector<bool> seen(static_cast<std::size_t>(count),false);
    for(int row=0;row<count;++row) {
        LVITEMW item{}; item.mask=LVIF_PARAM; item.iItem=row;
        if(!SendMessageW(list,LVM_GETITEMW,0,
                         reinterpret_cast<LPARAM>(&item))) return false;
        if(item.lParam<0) {
            if(item.lParam!=-1 && item.lParam!=-2) return false;
            continue;
        }
        if(item.lParam>=1024 || item.lParam>=count ||
           seen[static_cast<std::size_t>(item.lParam)]) return false;
        seen[static_cast<std::size_t>(item.lParam)]=true;
        // Read only the requested column. An unrelated oversized provider
        // value must not block a valid sort or quadruple Win32 text fetches.
        {
            const int col=column;
            // Provider values may exceed the old 4095-character fixed buffer.
            // A truncated comparison silently reorders equal prefixes by
            // source index rather than by the actual displayed field.
            // Grow only to a bounded 64K UTF-16 units; on larger input,
            // refuse sorting without changing the existing ListView order.
            std::wstring value;
            bool complete=false;
            for(int capacity=256;capacity<=65536;capacity*=2) {
                std::vector<wchar_t> buffer(static_cast<std::size_t>(capacity));
                LVITEMW text{};
                text.mask=LVIF_TEXT;
                text.iItem=row;
                text.iSubItem=col;
                text.pszText=buffer.data();
                text.cchTextMax=capacity;
                const auto copied=SendMessageW(list,LVM_GETITEMTEXTW,
                    static_cast<WPARAM>(row),
                    reinterpret_cast<LPARAM>(&text));
                if(copied<0) return false;
                if(copied<capacity-1) {
                    value.assign(buffer.data(),static_cast<std::size_t>(copied));
                    complete=true;
                    break;
                }
            }
            if(!complete) return false;
            context.sort_values[static_cast<std::size_t>(item.lParam)]=
                std::move(value);
        }
    }
    return ListView_SortItems(list,native_evidence_compare,
                              reinterpret_cast<LPARAM>(&context))!=FALSE;
}

// Provider, exact source ID and field are independent identity components.
// Never join them with an ambiguous delimiter: a provider may legitimately
// return repeated field names or source IDs across pages. A duplicated
// identity must clear selection instead of binding an unrelated visible row.
using NativeBrowserCandidateKey=std::array<std::string,3>;
struct NativeBrowserIdentityMatch {
    std::optional<std::size_t> unique_row;
    bool ambiguous=false;
};
inline NativeBrowserIdentityMatch native_browser_identity_match(
    const std::vector<NativeBrowserCandidateKey>& visible_keys,
    const NativeBrowserCandidateKey& previous_key) noexcept {
    std::optional<std::size_t> row;
    for(std::size_t i=0;i<visible_keys.size();++i) {
        if(visible_keys[i]!=previous_key) continue;
        if(row) return {std::nullopt,true};
        row=i;
    }
    return {row,false};
}

// A virtual provider ListView has no trustworthy LVIF_PARAM per row. Bind
// the selected UI row to the COMPLETE current candidate-order permutation
// before enabling or dispatching any read-only exact-release network request.
// Reused row indices, duplicate mappings, partial rebuilds and multi-select
// are not evidence of an unambiguous edition identity.
inline bool native_online_view_selection_matches(
    HWND list,const std::vector<std::size_t>& visible_order,
    std::size_t candidate_count,int selected_row) {
    if(!IsWindow(list) ||
       (GetWindowLongPtrW(list,GWL_STYLE)&LVS_OWNERDATA)==0 ||
       selected_row<0 || visible_order.empty() ||
       visible_order.size()>static_cast<std::size_t>((std::numeric_limits<int>::max)()) ||
       ListView_GetItemCount(list)!=static_cast<int>(visible_order.size()) ||
       ListView_GetSelectedCount(list)!=1 ||
       ListView_GetNextItem(list,-1,LVNI_SELECTED)!=selected_row ||
       static_cast<std::size_t>(selected_row)>=visible_order.size())
        return false;
    std::set<std::size_t> seen;
    for(const auto index:visible_order)
        if(index>=candidate_count || !seen.insert(index).second)
            return false;
    return (ListView_GetItemState(list,selected_row,LVIS_SELECTED)&LVIS_SELECTED)!=0;
}

// Resolve the currently displayed provider detail source only after the
// COMPLETE owner-data permutation and exactly one native selection agree.
// Reused ListView rows after sorting, refresh or partial asynchronous rebuild
// must never supply field proposals, tooltips, CUE previews or clipboard data.
inline std::optional<std::size_t> native_online_selected_candidate_index(
    HWND list,const std::vector<std::size_t>& visible_order,
    std::size_t candidate_count) {
    if(!IsWindow(list)) return std::nullopt;
    const int selected=ListView_GetNextItem(list,-1,LVNI_SELECTED);
    if(!native_online_view_selection_matches(
           list,visible_order,candidate_count,selected))
        return std::nullopt;
    return visible_order[static_cast<std::size_t>(selected)];
}

// An explicit CUE/album drill-down is a physical-source navigation, not a
// release Load. It requires the activated native row itself to be the SOLE
// selected row of a complete, unique owner-data candidate permutation.
// Recycled indices, partial rebuilds and multi-selection cannot retarget
// the physical source, current review or online Include decisions.
inline std::optional<std::size_t> native_verified_online_activation_source(
    HWND list,const std::vector<std::size_t>& visible_order,
    std::size_t candidate_count,int activated_row) {
    if(!native_online_view_selection_matches(
           list,visible_order,candidate_count,activated_row))
        return std::nullopt;
    return visible_order[static_cast<std::size_t>(activated_row)];
}

// A visible browser row is only a release-load target when its exact
// provider and edition ID occur once in BOTH the current visible candidate
// list and the official provider results. This deliberately counts repeated
// editions even when their displayed fields differ: field identity is useful
// for preview selection, but cannot disambiguate a network Load request.
inline bool native_verified_release_row(
    const std::vector<NativeBrowserCandidateKey>& visible_keys,
    std::size_t selected_row, std::string_view expected_provider,
    const std::vector<std::string>& verified_ids) noexcept {
    if(selected_row>=visible_keys.size() || expected_provider.empty())
        return false;
    const auto& selected=visible_keys[selected_row];
    if(std::string_view(selected[0])!=expected_provider ||
       selected[1].empty() || selected[2].empty())
        return false;
    std::size_t visible_matches=0;
    for(const auto& key:visible_keys)
        if(std::string_view(key[0])==expected_provider &&
           key[1]==selected[1]) ++visible_matches;
    std::size_t verified_matches=0;
    for(const auto& id:verified_ids)
        if(id==selected[1]) ++verified_matches;
    return visible_matches==1 && verified_matches==1;
}

// A pending asynchronous edition lookup is bound to the entire selected
// provider/edition/field triple, not merely to the reused ListView index.
// Recheck unique current provider evidence and EXACTLY one selected row
// immediately before publishing a response; no stale reply may be staged.
inline bool native_verified_pending_release_row(
    const std::vector<NativeBrowserCandidateKey>& visible_keys,
    std::size_t selected_row, std::size_t selected_count,
    const NativeBrowserCandidateKey& requested_key,
    const std::vector<std::string>& verified_ids) noexcept {
    return selected_count==1 && selected_row<visible_keys.size() &&
           visible_keys[selected_row]==requested_key &&
           native_verified_release_row(visible_keys,selected_row,
                                       requested_key[0],verified_ids);
}

// After a new provider query or a changed track, a virtual ListView may
// retain selection INDEX 0/1 while representing an entirely different
// release. A selected row is not an identity. Unless the exact source ID
// survives the rebuilt candidate order, reselect the explicit first row and
// refresh its evidence. This guards the Load release action from stale rows.
inline bool native_browser_selection_requires_reset(
    bool same_candidate_identity, int actual_selected_row,
    std::size_t verified_view_row) noexcept {
    if(!same_candidate_identity) return true;
    return actual_selected_row<0 ||
        static_cast<std::size_t>(actual_selected_row)!=verified_view_row;
}

// Explicit cancellation of one pending user-requested provider lookup reuses
// the existing Search button. Stop and response-epoch invalidation are owned
// by the dialog; this helper only changes the real Win32 button presentation.
inline constexpr bool native_online_lookup_can_cancel(
    bool pending, bool cancelling) noexcept {
    return pending && !cancelling;
}
inline bool native_apply_online_cancel_button(
    HWND button, bool pending, bool cancelling) noexcept {
    if(!button || !pending) return false;
    if(!SetWindowTextW(button,cancelling
        ? L"Cancelling..." : L"Cancel lookup")) return false;
    EnableWindow(button,native_online_lookup_can_cancel(
        pending,cancelling)?TRUE:FALSE);
    return true;
}

// Search progress is visible in the actual native button, not buried in a
// status label: a second deliberate click broadens nonmatching first-page
// Discogs hits without browsing an artist tree. No request starts merely
// because this caption is shown. Direct editions and master pagination never
// masquerade as a new search stage.
inline const wchar_t* native_discogs_search_caption(
    bool discogs_selected, bool master_next, bool has_published_results,
    bool correct_source, bool exact_edition_loaded, bool request_pending,
    std::size_t completed_stage, std::size_t stage_count) noexcept {
    if(!discogs_selected) return L"Search MusicBrainz";
    if(master_next) return L"Next master page";
    const bool may_broaden=has_published_results && correct_source &&
        !exact_edition_loaded && !request_pending &&
        stage_count>1 && stage_count<=16 &&
        completed_stage<stage_count-1;
    return may_broaden ? L"Broaden Discogs" : L"Search Discogs";
}

inline int native_window_dpi(HWND window) noexcept {
    // The foobar SDK targets older _WIN32_WINNT declarations, so resolve the
    // per-monitor API dynamically and retain the system-DPI fallback.
    using QueryFn=UINT (WINAPI*)(HWND);
    static const auto query=[]() -> QueryFn {
        const HMODULE user32=GetModuleHandleW(L"user32.dll");
        return user32 ? reinterpret_cast<QueryFn>(
            GetProcAddress(user32,"GetDpiForWindow")) : nullptr;
    }();
    if(query && window) {
        const UINT dpi=query(window);
        if(dpi) return static_cast<int>(dpi);
    }
    HDC dc=GetDC(window);
    if(!dc) return 96;
    const int dpi=GetDeviceCaps(dc,LOGPIXELSX);
    ReleaseDC(window,dc);
    return dpi>0 ? dpi : 96;
}

inline int native_edit_padding_for_dpi(int logical_pixels, int dpi) noexcept {
    return MulDiv(logical_pixels, (std::clamp)(dpi,96,384), 96);
}

// Native single-line EDIT fields put text near the TOP of a tall box;
// moving that tall box cannot align its glyphs with a themed button.
// Size the field to the actual UI font plus bounded padding first, and
// center the resulting edit *frame* against its adjacent action.
inline bool align_native_edit_to_action(HWND dialog,
                                        int edit_id, int button_id) {
    const HWND edit=GetDlgItem(dialog,edit_id);
    const HWND button=GetDlgItem(dialog,button_id);
    if (!edit || !button) return false;
    RECT field{}, action{};
    if (!GetWindowRect(edit,&field) || !GetWindowRect(button,&action))
        return false;
    HDC dc=GetDC(edit);
    if (!dc) return false;
    HFONT font=reinterpret_cast<HFONT>(SendMessageW(edit,WM_GETFONT,0,0));
    HGDIOBJ previous=font?SelectObject(dc,font):nullptr;
    TEXTMETRICW metrics{};
    const bool measured=GetTextMetricsW(dc,&metrics)!=FALSE;
    if (previous) SelectObject(dc,previous);
    ReleaseDC(edit,dc);
    if (!measured) return false;
    const int actionHeight=action.bottom-action.top;
    const int dpi=native_window_dpi(dialog);
    // The font already scales with DPI; scale only the optical pixel insets.
    const int edit_padding=native_edit_padding_for_dpi(6,dpi);
    const int baseline_offset=native_edit_padding_for_dpi(4,dpi);
    // Keep the native EDIT text's upper inset close to its actual text height.
    // At 100-200% Windows scaling avoid an unreasonably tall input frame.
    const int height=(std::min)(actionHeight,(std::max)(static_cast<int>(metrics.tmHeight)+edit_padding,
        native_edit_padding_for_dpi(15,dpi)));
    const int targetY=(action.top+action.bottom+baseline_offset-height)/2;
    MapWindowPoints(HWND_DESKTOP,dialog,reinterpret_cast<POINT*>(&field),2);
    POINT top{0,targetY};
    MapWindowPoints(HWND_DESKTOP,dialog,&top,1);
    if (field.top==top.y && field.bottom-field.top==height) return true;
    return SetWindowPos(edit,nullptr,field.left,top.y,
        field.right-field.left,height,SWP_NOZORDER|SWP_NOACTIVATE)!=FALSE;
}

// Keep the search field and its action aligned as one native toolbar.
inline bool align_native_search_field(HWND dialog) {
    return align_native_edit_to_action(
        dialog,IDC_METADATA_MB_QUERY,IDC_METADATA_MB_SEARCH);
}

inline void align_native_preview_form(HWND dialog) {
    constexpr int rows[][2] = {
        {IDC_METADATA_FILTER_LABEL, IDC_METADATA_FILTER},
        {IDC_METADATA_TRACK_FILTER_LABEL, IDC_METADATA_TRACK_FILTER},
        {IDC_BATCH_ROUTE_LABEL, IDC_BATCH_PROFILE_PICKER},
        {IDC_BATCH_DEST_LABEL, IDC_BATCH_DESTINATION},
        {IDC_BATCH_PATTERN_LABEL, IDC_BATCH_PATTERN},
    };
    for (const auto& row : rows)
        align_label_to_input(dialog, row[0], row[1]);
    // Theme-dependent text in a standard EDIT normally sits slightly higher
    // than text in a PUSHBUTTON with the same outer frame height.
    align_native_search_field(dialog);
    align_native_edit_to_action(dialog,IDC_METADATA_NAME_QUERY,IDC_METADATA_NAME_CLEAR);
    align_label_to_input(dialog,IDC_METADATA_NAME_QUERY_LABEL,IDC_METADATA_NAME_QUERY);
    align_native_edit_to_action(dialog,IDC_METADATA_TAG_QUERY,IDC_METADATA_TAG_CLEAR);
    align_label_to_input(dialog,IDC_METADATA_TAG_QUERY_LABEL,IDC_METADATA_TAG_QUERY);
    // The manual replacement EDIT is also a single-line native control.
    // Use the same font-measured optical baseline as the Search EDIT so
    // neither toolbar's value and action drift apart after a DPI resize.
    align_native_edit_to_action(dialog, IDC_METADATA_MANUAL_INPUT,
                                IDC_METADATA_USE_VALUE);
    // The combo RC height includes its dropdown; align *rcItem* with the
    // adjacent action buttons, not the full expanded list rectangle.
    align_native_action_row(dialog, IDC_METADATA_REVIEW_SCOPE,
                            IDC_METADATA_ACCEPT, true, 0);
}

} // namespace djmeta_foobar
