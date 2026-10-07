param(
    [string]$CoreRoot = (Join-Path (Split-Path -Parent $PSScriptRoot) 'snesrecomp'),
    [ValidateSet('LLE', 'HLE')][string]$Dsp1Impl = 'LLE'
)

$ErrorActionPreference = 'Stop'
$CMake = if (Test-Path 'C:\msys64\mingw64\bin\cmake.exe') {
    'C:\msys64\mingw64\bin\cmake.exe'
} else {
    (Get-Command cmake -ErrorAction Stop).Source
}
$Ninja = if (Test-Path 'C:\msys64\mingw64\bin\ninja.exe') {
    'C:\msys64\mingw64\bin\ninja.exe'
} else {
    (Get-Command ninja -ErrorAction Stop).Source
}
$Compiler = if (Test-Path 'C:\msys64\mingw64\bin\gcc.exe') {
    'C:\msys64\mingw64\bin\gcc.exe'
} else {
    (Get-Command gcc -ErrorAction Stop).Source
}
$Build = Join-Path $CoreRoot "build\cosim-dsp1-ref-$($Dsp1Impl.ToLowerInvariant())"

& $CMake -S (Join-Path $CoreRoot 'cosim') -B $Build -G Ninja `
    "-DCMAKE_C_COMPILER=$($Compiler.Replace('\', '/'))" `
    "-DCMAKE_MAKE_PROGRAM=$($Ninja.Replace('\', '/'))" `
    -DCMAKE_BUILD_TYPE=RelWithDebInfo `
    -DSNES_COSIM_REF_ONLY=ON `
    "-DSNESRECOMP_DSP1_IMPL=$Dsp1Impl"
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

& $CMake --build $Build --target smw_cosim_ref --parallel
exit $LASTEXITCODE
