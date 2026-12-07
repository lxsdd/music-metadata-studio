# AGENT review: revalidate workspace lifetime after Refresh confirmation

Reviewed parent `e5e2355d88881901c0d6202f06787061102a59c5`; CHAT #67 remained at `e17999e9e291ce6f69a34b68e600082e5783d106`. No new donor delta or CHAT/controller mutation.

## Confirmed gap (MMS-WF-01/08, MMS-UI-05/08)

The original Refresh function passed its default-No MessageBox, then immediately dereferenced its existing PreviewState to hide/close the CUE child and replace the snapshot. MessageBox pumps UI messages; owner-window teardown/replacement can retire that model before a Yes returns. Unlike the reviewed bulk/route/discard paths, Refresh had no post-modal original-window/instance check. The unsafe dereference order was confirmed in the original function.

Refresh now owns its HWND, generation and userdata address before opening the modal. After Yes it checks only those captured values against the live window/current workspace before any model access, CUE teardown, lookup cancellation or replacement capture. A retired frame returns without modifying its old/new workspace. Declined Refresh and stable confirmed Refresh retain their previous semantics, including no productive writes and manual-query/source preservation. Stale source snapshots can still be explicitly refreshed; this is a lifetime check, not a metadata-freshness veto.

## Original regressions and exchange

The existing QA-only actual MessageBox helper is shared by Refresh and prior bulk/route/discard tests rather than duplicated. Original-host tests verify default-No preservation of context and dependent preview, stable Yes recapture of the same original physical handles/fingerprint with no Undo/old preview, and a generation retirement injected while the real Refresh modal pumps. The latter must preserve the newer local Manual document/decisions, Undo, history and context rather than continuing the old Refresh. The injected generation is restored by RAII. This simulates retirement; it does not claim that a real owner HWND was destroyed in this specific test. Prior actual Studio/CUE owner teardown regressions remain independent.

The static audit additionally requires captured generation before the modal and live userdata verification before any dependent-preview teardown. Exact receiving SHA native/core CI and zero-artifact inventories are reported with the source result. The receiving commit is the outgoing candidate for independent CHAT review/import. No new product feature, API/OAuth request, productive tag/media/CUE/database write, writer activation, binary delivery or release. Protected/package/owner runtime/visual/accessibility acceptance stays separate.
