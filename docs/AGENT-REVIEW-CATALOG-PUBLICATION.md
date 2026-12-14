# AGENT review: atomic native catalog-result publication

Reviewed parent `5894db003af72a0663efdd341b7495a08f6447f7`; CHAT #67 remained at `e17999e9e291ce6f69a34b68e600082e5783d106`. No new donor delta or CHAT/controller write.

## Confirmed exception-safety gap (MMS-WF-08, MMS-UI-07, MMS-SRC-02)

The original timer completion moved the complete catalog hits/query and optional Deezer reference into the workspace before adding native combo rows. A failed CB_ADDSTRING raised an inline error, but its outer catch left already inserted rows and the full model. Review could consequently see only a prefix of the available editions while the model retained unseen alternatives. There was no rollback of this partial native publication.

Publication now prepares every label before insertion, requires each returned native index to match its source ordinal, and commits the hits/query/optional reference only after all rows exist. Any conversion/allocation/insertion exception clears native rows, selection, model and query; a new paired reference is not retained after failure. The original timer exception boundary still presents the bounded error and disposes the completed job. No network retry or silent candidate selection occurs. Existing request-version/input checks, provider authorization holds, explicit review and disabled writers remain unchanged.

## Original regressions and exchange

Original foobar QA scopes a subclass to the actual album COMBOBOX and injects documented CB_ERR/CB_ERRSPACE returns at the first and second insertion. It forwards every other message to the production control. Tests dispatch the original WM_TIMER completion for ordinary Apple results and synthetic cached-reference results. Failure must leave zero visible/hidden candidates, no selected row/query/reference/reviewed CUE, and disabled Copy; it must show the retry diagnostic. Each failure is followed by a successful complete retry with both source IDs retained in order and the optional reference committed only on success. Subclass cleanup is RAII. Responses/reference metadata are synthetic, no HTTP/OAuth worker or productive file/tag/CUE/database mutation is performed. Existing Unicode/parser/current/stale/keyboard/Preview/Copy and writer-hold tests remain.

Local static audit and diff checks pass. Exact receiving SHA native/core CI and zero-artifact inventories are reported with the source result. The receiving commit is the outgoing candidate for independent CHAT review/import. No new product feature, API access, binary delivery or release. Actual memory exhaustion is not claimed as tested: the native failure return path is deliberately injected. Protected/package/owner runtime/visual/accessibility acceptance stays separate.
