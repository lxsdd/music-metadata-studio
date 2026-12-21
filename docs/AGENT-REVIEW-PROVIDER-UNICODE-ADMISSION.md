# AGENT review: reject deceptive Unicode before catalog result publication

Reviewed parent `923a0ee74064a29cd4431b30b00af4ea273d1aa8`; CHAT #67 remained at `e17999e9e291ce6f69a34b68e600082e5783d106`. No new donor delta or CHAT/controller mutation.

## Confirmed gap (MMS-SRC-05, MMS-UI-07, MMS-CUE-07)

The shared Apple/Deezer catalog text reader validated UTF-8 and ASCII controls, but accepted Unicode C1 controls, bidi overrides/isolates and invisible edition spoofing characters. CUE generation already rejected these through the existing common Unicode policy. Search-result titles/artists could consequently reach the native album list before that later gate. Both new Apple and Deezer regression executables failed against the original reader on such fields.

The shared catalog field reader now calls `precision_cue_safe_unicode_text` before returning provider text. The same existing policy covers malformed Unicode, hidden controls, noncharacters and preserved multilingual/combining/linguistic joiner text. Fields are rejected rather than sanitized or rewritten. Raw JSON syntax validation, field-size bounds, provider IDs, complete track/page validation, timing and no-write/review boundaries are retained. User queries and original/user/DJ metadata are not changed. The error is bounded ASCII and never reflects the rejected provider payload.

## Qualification and exchange

Original Apple search/lookup and Deezer album tests cover escaped and raw bidi controls, C1, invisible separators, BOM and Unicode noncharacters in titles/artists/track fields and optional genre. Positive fixtures preserve byte-identical multilingual text, combining accents, emoji ZWJ and Persian ZWNJ. Both original parser test executables pass locally under strict C++20 warnings-as-errors; the exact synthetic JSON expressions used by the native fixture were independently compiled and parsed as an additional setup check.

Original foobar QA feeds parsed synthetic catalog responses through worker-shaped completion data and the actual WM_TIMER/result HWND path. It requires the complete visible multilingual combo label, empty results/selection and disabled Copy after a poisoned later Apple hit, a safe bounded error, and no Deezer reference after a rejected Deezer album. It does not start a network worker or attest real provider/OAuth acceptance. Existing current/stale request, keyboard, reviewed CUE, source/target and writer-hold regressions remain.

Exact receiving SHA core/native CI and zero-artifact inventories are reported with the source result. This receiving commit is the outgoing candidate for independent CHAT review/import. No new feature, provider API/authentication, productive tag/media/CUE/database write, writer activation, binary delivery or release. Protected/package/owner runtime/visual/accessibility acceptance stays separate.
