param([string]$OutputDirectory)
$ErrorActionPreference = 'Stop'
$repo = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '../..'))
$dependency = Join-Path $repo '.deps/capture'
$revision = 'e80316d3d34a17d27574392383c65974f2e38190'
if (-not (Test-Path $dependency)) {
    # Public source dependency, pinned to a reviewed commit, never a moving branch or copied DLL.
    git clone --no-checkout https://github.com/flamoris-jp/flamoris-capture.git $dependency
    if ($LASTEXITCODE) { throw 'Capture source checkout failed' }
}
git -C $dependency checkout --detach $revision
if ($LASTEXITCODE) { throw 'Pinned Capture revision unavailable' }
if (-not $OutputDirectory) { $OutputDirectory = Join-Path $repo 'host/bin/Release/net10.0/editor-capture' }
dotnet publish (Join-Path $repo 'editor-capture/EditorCapture.csproj') -c Release -r win-x64 --self-contained true -o $OutputDirectory
if ($LASTEXITCODE) { throw 'Editor capture helper build failed' }
Copy-Item (Join-Path $dependency 'LICENSE') (Join-Path $OutputDirectory 'Capture-LICENSE.txt')
