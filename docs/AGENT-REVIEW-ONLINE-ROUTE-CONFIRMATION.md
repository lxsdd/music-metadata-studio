# AGENT review: online evidence bound to route confirmation

Reviewed parent `6489e23ea2ae95a6c1c9550107ca304672ed5a5c`. CHAT #67 remained at `e17999e9e291ce6f69a34b68e600082e5783d106` at review entry; no unintegrated donor delta. Previous local-review/route corrections remain in this branch. No CHAT or controller mutation.

## Confirmed gap (MMS-WF-05/06, MMS-FILE-01, MMS-SRC-07)

Route candidates combine local staged metadata with separately selected online fields before the multi-source confirmation. The local decision/document checks did not bind those online choices. A valid same-count selection, explicit date target or provider-evidence change could leave local decisions and staged documents unchanged while the older joint raw filename was subsequently published.

The native consumer now freezes only online evidence actually contributing to the selected source scope, immediately after fresh workspace revalidation and before building candidates. It binds the online source ordinal, request context, exact selected indices/date mappings and full captured physical/evidence/comparison data. After confirmation it compares the current scoped binding before committing a candidate or advisory joint route. Added/removed scoped online selection is rejected; unrelated online generations cannot block a purely local route. Existing physical, rules, local-review, target and no-write gates remain. Snapshot equality is a read-only comparison, never qualification or consent; only one contributing online source is copied, not the library.

## Qualification and exchange

Portable tests cover unchanged capture, changed source evidence/provenance, comparison reason/shape and full physical before-image. The original two-physical-source host fixture uses synthetic immutable provider evidence without API/OAuth calls. Actual route MessageBoxes exercise context invalidation through the production query EDIT, same-count selected-field changes, same-value provenance changes and valid DATE -> DATE_RAW remapping. Each conflict must retain the newer online/local state without staging the old route. Stable Yes then uses the new full ISO date; the local-only positive control ignores an unrelated generation change. Physical WAV bytes remain unchanged and prior bulk/local-route regressions remain active.

Exact receiving SHA native/core CI and artifact count are in the source result. The receiving commit is the outgoing candidate for independent CHAT review/import against its own current source. No provider lookup, protected OAuth acceptance, productive media/tag/CUE/database write, binary, installation, merge or release. Owner/visual/screenreader/protected product acceptance remains separate.
