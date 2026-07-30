$ErrorActionPreference = 'Stop'
$Root = Split-Path -Parent $MyInvocation.MyCommand.Path
$Build = Join-Path $Root 'build'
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
$CppCompiler = if (Test-Path 'C:\msys64\mingw64\bin\g++.exe') {
    'C:\msys64\mingw64\bin\g++.exe'
} else {
    (Get-Command g++ -ErrorAction Stop).Source
}

& $CMake -S $Root -B $Build -G Ninja `
    "-DCMAKE_C_COMPILER=$($Compiler.Replace('\', '/'))" `
    "-DCMAKE_CXX_COMPILER=$($CppCompiler.Replace('\', '/'))" `
    "-DCMAKE_MAKE_PROGRAM=$($Ninja.Replace('\', '/'))" `
    "-DSNESRECOMP_ROOT=$((Join-Path $Root 'snesrecomp').Replace('\', '/'))" `
    "-DRECOMP_UI_ROOT=$((Join-Path $Root 'recomp-ui').Replace('\', '/'))" `
    -DSNESRECOMP_SDL_BACKEND=SDL2 `
    -DCMAKE_BUILD_TYPE=Release
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
& $CMake --build $Build --config Release --parallel
exit $LASTEXITCODE
