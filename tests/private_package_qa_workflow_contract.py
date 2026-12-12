#!/usr/bin/env python3
"""Offline safeguards for ephemeral, SHA-pinned read-only Studio package QA."""
from pathlib import Path

ROOT=Path(__file__).resolve().parents[1]
YAML=(ROOT / ".github/workflows/foobar.yml").read_text(encoding="utf-8")
START="  private-package-qualification:\n"
END="  # Internal PRs may publish short-lived QA artifacts"

def failures(content: str) -> list[str]:
    if content.count(START)!=1 or content.count(END)!=1:
        return ["missing unambiguous private packaging job"]
    block=content.split(START,1)[1].split(END,1)[0]
    required=[
        "github.event_name == 'pull_request'",
        "github.event.pull_request.head.repo.full_name == github.repository",
        "github.event.pull_request.head.ref == 'feature/online-metadata-discovery-foundation-20261009'",
        "github.event.pull_request.base.ref == 'main'",
        "github.event_name == 'push'",
        "contains(github.event.head_commit.message, '[qualify-private-package]')",
        "needs: [static-audit, windows-build, physical-sdk-runtime-qa]",
        "permissions:\n      contents: read",
        "runs-on: windows-2022",
        "github.event.pull_request.head.sha || github.sha",
        "Join-Path $env:RUNNER_TEMP 'mms-private-qualify'",
        "local-acceptance-build.ps1 -SourceSha $sha -OutputDirectory $target",
        "BUILD-MANIFEST.txt",
        "commit=' + $sha",
        "status=PASS",
        "Remove-Item -LiteralPath $target -Recurse -Force",
    ]
    out=["missing protected ephemeral SHA condition: "+x for x in required if x not in block]
    forbidden=("uses: actions/upload-artifact@", "secrets.MMS_DISCOGS_QA_TOKEN",
               "environment: discogs-qa", "-EnablePhysicalWrites",
               "uses: actions/create-release@")
    out.extend("forbidden package exposure: "+x for x in forbidden if x in block)
    return out

def tamper(needle: str, replacement: str) -> str:
    prefix, remainder=YAML.split(START,1)
    block, suffix=remainder.split(END,1)
    assert block.count(needle)==1, "ambiguous package mutation"
    return prefix+START+block.replace(needle,replacement,1)+END+suffix


REGULAR_START="  regular-package-readonly-host:\n"
REGULAR_END="  # Real SDK metadata mutation, but ONLY on one generated FLAC inside"
def regular_failures(content: str) -> list[str]:
    if content.count(REGULAR_START)!=1 or content.count(REGULAR_END)!=1:
        return ["missing unambiguous regular package host job"]
    block=content.split(REGULAR_START,1)[1].split(REGULAR_END,1)[0]
    required=(
        "github.event_name == 'pull_request'",
        "github.repository == 'lxsdd/music-metadata-studio'",
        "github.event.pull_request.head.repo.full_name == github.repository",
        "github.event.pull_request.number == 67",
        "github.event.pull_request.head.ref == 'chat/studio-product-development'",
        "github.event.pull_request.base.ref == 'main'",
        "needs: [static-audit, host-gate-script, windows-build]",
        "permissions:\n      contents: read",
        "persist-credentials: false",
        "git rev-parse HEAD",
        "local-acceptance-build.ps1 -SourceSha $sha -OutputDirectory $root",
        "'archive_dll_readback=PASS'",
        "'physical_tags_write_enabled=false'",
        "'external_cue_write_enabled=false'",
        "ExtractToDirectory($package,$extracted)",
        "component-dll: out/regular-package-qa/host-input/foo_music_metadata_studio.dll",
        "component-dll: out/regular-package-qa/host-input/x64/foo_music_metadata_studio.dll",
        "REGULAR_PACKAGE_HOST_READBACK=PASS",
        "if: always()",
        "Remove-Item -LiteralPath 'out/regular-package-qa' -Recurse -Force",
    )
    out=["missing regular read-only package guard: "+x for x in required if x not in block]
    pin="lxsdd/dev-infrastructure-public/.github/actions/foobar-host-smoke@31930d4fca571f449f2c57044bea5ba2e01f0ca7"
    if block.count(pin)!=2: out.append("both regular host loads must use original exact pin")
    for x in ("contents: write","-EnablePhysicalWrites","secrets.","environment:","uses: actions/upload-artifact@","gh release","||"):
        if x in block: out.append("forbidden regular package scope: "+x)
    return out

def main() -> None:
    assert not failures(YAML), failures(YAML)
    assert not regular_failures(YAML), regular_failures(YAML)
    for old,new in (
        ("github.event.pull_request.number == 67","github.event.pull_request.number == 65"),
        ("component-dll: out/regular-package-qa/host-input/x64/foo_music_metadata_studio.dll","component-dll: out/unverified.dll"),
        ("local-acceptance-build.ps1 -SourceSha $sha -OutputDirectory $root","local-acceptance-build.ps1 -SourceSha $sha -OutputDirectory $root -EnablePhysicalWrites"),
        ("permissions:\n      contents: read","permissions:\n      contents: write"),
    ):
        before,tail=YAML.split(REGULAR_START,1)
        block,after=tail.split(REGULAR_END,1)
        assert old in block
        assert regular_failures(before+REGULAR_START+block.replace(old,new,1)+REGULAR_END+after)
    print("PASS: regular read-only archive host qualification scope and negative mutations")
    for changed in (
        tamper("github.event.pull_request.head.repo.full_name == github.repository",
               "github.event.pull_request.head.repo.full_name != github.repository"),
        tamper("github.event.pull_request.base.ref == 'main'",
               "github.event.pull_request.base.ref == 'fork'"),
        tamper("github.event.pull_request.head.sha || github.sha",
               "github.sha"),
        tamper("needs: [static-audit, windows-build, physical-sdk-runtime-qa]",
               "needs: [static-audit]"),
        tamper("Join-Path $env:RUNNER_TEMP 'mms-private-qualify'",
               "Join-Path $env:USERPROFILE 'Music'"),
        tamper("Remove-Item -LiteralPath $target -Recurse -Force",
               "Write-Host 'leaving temporary package in runner'"),
    ):
        assert failures(changed), "unsafe internal package workflow mutation escaped"
    print("PASS: trusted PR exact-source ephemeral package, SDK QA dependency, fork exclusion, no publish, no writer activation")

if __name__=="__main__":
    main()
