$ucrtBin = 'C:\Ruby40-x64\msys64\ucrt64\bin'
$buildDir = 'C:\Users\Hanagawa Lily\Documents\GitHub\Vysorix\build'

# Copy every lib*.dll from UCRT64 — covers all transitive Qt6 dependencies in one pass.
# Also grab zlib1.dll which doesn't start with "lib".
$allDlls = @(Get-ChildItem "$ucrtBin\lib*.dll") + @(Get-Item "$ucrtBin\zlib1.dll" -ErrorAction SilentlyContinue)

$count = 0
foreach ($f in $allDlls) {
    if ($f -ne $null) {
        Copy-Item $f.FullName (Join-Path $buildDir $f.Name) -Force
        Write-Host "OK   $($f.Name)"
        $count++
    }
}
Write-Host ""
Write-Host "Copied $count DLLs to build\"
