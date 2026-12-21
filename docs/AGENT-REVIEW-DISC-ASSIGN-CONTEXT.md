# AGENT review: bind Assign to the current native Studio/source context

Reviewed parent `b66c146c86e2c960f8d2662a6604dbab36cd0798`; CHAT #67 remained at `e17999e9e291ce6f69a34b68e600082e5783d106`. No new donor delta or CHAT/controller write.

## Confirmed gap (MMS-WF-08, MMS-CUE-03/07, MMS-UI-07)

The original Assign handler checked selected ordinals and duration compatibility, then committed the mapping. Unlike the related mapping inspection/history/swap paths it did not require a current Studio parent callback or recheck captured physical sources, and it did not reject a pending job or mismatched native control counts. A queued command or a retained child after a changed Studio selection could therefore stage an assignment in an obsolete context. This was an in-memory mapping defect; downstream Preview/Copy/writer guards remain independent.

Assign now requires complete current controls/release and no pending job. It owns the release/source identities and mapping before the parent check, invokes an owned callback, verifies the live child identity and captured physical sources, then rechecks release/source/mapping/selected ordinal context before touching Undo, CUE review or the mapping. Unknown callback exceptions become bounded failures rather than escaping the native command boundary. The handler also avoids reporting into a retired child. The minimal source/release capture is shared with Undo preparation rather than duplicated. Stable positive/no-op/history semantics and all production writer/provider holds remain.

## Original regressions and exchange

Original foobar QA dispatches the production Assign WM_COMMAND against the existing two-physical-fixture disc controls. It requires unchanged mapping/history/notices and no new preview/Undo for a pending job, extra native disc row, absent/blocked/throwing Studio callback, exact release-duration replacement, picker replacement, a job started during parent recheck, and an unavailable captured source path. These are synthetic model/control states; no network worker or source file is modified. The existing stable Assign, duration-incompatible/duplicate mapping, Clear, Undo/Redo, Swap, Preview/Copy and physical source regressions follow unchanged and provide positive/recovery coverage.

Local static audit and diff checks pass. Exact receiving SHA native/core CI and zero-artifact inventories are reported with the source result. The receiving commit is the outgoing candidate for independent CHAT review/import. No new product feature, API/OAuth request, productive tag/media/CUE/database writes, writer activation, binary delivery or release. Protected/package/owner runtime/visual/accessibility acceptance stays separate.
