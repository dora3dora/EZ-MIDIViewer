<#
  build.ps1 - configures and builds the CLAP plug-in, the test host and the tests.

  usage:
    .\build.ps1                  configure + build (Release)
    .\build.ps1 -Config Debug
    .\build.ps1 -Test            build then run tmselftest
    .\build.ps1 -Harness         build then drive the plug-in with the self made CLAP host
    .\build.ps1 -Install         copy ez_midiviewer.clap to the CLAP search folder
#>
param(
   [string]$Config = 'Release',
   [switch]$Test,
   [switch]$Harness,
   [switch]$Install,
   [switch]$Clean
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $MyInvocation.MyCommand.Path
Set-Location $root

# ---- locate the Visual Studio tool chain -----------------------------------
function Find-CMakeTool([string]$vs, [string]$name) {
   $base = Join-Path $vs 'Common7\IDE\CommonExtensions\Microsoft\CMake'
   $hit  = Get-ChildItem -Path $base -Recurse -Filter "$name.exe" -ErrorAction SilentlyContinue |
           Select-Object -First 1
   if ($hit) { return $hit.FullName }
   $cmd = Get-Command $name -ErrorAction SilentlyContinue
   if ($cmd) { return $cmd.Source }
   return $null
}

$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
$vs = $null
if (Test-Path $vswhere) {
   $vs = & $vswhere -all -prerelease -products * `
         -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 `
         -property installationPath | Select-Object -First 1
}
if (-not $vs) {
   foreach ($c in @('C:\Program Files\Microsoft Visual Studio\18\Insiders',
                    'C:\Program Files\Microsoft Visual Studio\2022\Community',
                    'C:\Program Files\Microsoft Visual Studio\2022\Professional',
                    'C:\Program Files\Microsoft Visual Studio\2022\Enterprise')) {
      if (Test-Path (Join-Path $c 'VC\Auxiliary\Build\vcvars64.bat')) { $vs = $c; break }
   }
}
if (-not $vs) { throw 'no Visual Studio with the VC tools was found' }

$vcvars = Join-Path $vs 'VC\Auxiliary\Build\vcvars64.bat'
$cmake  = Find-CMakeTool $vs 'cmake'
$ninja  = Find-CMakeTool $vs 'ninja'
if (-not $cmake) { throw 'cmake.exe not found' }
if (-not $ninja) { throw 'ninja.exe not found' }

Write-Host "Visual Studio : $vs"
Write-Host "cmake         : $cmake"
Write-Host "ninja         : $ninja"
Write-Host "build type    : $Config"

$build = Join-Path $root 'build'
if ($Clean -and (Test-Path $build)) { Remove-Item -Recurse -Force $build }

# ---- configure + build through vcvars64.bat --------------------------------
$conf = '"' + $cmake + '" -S "' + $root + '" -B "' + $build + '" -G Ninja' +
        ' -DCMAKE_BUILD_TYPE=' + $Config + ' -DCMAKE_MAKE_PROGRAM="' + $ninja + '"'
$comp = '"' + $cmake + '" --build "' + $build + '"'
$line = '"' + $vcvars + '" >nul && ' + $conf + ' && ' + $comp

cmd.exe /c $line
if ($LASTEXITCODE -ne 0) { throw "build failed ($LASTEXITCODE)" }

$bin = Join-Path $build 'bin'
Get-ChildItem $bin | Format-Table Name, Length -AutoSize

# ---- tests -----------------------------------------------------------------
if ($Test) {
   $self = Join-Path $bin 'tmselftest.exe'
   & $self (Join-Path $root 'mididata')
   if ($LASTEXITCODE -ne 0) { throw "tmselftest failed ($LASTEXITCODE)" }
}

# ---- the self made CLAP host ------------------------------------------------
if ($Harness) {
   $hostExe = Join-Path $bin 'tmharness.exe'
   $clapExe = Join-Path $bin 'ez_midiviewer.clap'
   if (-not (Test-Path $hostExe) -or -not (Test-Path $clapExe)) {
      throw 'tmharness.exe / ez_midiviewer.clap were not built (CMake skipped the plug-in?)'
   }
   & $hostExe --mididata (Join-Path $root 'mididata') $clapExe
   if ($LASTEXITCODE -ne 0) { throw "tmharness failed ($LASTEXITCODE)" }
}

# ---- install ---------------------------------------------------------------
if ($Install) {
   $target = Join-Path $env:LOCALAPPDATA 'Programs\Common\CLAP'
   New-Item -ItemType Directory -Force -Path $target | Out-Null
   Copy-Item -Force (Join-Path $bin 'ez_midiviewer.clap') $target
   Write-Host "installed: $(Join-Path $target 'ez_midiviewer.clap')"
}
