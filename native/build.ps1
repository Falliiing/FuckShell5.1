# FuckShell5.1 原生核心构建脚本（Windows x64，MinGW-w64 g++）
#
# 用法：
#   pwsh -File native\build.ps1
#   pwsh -File native\build.ps1 -Cxx "D:\mingw64\bin\g++.exe"
#
# 产物：native\fuckshell51-core.win32-x64-gnu.node
# 只链接系统 DLL（winhttp / ole32 / oleaut32 / uuid），静态链接 libstdc++ / libgcc / libwinpthread，
# 不依赖 node.lib：N-API 入口在运行时从宿主进程动态解析。

param(
  [string]$Cxx = ''
)

$ErrorActionPreference = 'Stop'
$nativeDir = Split-Path -Parent $MyInvocation.MyCommand.Path
$srcDir = Join-Path $nativeDir 'src'
$includeDir = Join-Path $nativeDir 'include'
$outFile = Join-Path $nativeDir 'fuckshell51-core.win32-x64-gnu.node'

if ($Cxx -eq '') {
  $candidates = @(
    'C:\code_sys_cpp\mingw64\bin\g++.exe',
    'C:\msys64\mingw64\bin\g++.exe',
    'C:\mingw64\bin\g++.exe'
  )
  foreach ($candidate in $candidates) {
    if (Test-Path -LiteralPath $candidate) { $Cxx = $candidate; break }
  }
  if ($Cxx -eq '') {
    $command = Get-Command g++ -ErrorAction SilentlyContinue
    if ($command) { $Cxx = $command.Source }
  }
}
if ($Cxx -eq '' -or -not (Test-Path -LiteralPath $Cxx)) {
  throw '找不到 g++，请用 -Cxx 指定 MinGW-w64 g++.exe 的路径。'
}

$sources = Get-ChildItem -LiteralPath $srcDir -Filter '*.cpp' | Sort-Object Name | ForEach-Object { $_.FullName }
$arguments = @(
  '-std=c++17', '-O2', '-shared', '-static',
  '-D_WIN32_WINNT=0x0601', '-DWIN32_LEAN_AND_MEAN',
  '-finput-charset=UTF-8', '-fexec-charset=UTF-8',
  '-I', $includeDir, '-I', $srcDir
) + $sources + @(
  '-o', $outFile,
  '-lwinhttp', '-lole32', '-loleaut32', '-luuid',
  '-s'
)

Write-Host "C++: $Cxx"
Write-Host "输出: $outFile"
& $Cxx @arguments
if ($LASTEXITCODE -ne 0) { throw "编译失败，退出码 $LASTEXITCODE" }
Write-Host "构建完成: $([math]::Round((Get-Item -LiteralPath $outFile).Length / 1KB, 1)) KB"