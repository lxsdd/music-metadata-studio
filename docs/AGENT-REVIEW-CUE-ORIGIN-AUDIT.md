# AGENT review: reject nonzero millisecond origin before exact-frame audit

Reviewed parent `25ce7cb729fd7438790bd0471cb5b32d16eee6b1`; CHAT #67 remained at `e17999e9e291ce6f69a34b68e600082e5783d106`. No new donor delta or CHAT/controller write.

## Confirmed gap (MMS-CUE-07)

The public read-only boundary auditor verified a first frame of zero but did not require the generated first elapsed millisecond value to be zero. A detached corrupted plan starting at 1–6 ms still rounds to frame zero and could receive ExactFrames against a zero-origin reference, despite violating the generator's disc-clock invariant. The new original audit regression failed against the prior header. Existing physical-bounds and edition/export checks independently reject this input; no productive writer bypass is claimed.

The auditor now requires both zero elapsed ms and zero first frame before collecting any differences. Invalid plans return the existing empty Rejected result, with no partial exact/review counts. This aligns the raw auditor with the generator and existing physical/edition gates without changing valid timing arithmetic, public data structures, ruleset version, metadata or writer authorization.

## Qualification and exchange

Original generator/audit tests reject each 1–6 ms corrupted origin, while retaining canonical positive/multidisc/reference cases. Strict local C++20 compilation with warnings-as-errors passes after the correction. Original foobar QA takes the actual dialog's detached reviewed export plan, verifies its exact-frame positive audit, rejects shifted copies with zero partial evidence, and requires unchanged current confirmed preview and clipboard bytes afterwards. The auditor itself is a public pure helper; this test does not claim that a new audit UI or reference-import feature was added. Existing actual Preview/Copy/physical source/target and no-write tests remain.

The parent Refresh lifetime correction is now independently qualified: exact source `25ce7cb729fd7438790bd0471cb5b32d16eee6b1`, Core #47822105955 (70/70 Linux, 72/72 Windows), native #47822105784, all six mandatory jobs and original Win32/x64 dispatch/cleanup PASS; three run artifact inventories zero. Receiving SHA qualification is reported separately with the source result, not inherited from the parent.

The receiving commit is the outgoing candidate for independent CHAT review/import. No new feature, provider/API/OAuth request, productive tag/media/CUE/database writes, writer activation, binary delivery or release. Protected/package/owner runtime/visual/accessibility acceptance stays separate.
