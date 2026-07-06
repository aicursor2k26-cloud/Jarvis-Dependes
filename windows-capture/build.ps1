# Собирает capture_test.exe напрямую через cl.exe (Visual Studio 2022 Community),
# без CMake - находит vcvars64.bat и вызывает компилятор из-под него.

$vcvars = "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat"
if (-not (Test-Path $vcvars)) {
    Write-Error "vcvars64.bat не найден по пути: $vcvars"
    exit 1
}

$root = $PSScriptRoot
$src = Join-Path $root "src\main.cpp"
$outDir = Join-Path $root "build"
New-Item -ItemType Directory -Force -Path $outDir | Out-Null

$cmd = "call `"$vcvars`" >nul && cl.exe /nologo /EHsc /std:c++17 /W3 /DUNICODE /D_UNICODE /Fe:`"$outDir\capture_test.exe`" /Fo:`"$outDir\\`" `"$src`""
cmd /c $cmd
