param([string]$Compiler = 'C:\Program Files\Windhawk\Compiler\bin\clang++.exe')
$ErrorActionPreference = 'Stop'
if (-not (Test-Path -LiteralPath $Compiler)) { throw 'Pass the path to an x64 LLVM/MinGW clang++ compiler with -Compiler.' }
$out = Join-Path $PSScriptRoot 'build\LoopShelf.vst3\Contents\x86_64-win'
New-Item -ItemType Directory -Force -Path $out | Out-Null
$vendor = Join-Path $PSScriptRoot 'vendor'
$source = Join-Path $PSScriptRoot 'src\plugin.cpp'
$library = Join-Path $PSScriptRoot 'src\library.cpp'
$ui = Join-Path $PSScriptRoot 'src\library_ui.cpp'
& $Compiler '--target=x86_64-w64-windows-gnu' '-O2' '-std=c++17' '-fms-extensions' '-Wno-pragma-pack' '-DUNICODE' '-D_UNICODE' "-I$vendor" "-I$vendor\webview2" '-shared' $source $library $ui '-o' (Join-Path $out 'LoopShelf.vst3') '-static' '-lole32' '-loleaut32' '-luuid' '-lcomdlg32' '-lcomctl32' '-lshell32' '-lwinmm' '-luser32' '-lgdi32' '-luxtheme' '-lwinhttp'
if ($LASTEXITCODE -ne 0) { throw "Compilation failed with exit code $LASTEXITCODE" }
Copy-Item -LiteralPath (Join-Path $vendor 'WebView2Loader.dll') -Destination $out
Write-Output "Built $(Join-Path $PSScriptRoot 'build\LoopShelf.vst3')"
