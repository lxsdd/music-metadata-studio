# AGENT review: locale-independent CUE numeric grammar

Reviewed parent `f24cd5f46ab017f437cd7c76b8805c156381a924`; CHAT #67 remained at `e17999e9e291ce6f69a34b68e600082e5783d106`. No new donor delta or CHAT/controller write.

## Confirmed defect (MMS-CUE-07, MMS-FILE-03, MMS-NRM-01)

Both CUE output streams inherited the process-global C++ locale. A host/plugin setting numeric grouping could therefore turn a supported `1000:00:00` index into `1.000:00:00`. A custom grouping facet can likewise change TRACK numbers. The original implementation reproduced this locally: the new numeric-grammar regression aborted at the expected `1000:00:00` assertion before the fix. This was output formatting, not uncertainty in the integer millisecond/frame clock.

Both document and INDEX streams now explicitly use `std::locale::classic()`. Core production code does not change any process-global locale. Public interfaces, timing arithmetic, ruleset version, original tags, source/provider facts, review and all productive writer holds remain unchanged. The CUE byte grammar is invariant across host numeric locales.

## Qualification and exchange

Portable original generator tests cover normal locale, three-digit grouping, adversarial one-digit grouping, 1000-minute and 24-hour indices, byte-identical complete plans, TRACK 12 and unchanged integer boundaries/totals. Local strict C++20 compilation (`-Wall -Wextra -Werror -pedantic`) and the updated generator test pass. The pure external-export proposal for the synthetic long plan also qualifies locally; no CUE is written.

The original foobar fixture temporarily installs a test-only grouped C++ locale while dispatching the actual assigned Preview and Copy handlers. Its captured long duration and catalog are synthetic; disposable physical source bytes are not a decoded long MP3. The test requires an unconfirmed read-only plan with literal `INDEX 01 1000:00:00`, explicit confirmation before Copy, identical clipboard bytes, and stable current review/confirmation when restoring the previous locale. Returning to the original short catalog must discard confirmation. It checks unchanged disposable source bytes and absence of an external CUE. RAII restores the host locale. No HTTP, protected OAuth, real reference music, productive writes or installed-owner acceptance is implied.

Exact receiving SHA native/core CI and artifact counts are reported with the source result. This receiving commit is the outgoing candidate for independent CHAT review/import. Owner visual/accessibility/runtime, protected/package and release acceptance remain separate; no binary delivery, merge, tag or release.
