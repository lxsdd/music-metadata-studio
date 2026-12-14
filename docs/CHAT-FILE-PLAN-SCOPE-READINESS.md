# Native File plan scope readiness

MMS-WF-02/06, MMS-UI-07, MMS-FILE-01/03: the existing Selected, Visible and All preview buttons now reflect the same batch review/route decision as native dispatch. Selected needs an actual current native mark, Visible needs a validated nonempty projection, All remains independent of the display filter. Native single-row and owner-data range notifications update only the cheap display state; the full batch audit is not repeated on every selection change. A rebuild invalidates the display cache before owner-data notifications; a completed Refresh republishes it. Command dispatch retains all existing independent source/route/scope revalidation and writer holds. This is read-only preview readiness, not final FileOps approval.

Original Studio HWND QA exercises no selection, explicit selection, sorted identity preservation, actual empty filter, reopening the filter without invented selection, refresh-in-progress/recovery and stale-plan denial. Source and tests require independent exact-head Win32/x64 CI.

Baseline CHAT PR67 `9f2d18ddc45f9c6010b8c3ad25713b9d2ee0b665`: integrated AGENT source `eb2be7c4f786e7e487a19f5c29e9a5f88fefccb0`, Core 47884894016 / Preview 47884894011 passed, zero artifacts. No donor changes beyond that source were present at review. Product/runtime/owner acceptance remains open.
