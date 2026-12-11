#pragma once
#include "stdafx.h"
#include <cstddef>
#include <functional>
#include <string>
#include <vector>
namespace djmeta_foobar {
using StudioCueReviewCheck = std::function<std::wstring()>;
// Returns the immutable shared History event sequence; zero means unrecorded.
using StudioCuePreviewNotice = std::function<std::size_t(std::size_t discs,std::size_t tracks)>;
#ifdef MMS_DIALOG_DISPATCH_QA
void run_precision_original_dialog_qa(HWND studio, void (*invalidate)(HWND),
                                     const std::function<std::wstring(bool)>& check_plan,
                                     StudioCuePreviewNotice preview_notice,
                                     const std::function<void(std::size_t,bool)>& history_qa,
                                     const std::function<std::wstring()>& audit_qa);
#endif
inline constexpr UINT kPrecisionCueBackToStudio = WM_APP + 0x6B0;
HWND studio_precision_cue_view(HWND studio);
// Presentation only: dismiss native CUE popups for this exact Studio owner.
void dismiss_studio_precision_cue_tooltips(HWND studio) noexcept;
// Path-free current review status; never an export or write approval.
// Optional path-free structured-row counts share the same live decision.
// Never copies catalog text, source IDs, CUE bytes or grants permission.
// Advisory rows keyed by immutable parent capture ordinal, not display
// index or sorted child MP3 slot. Only counts, never paths or metadata.
struct StudioCueSourceAuditRow {
    std::size_t source_index=0, disc_number=0, tracks=0;
    std::size_t reference_not_provided=0, reference_exact=0, reference_within_one=0;
    std::size_t reference_review=0, reference_unqualified=0;
    std::size_t structure_review=0, text_review=0;
    bool review_required=true;
};
std::wstring studio_precision_cue_audit_summary(HWND studio,std::wstring* structured_summary=nullptr,
    std::vector<StudioCueSourceAuditRow>* source_rows=nullptr);
HWND studio_precision_cue_history_view(HWND studio,std::size_t sequence) noexcept;
void open_studio_precision_cue_generator(HWND studio, metadb_handle_list_cref handles,
                                       StudioCueReviewCheck review_check,
                                       StudioCuePreviewNotice preview_notice,
                                       const std::vector<std::size_t>& source_ids);
void close_studio_precision_cue_generator(HWND studio);
}
