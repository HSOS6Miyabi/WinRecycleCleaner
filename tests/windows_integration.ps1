param(
    [Parameter(Mandatory)][string]$Harness,
    [Parameter(Mandatory)][string]$Cleaner,
    [Parameter(Mandatory)][string]$Source
)
$ErrorActionPreference = 'Stop'
$PSNativeCommandUseErrorActionPreference = $false
$base = Join-Path ([IO.Path]::GetTempPath()) ('WinRecycleCleaner-test-' + [Guid]::NewGuid().ToString('N'))
function Assert-True([bool]$Condition, [string]$Message) {
    if (-not $Condition) { throw $Message }
}
function New-Dir([string]$Path) {
    [void][IO.Directory]::CreateDirectory($Path)
}
function New-User([string]$Root, [string]$Sid) {
    $path = Join-Path (Join-Path $Root '$Recycle.Bin') $Sid
    New-Dir $path
    return $path
}
function Write-Index([string]$Path, [int]$Age, [int]$Version = 2) {
    $original = $script:sentinel
    $chars = [Text.Encoding]::Unicode.GetBytes($original + [char]0)
    if ($Version -eq 1) { $bytes = [byte[]]::new(544); $offset = 24 }
    else { $bytes = [byte[]]::new(28 + $chars.Length); $offset = 28 }
    [BitConverter]::GetBytes([uint64]$Version).CopyTo($bytes, 0)
    [BitConverter]::GetBytes([uint64]123).CopyTo($bytes, 8)
    [BitConverter]::GetBytes([DateTime]::UtcNow.AddDays(-$Age).ToFileTimeUtc()).CopyTo($bytes, 16)
    if ($Version -eq 2) { [BitConverter]::GetBytes([uint32]($chars.Length / 2)).CopyTo($bytes, 24) }
    $chars.CopyTo($bytes, $offset)
    [IO.File]::WriteAllBytes($Path, $bytes)
}
function New-Pair([string]$User, [string]$Token, [int]$Age, [int]$Version = 2, [string]$Kind = 'file') {
    $i = Join-Path $User ('$I' + $Token)
    $r = Join-Path $User ('$R' + $Token)
    Write-Index $i $Age $Version
    switch ($Kind) {
        file { [IO.File]::WriteAllText($r, 'payload') }
        directory { New-Dir (Join-Path $r 'nested'); [IO.File]::WriteAllText((Join-Path $r 'nested\child.txt'), 'child') }
        readonly { [IO.File]::WriteAllText($r, 'readonly'); [IO.File]::SetAttributes($r, [IO.FileAttributes]::ReadOnly) }
        junction { New-Item -ItemType Junction -Path $r -Target $script:outside | Out-Null }
        symlink { New-Item -ItemType SymbolicLink -Path $r -Target $script:sentinel | Out-Null }
        dirsymlink { New-Item -ItemType SymbolicLink -Path $r -Target $script:outside | Out-Null }
        dangling { New-Item -ItemType SymbolicLink -Path $r -Target (Join-Path $script:outside 'nonexistent.txt') | Out-Null }
        nestedlinks {
            New-Dir (Join-Path $r 'nested')
            New-Item -ItemType SymbolicLink -Path (Join-Path $r 'nested\file-link') -Target $script:sentinel | Out-Null
            New-Item -ItemType SymbolicLink -Path (Join-Path $r 'directory-link') -Target $script:outside | Out-Null
            New-Item -ItemType Junction -Path (Join-Path $r 'nested\junction') -Target $script:outside | Out-Null
        }
        default { throw "Unknown fixture type: $Kind" }
    }
    return [pscustomobject]@{ I = $i; R = $r }
}
function Entry-Exists([string]$Path) {
    # Enumerate names rather than resolving targets, including dangling links.
    $parent = Split-Path -LiteralPath $Path
    $name = [IO.Path]::GetFileName($Path)
    return @([IO.Directory]::EnumerateFileSystemEntries($parent) |
        Where-Object { [IO.Path]::GetFileName($_) -ceq $name }).Count -eq 1
}
function Assert-Pair($Pair, [bool]$Exists) {
    Assert-True ((Entry-Exists $Pair.I) -eq $Exists) "Unexpected index state: $($Pair.I)"
    Assert-True ((Entry-Exists $Pair.R) -eq $Exists) "Unexpected payload state: $($Pair.R)"
}
function Assert-Targets {
    Assert-True ([IO.File]::ReadAllText($script:sentinel) -ceq 'untouched') 'File link target was modified'
    Assert-True ([IO.File]::ReadAllText($script:directorySentinel) -ceq 'nested untouched') 'Directory link target was modified'
    Assert-True (-not (Test-Path -LiteralPath (Join-Path $script:outside 'nonexistent.txt'))) 'Dangling target was created'
}
function Invoke-Harness([string]$Root1, [string]$Root2, [int]$Expected, [string[]]$Arguments = @()) {
    & $Harness $Root1 $Root2 @Arguments
    Assert-True ($LASTEXITCODE -eq $Expected) "Harness expected exit $Expected, got $LASTEXITCODE"
}
try {
    New-Dir $base
    $outside = Join-Path $base 'outside'
    New-Dir $outside
    $sentinel = Join-Path $outside 'must-survive.txt'
    [IO.File]::WriteAllText($sentinel, 'untouched')
    New-Dir (Join-Path $outside 'nested')
    $directorySentinel = Join-Path $outside 'nested\must-survive.txt'
    [IO.File]::WriteAllText($directorySentinel, 'nested untouched')
    $root1 = Join-Path $base 'volume1'
    $root2 = Join-Path $base 'volume2'
    $u1 = New-User $root1 'S-1-5-21-100-200-300-1001'
    $u2 = New-User $root1 'S-1-5-21-100-200-300-1002'
    $u3 = New-User $root2 'S-1-5-21-100-200-300-1001'
    $old = @(
        (New-Pair $u1 'OLD001.txt' 61 1),
        (New-Pair $u2 'OLD002' 90 2 directory),
        (New-Pair $u3 'OLD003.bin' 120 2 readonly),
        (New-Pair $u3 'OLD004' 75 2 junction),
        (New-Pair $u3 'OLD005' 75 2 symlink),
        (New-Pair $u1 'OLD006' 75 2 dirsymlink),
        (New-Pair $u2 'OLD007' 75 2 dangling),
        (New-Pair $u3 'OLD008' 75 2 nestedlinks)
    )
    $recent = New-Pair $u1 'NEW001.txt' 59
    $future = New-Pair $u2 'FUT001.txt' -2
    $invalid = New-Pair $u2 'BAD001.txt' 90
    [IO.File]::WriteAllBytes($invalid.I, [byte[]](1,2,3))
    $missing = Join-Path $u1 '$IMIS001.txt'
    Write-Index $missing 90
    $orphan = Join-Path $u3 '$RORP001.txt'
    [IO.File]::WriteAllText($orphan, 'orphan')
    $nonSid = New-User $root2 'not-a-sid'
    $ignored = New-Pair $nonSid 'IGN001.txt' 90

    Invoke-Harness $root1 $root2 1 @('60','--dry-run')
    foreach ($pair in $old + @($recent,$future,$invalid,$ignored)) { Assert-Pair $pair $true }
    Assert-Targets
    Invoke-Harness $root1 $root2 1 @('60','--apply')
    foreach ($pair in $old) { Assert-Pair $pair $false }
    foreach ($pair in @($recent,$future,$invalid,$ignored)) { Assert-Pair $pair $true }
    Assert-True (Test-Path -LiteralPath $missing) 'Unpaired index deleted'
    Assert-True (Test-Path -LiteralPath $orphan) 'Orphan payload deleted'
    Assert-Targets
    Invoke-Harness $root1 $root2 1 @('60','--apply')
    foreach ($pair in @($recent,$future,$invalid,$ignored)) { Assert-Pair $pair $true }

    $root3 = Join-Path $base 'volume3'
    $root4 = Join-Path $base 'volume4'
    New-Dir $root3
    New-Dir $root4
    $externalUser = New-User $outside 'S-1-5-21-100-200-300-1001'
    $external = New-Pair $externalUser 'EXT001.txt' 90
    New-Item -ItemType Junction -Path (Join-Path $root3 '$Recycle.Bin') -Target (Join-Path $outside '$Recycle.Bin') | Out-Null
    Invoke-Harness $root3 $root4 1 @('60','--apply')
    Assert-Pair $external $true

    $u4 = New-User $root4 'S-1-5-21-100-200-300-1004'
    $locked = New-Pair $u4 'LCK001' 90 2 directory
    $other = Join-Path $locked.R 'a.txt'
    [IO.File]::WriteAllText($other, 'must remain')
    $stream = [IO.File]::Open((Join-Path $locked.R 'nested\child.txt'), 'Open', 'Read', 'Read')
    try {
        Invoke-Harness $root4 $root4 1 @('60','--apply')
        Assert-Pair $locked $true
        Assert-True (Test-Path -LiteralPath $other) 'Preflight failure caused partial deletion'
    } finally { $stream.Dispose() }
    Invoke-Harness $root4 $root4 0 @('60','--apply')
    Assert-Pair $locked $false

    $default = New-Pair $u4 'DEF001.txt' 70
    $defaultApply = [IO.File]::ReadAllText($Source).Contains('constexpr bool default_apply = true;')
    Invoke-Harness $root4 $root4 0 @()
    Assert-Pair $default (-not $defaultApply)
    $longRetention = New-Pair $u4 'RET001.txt' 70
    Invoke-Harness $root4 $root4 0 @('90','--apply')
    Assert-Pair $longRetention $true
    Invoke-Harness $root4 $root4 0 @('60','--apply')
    Assert-Pair $longRetention $false
    & $Cleaner --help
    Assert-True ($LASTEXITCODE -eq 0) 'Production CLI help failed'
    & $Cleaner 0 --apply
    Assert-True ($LASTEXITCODE -eq 2) 'Production CLI accepted invalid retention'
    & $Cleaner 60 --dry-run
    Assert-True ($LASTEXITCODE -in 0,1) 'Production volume enumeration failed'
    Assert-Targets
    Write-Host 'Native filesystem integration tests passed.'
} finally {
    if (Test-Path -LiteralPath $base) {
        Remove-Item -LiteralPath $base -Recurse -Force -ErrorAction Stop
    }
}
