"""Offline guard: canonical Studio PR alone can run source-pinned
protected live native foobar QA; no Secret escapes into ordinary jobs.
"""
from pathlib import Path
SOURCE=(Path(__file__).resolve().parents[1]/".github/workflows/foobar.yml").read_text(encoding="utf-8")
OLD="31930d4fca571f449f2c57044bea5ba2e01f0ca7"
NEW="2878afb5c1625dc1344ff357353133ef0a11b5eb"
PREFIX="  discogs-authorized-native:\n"
END="  # One-shot source-to-component package qualification"

def problems(full:str)->list[str]:
    if full.count(PREFIX)!=1 or full.count(END)!=1:
        return ["missing unique protected job"]
    head,tail=full.split(PREFIX,1)
    protected=tail.split(END,1)[0]
    bad=[]
    for c in (
        "github.event_name == 'pull_request'",
        "github.event.pull_request.number == 45",
        "github.event.pull_request.head.repo.full_name == github.repository",
        "github.event.pull_request.head.ref == 'feature/online-metadata-discovery-foundation-20261009'",
        "github.event.pull_request.base.ref == 'main'",
        "github.event_name == 'workflow_dispatch'",
        "inputs.discogs_live == true",
        "environment: discogs-qa",
        "needs: [static-audit, host-gate-script, windows-build]",
        "ref: ${{ github.event.pull_request.head.sha || github.sha }}",
        "if: matrix.platform == 'Win32'",
        "secrets.MMS_DISCOGS_QA_TOKEN",
        "authorized-discogs-probe: 'true'",
        "authorized-discogs-full-artist-probe:",
        "MMS_DISCOGS_QA_RELEASE_ID:",
        "lxsdd/dev-infrastructure-public/.github/actions/foobar-host-smoke@"+NEW,
    ):
        if c not in protected: bad.append("missing trusted native condition "+c)
    if "MMS_PROTECTED_NATIVE_HOST=SKIPPED_PINNED_ACTION_MANUAL_ONLY" in protected:
        bad.append("native QA still marked manual-only")
    if "if: github.event_name == 'workflow_dispatch'\n        uses: lxsdd/dev-infrastructure-public/.github/actions/foobar-host-smoke@" in protected:
        bad.append("native action still manually gated")
    if protected.count("secrets.MMS_DISCOGS_QA_TOKEN") != 2 or "secrets.MMS_DISCOGS_QA_TOKEN" in head:
        bad.append("protected token scope changed or escaped")
    if full.count("lxsdd/dev-infrastructure-public/.github/actions/foobar-host-smoke@"+NEW)!=1:
        bad.append("new privileged ref reused by unprotected job")
    # Count the ordinary build and the regular archive host loads separately.
    # Neither may borrow the privileged action or its environment.
    ordinary_start="  windows-build:\n"
    regular_start="  regular-package-readonly-host:\n"
    regular_end="  # Real SDK metadata mutation, but ONLY on one generated FLAC inside"
    pin="lxsdd/dev-infrastructure-public/.github/actions/foobar-host-smoke@"+OLD
    if head.count(ordinary_start)!=1 or head.count(regular_start)!=1 or head.count(regular_end)!=1:
        bad.append("missing distinct ordinary and regular package host scopes")
    else:
        ordinary, regular=head.split(regular_start,1)
        regular=regular.split(regular_end,1)[0]
        ordinary=ordinary.split(ordinary_start,1)[1]
        if ordinary.count(pin)!=2 or regular.count(pin)!=2 or full.count(pin)!=4:
            bad.append("original unprivileged action pin drift")
        if "environment:" in regular or "secrets." in regular or "contents: write" in regular:
            bad.append("regular package job gained privilege")
    if "pull_request_target:" in full or "uses: actions/upload-artifact@" not in full:
        bad.append("unexpected protected event or publication contract changed")
    return bad

def main()->None:
    assert not problems(SOURCE),problems(SOURCE)
    # Restrict mutations to the protected job. Other ordinary QA jobs
    # deliberately share same-repository branch filters and must not mask a
    # regression in the credential-bearing job.
    def mutate_protected(needle:str,replacement:str)->str:
        head,tail=SOURCE.split(PREFIX,1)
        block,end=tail.split(END,1)
        assert block.count(needle)==1,"ambiguous native protection target"
        return head+PREFIX+block.replace(needle,replacement,1)+END+end

    fixtures=(
        mutate_protected("github.event.pull_request.number == 45",
                         "github.event.pull_request.number == 46"),
        mutate_protected("github.event.pull_request.head.repo.full_name == github.repository",
                         "github.event.pull_request.head.repo.full_name != github.repository"),
        mutate_protected("environment: discogs-qa", "environment: unprotected"),
        mutate_protected("github.event.pull_request.base.ref == 'main'",
                         "github.event.pull_request.base.ref == 'foreign'"),
        mutate_protected("lxsdd/dev-infrastructure-public/.github/actions/foobar-host-smoke@"+NEW,
                         "lxsdd/dev-infrastructure-public/.github/actions/foobar-host-smoke@"+OLD),
        mutate_protected("authorized-discogs-probe: 'true'",
                         "authorized-discogs-probe: 'false'"),
    )
    for mutated in fixtures:
        assert problems(mutated),"unsafe protected-host workflow mutation escaped"
    # The additional ordinary archive loads are required in their own job,
    # and must not substitute a protected action or gain secret access.
    head, rest=SOURCE.split("  regular-package-readonly-host:\n",1)
    job, tail=rest.split("  # Real SDK metadata mutation, but ONLY on one generated FLAC inside",1)
    for old,new in (
        ("foobar-host-smoke@"+OLD,"foobar-host-smoke@"+NEW),
        ("foobar-host-smoke@"+OLD,"foobar-host-smoke@"+"0"*40),
        ("permissions:\n      contents: read","permissions:\n      contents: write"),
        ("permissions:\n      contents: read","environment: discogs-qa\n    permissions:\n      contents: read"),
    ):
        assert old in job
        mutated=head+"  regular-package-readonly-host:\n"+job.replace(old,new,1)+"  # Real SDK metadata mutation, but ONLY on one generated FLAC inside"+tail
        assert problems(mutated),"unsafe regular-package host mutation escaped"
    print("PASS: real authenticated native protected PR-only source-pinned Win32/x64 host policy and negative mutations")

if __name__=="__main__": main()
