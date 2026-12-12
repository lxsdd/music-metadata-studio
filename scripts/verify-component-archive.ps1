# Verify actual archive DLL bytes against original build outputs.
param(
    [Parameter(Mandatory = $true)][string]$Component,
    [Parameter(Mandatory = $true)][ValidatePattern('^[0-9a-fA-F]{64}$')][string]$Win32Sha256,
    [Parameter(Mandatory = $true)][ValidatePattern('^[0-9a-fA-F]{64}$')][string]$X64Sha256
)
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.IO.Compression.FileSystem
$archive = [IO.Compression.ZipFile]::OpenRead((Resolve-Path -LiteralPath $Component).Path)
try {
    if ($archive.Entries.Count -ne 2) { throw 'Unexpected component archive inventory.' }
    foreach ($required in @(
        @{ Name = 'foo_music_metadata_studio.dll'; Hash = $Win32Sha256 },
        @{ Name = 'x64/foo_music_metadata_studio.dll'; Hash = $X64Sha256 }
    )) {
        $matches = @($archive.Entries | Where-Object { $_.FullName.Replace('\','/') -ceq $required.Name })
        if ($matches.Count -ne 1) { throw "Missing or duplicate component entry: $($required.Name)" }
        $sha256 = [Security.Cryptography.SHA256]::Create()
        try {
            $stream = $matches[0].Open()
            try {
                $actual = [BitConverter]::ToString($sha256.ComputeHash($stream)).Replace('-','')
                if ($actual -ine $required.Hash) { throw "Component DLL bytes differ: $($required.Name)" }
            } finally { $stream.Dispose() }
        } finally { $sha256.Dispose() }
    }
} finally { $archive.Dispose() }
