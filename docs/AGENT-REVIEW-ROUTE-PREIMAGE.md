# AGENT review: preserve newer source routing across confirmation

Reviewed parent `6316fb7bb27ca8b3caf3da0d84e7e39987dc4a5f`; CHAT #67 remained at `e17999e9e291ce6f69a34b68e600082e5783d106`. No new donor delta or CHAT/controller write.

## Confirmed gap (MMS-WF-05/06, MMS-FILE-01, MMS-UI-02)

The original multi-source route path prepared candidates before its default-No MessageBox. Its post-dialog checks bound selection, current picker text, metadata decisions/staged documents and contributing online evidence. They did not compare the previously staged per-source routing state. A nested single-source route could therefore commit a newer Copy intent or filename, restore the picker's text, and then be overwritten by Yes on the older modal. The newer route's Undo and history relationship would also be replaced.

The route path now owns exact scoped source handle/fingerprint/physical identity, profile/root/expression/raw name and explicit action intent before evaluating candidates. It compares all scoped preimages after the existing fresh source/rules/selection/metadata checks and before any row swap. A mismatch refuses the older action without modifying the newer route, Undo or history. Captures contain routing strings and handles, not another copy of metadata documents; they remain local to the synchronous action and are not consent or persisted state. The workspace generation is captured before the modal and checked before any post-modal state access. Existing stable Yes, No, exact no-op, online provenance, physical/CUE and no-write guards remain.

## Original regressions and exchange

The existing two-physical-source original-foobar fixture now invokes the production single-source `apply_to_rows` inside the actual multi-source MessageBox. One case changes the explicit source intent to Copy; another evaluates a new literal filename. Both restore picker controls before Yes, require the older modal to refuse, retain the newer source-local plan and one-source Undo, and require exactly the nested history event. The production Undo then restores the prior route while preserving local Manual metadata. Existing stable confirmation/no-op and synthetic online-route cases follow; original tagged-WAV bytes are reread unchanged.

Exact receiving SHA CI and zero-artifact results are reported with the source result. This receiving commit is the outgoing candidate for independent CHAT review/import. No new product feature, provider/authentication request, productive tag/media/CUE/database write, writer activation, binary delivery or release. Owner visual/accessibility/runtime and protected/package acceptance remain separate.
