# Original fingerprint output: one result allocation and fixed byte grammar

Baseline PR65 `b1df891ad8cf9bf476af89dd4a3b9b08adf802d2`; current CHAT `a0f91675a22481ee6d7a5cee7abf1720f3b57899`. Existing exclusive AGENT route, current controller and receiving CI apply. Reuse original SHA/locale/source/ordered-value review and native regression evidence. No donor transfer, new hash algorithm or alternate metadata engine.

## Independent review and correction

The actual `Sha256::finish` rendered eight words through a localized numeric stream and copied the stream buffer into its returned string. The previous explicit classic locale fixed correctness; this review targets the remaining repeated formatting/allocation overhead in exact source/review/FilePlan/CUE identity checks. One direct fixed-width lowercase hexadecimal result replaces the stream. Each of eight 32-bit words emits eight high-to-low nibbles into exactly 64 bytes, preserving leading zeros, byte order, case and every existing classic digest. Hash padding/compression/input grammar/ordering/provenance and source guards are unchanged. No cache, unsafe identity reuse, result truncation or arbitrary input limit is added.

The original core test retains known empty, ordered-value, different-source and adversarial grouped-locale cases and adds independent Python hashlib reference vectors for ordered ARTIST/TITLE, UTF-8 TITLE and a digest beginning with 00. All 4096 complete baseline/candidate digest strings must also match, not only a timing checksum. Existing original Win32/x64 SDK snapshot/full revalidation under grouped locales and true stale-witness refusal execute the changed producer; exact receiving six-job CI remains required. Independent CHAT second review of this AGENT optimization is PENDING/OPEN; full original-code/product DoD remains open.

## Measurement plan and acceptance, fixed before pinned comparison

Use `tests/fingerprint_cost_benchmark.cpp`, a standalone original-implementation measurement (not a replacement hash, timing CI gate or new benchmark framework). Same benchmark bytes for both implementations; only the immutable normalizer source differs. Same compiler, x86-64 host and flags `-std=c++20 -O2 -Wall -Wextra -Werror -pedantic`, no LTO. Dataset: 4096 deterministic synthetic documents, eight fields, ordered artist/genre multivalues and 128-byte comment; no owner media. Each invocation builds its input before measurement, warms with two corpus passes, then times four passes (16384 fingerprints), counts ordinary operator-new calls in that region and checks a deterministic digest checksum. Allocation hooks are noinline in both builds, without warning suppression. This instrumentation counts this single-thread native C++ executable's allocations, not all OS/DLL allocations or RSS.

Run twelve paired invocations per implementation, alternating AB/BA order, retain all samples. Acceptance: all 4096 full outputs and reference vectors identical; allocations decrease by at least one per hash; paired median candidate/baseline wall ratio <=1.05. Report medians and dispersion, including any noisy or contrary samples. No cold-start, Windows-host, whole-engine/UI, real-library or production throughput claim. Preliminary working-tree exploration is excluded from the pinned final comparison. Final source receipt will identify immutable candidate and source/benchmark blobs and the complete paired measurements. If acceptance fails, do not claim or publish an optimization.

Local strict original core tests, static native audit and whitespace checks PASS. No active settings/rules, ordered original/user/DJ tags, productive writer, workflow/CI definition, binary/package/installation, release/merge, controller/claim/task or API/OAuth mutation. Existing native source/preview/CUE safety remains mandatory and owner acceptance separate.

## Immutable paired comparison, 13 December 2026

Measured candidate `b283f3f43607294c90aff6f36d1197a7e0ce8dcc`, independently fetched as an immutable Git object before measurement, parent baseline `b1df891ad8cf9bf476af89dd4a3b9b08adf802d2`. Final branch publication will retain the same production/test/benchmark blobs; its child receipt changes only this document. No donor.

| Input | Git blob |
|---|---|
| Baseline normalizer | `a8b6568e8c36ac9e8298f22dcf788ca8a92cd80f` |
| Candidate normalizer | `4568cfa049d1412c04aea03bfcedc46babf8ec19` |
| Common benchmark | `28c6baa598babdaaa5477de5c010b5321e28beb4` |
| Common header | `5e78560cfe5b3dcd8c09170b11b71e1e6bb81ed9` |

Both original normalizer sources and the common benchmark were extracted with `git show SHA:path`; both executable builds used the stated identical flags and include tree, GCC 14.2.0, x86_64 Linux on the same shared host. All paired invocations were serial on that same host. No Windows timing or owner machine was used.

All 4096 complete output lines match byte for byte. SHA256 of either newline-terminated dump: `571ffb6980734f02de11a387471d49dea1aceba30c4253d56c06d19ea7b4a0b6`. Every timed invocation processed 16384 hashes with checksum `10780930661161092094`. Every baseline sample counted 32768 allocation calls; every candidate sample counted 16384: 2 → 1 per fingerprint, a 50% reduction in this measured counter.

| Pair | Run order | Baseline ns | Candidate ns |
|---|---|---:|---:|
| 1 | AB | 73451427 | 38736788 |
| 2 | BA | 56985162 | 60681551 |
| 3 | AB | 78963611 | 61312204 |
| 4 | BA | 118749112 | 54255895 |
| 5 | AB | 52544037 | 86931925 |
| 6 | BA | 125138824 | 61752277 |
| 7 | AB | 54791183 | 93696963 |
| 8 | BA | 119612407 | 73739484 |
| 9 | AB | 68711111 | 129622092 |
| 10 | BA | 55023538 | 93101546 |
| 11 | AB | 69708738 | 48065812 |
| 12 | BA | 52417291 | 113647873 |

A = baseline; B = candidate. All twelve pairs retained, including the six where the candidate was slower. Baseline median 69.2099245 ms, range 52.417291–125.138824 ms. Candidate median 67.7458805 ms, range 38.736788–129.622092 ms. Median paired candidate/baseline ratio 0.9206636587; predeclared <=1.05 threshold met. These noisy shared-host wall times do not establish a reliable speedup or non-regression bound on other machines; no statistical significance or UI latency claim. The repeatable resource result is one fewer ordinary allocation per hash with the same bytes. Cold-start/RSS/Windows-host/UI/real-library performance remains NOT_MEASURED.

Earlier working-tree exploration was not included in the fixed comparison: an initial single observation had baseline 48.705 ms and candidate 75.789 ms, followed by noisy exploratory pairs. The pinned sample table above is the complete final predeclared comparison, not a selection of favorable runs.
