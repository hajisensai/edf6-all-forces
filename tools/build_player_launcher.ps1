[CmdletBinding()]
param([string]$OutputPath)

$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent $PSScriptRoot
if (-not $OutputPath) {
    $OutputPath = Join-Path $repo 'release/EDF6AllForces-Setup.exe'
}
$OutputPath = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($OutputPath)
$framework = Join-Path $env:WINDIR 'Microsoft.NET/Framework64/v4.0.30319'
if (-not (Test-Path -LiteralPath (Join-Path $framework 'csc.exe'))) {
    $framework = Join-Path $env:WINDIR 'Microsoft.NET/Framework/v4.0.30319'
}
$compiler = Join-Path $framework 'csc.exe'
$sources = @(Get-ChildItem -LiteralPath (Join-Path $PSScriptRoot 'player_launcher') -Filter '*.cs' -File |
    Sort-Object Name | Select-Object -ExpandProperty FullName)
if (-not (Test-Path -LiteralPath $compiler) -or -not $sources.Count) {
    throw 'The .NET Framework C# compiler and the player_launcher sources are required.'
}
[IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($OutputPath)) | Out-Null
$references = @(
    'System.dll', 'System.Core.dll', 'System.Drawing.dll', 'System.Windows.Forms.dll',
    'System.Web.Extensions.dll', 'System.IO.Compression.dll', 'System.IO.Compression.FileSystem.dll'
) | ForEach-Object { '/reference:' + (Join-Path $framework $_) }
& $compiler /nologo /target:winexe /platform:anycpu /optimize+ /langversion:5 /codepage:65001 /warnaserror+ "/out:$OutputPath" @references @sources
if ($LASTEXITCODE -ne 0) {
    throw "Player launcher compilation failed (code $LASTEXITCODE)."
}
Write-Output $OutputPath
