param(
    [Parameter(Mandatory = $true)]
    [ValidateSet(30, 60, 90)]
    [int]$Minutes,

    [string]$DatabaseDir
)

$runningServer = Get-Process -Name 'DDNet-Server' -ErrorAction SilentlyContinue
if ($runningServer) {
    throw 'Stop every DDNet-Server process before restoring the database.'
}

if ([string]::IsNullOrWhiteSpace($DatabaseDir)) {
    if ([string]::IsNullOrWhiteSpace($env:APPDATA)) {
        throw 'Pass the DDNet storage path with -DatabaseDir.'
    }
    $DatabaseDir = Join-Path $env:APPDATA 'DDNet'
}

$DatabaseDir = [System.IO.Path]::GetFullPath($DatabaseDir)
$database = Join-Path $DatabaseDir 'braintee_accounts.sqlite3'
$source = Join-Path $DatabaseDir ("braintee_accounts.backup_{0}m.sqlite3" -f $Minutes)
if (-not (Test-Path -LiteralPath $source -PathType Leaf)) {
    throw "Backup does not exist: $source"
}

$timestamp = Get-Date -Format 'yyyyMMdd_HHmmss'
$safetyCopy = Join-Path $DatabaseDir ("braintee_accounts.before_restore_{0}.sqlite3" -f $timestamp)
foreach ($suffix in @('', '-wal', '-shm')) {
    $current = "$database$suffix"
    if (Test-Path -LiteralPath $current -PathType Leaf) {
        Copy-Item -LiteralPath $current -Destination "$safetyCopy$suffix" -Force
    }
}

foreach ($suffix in @('', '-wal', '-shm')) {
    $target = "$database$suffix"
    if (Test-Path -LiteralPath $target) {
        Remove-Item -LiteralPath $target -Force
    }
}
Copy-Item -LiteralPath $source -Destination $database -Force
Write-Host "Restored StealTee database from the ${Minutes}-minute backup."
Write-Host "Previous database safety copy: $safetyCopy"
