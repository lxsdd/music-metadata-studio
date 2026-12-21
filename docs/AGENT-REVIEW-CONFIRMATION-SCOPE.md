# AGENT review: confirmation preimages own their source/proposal scope

Reviewed parent `dada972d988475447023b2664e213d1349fae9bf`. CHAT #67 remained at `e17999e9e291ce6f69a34b68e600082e5783d106` at review entry; no unintegrated donor delta. Previous AGENT corrections remain in this branch. No CHAT or controller mutation.

## Reproduced helper-contract defect

The decision preimage helper copied actions/manual values but did not own the source/proposal coordinates used to capture them. A compiled reproducer against the parent returned true both for the original source and for another valid source with the same ACCEPT decision. The same issue affected different proposal ordinals with identical values. Existing native callers separately compared target lists, so this finding does **not** establish that the previously qualified native confirmation paths authorized another source or wrote tags.

The snapshot now owns both exact coordinates and their decisions. Matching validates that target list internally before comparing action/manual bytes. Caller mutations cannot rebind the captured scope. The native bulk Review and route confirmation paths pass their regenerated current scopes to that single check, removing the formerly necessary separate equality check. Original source/rules/settings/staged-document checks and default-No/no-op semantics remain intact. Bounds remain one million proposal targets / 100,000 sources and 32 MiB copied manual bytes; coordinate ownership adds at most one bounded source/proposal pair per target and no metadata-document or whole-library copy.

## Regression and handoff

The portable reproducer now rejects cross-source reuse. The static audit requires owned coordinates and live-scope binding in both native consumers, replacing its obsolete separate-comparison marker. Core regressions cover cross-source and cross-proposal identical values, caller-owned vector mutation and all prior changed-action/manual, shape, duplicate/stale/unsorted and resource-bound cases. The original host suite additionally verifies distinct actual reviewed proposal ordinals after both became ACCEPT, then exercises the existing real bulk and two-source route modals on the new snapshot type. Exact receiving SHA native/core CI and artifact count are recorded in the source result.

This is an AGENT architecture/safety consolidation, not a new product feature or rule semantics/ABI revision. No writer, owner media/tag/CUE/database mutation, binary, installation, merge or release. CHAT may independently review/import the exact receiving commit against its own current source. Owner/visual/screenreader/protected acceptance remains separate.
