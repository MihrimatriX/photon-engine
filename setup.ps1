# setup.ps1 — Temiz kurulum (Windows): tek komutla bağımlılıkları indirir, derler, testleri çalıştırır.
# Her şey bu klasörün içinde kalır: hazır paketler ve kaynaktan derlenenler third_party\ altına,
# derleme build\ altına, uygulamanın kullanıcı verisi (ayarlar, önbellek) photon-data\ altına.
# Dışarıdan gereken yalnız Visual Studio 2022 ya da sonrası (C++ masaüstü iş yükü) ve Git'tir; CMake
# ve Ninja Visual Studio ile gelir, bulunamazlarsa taşınabilir sürümleri third_party\tools altına iner.
# Betik sistem geneline hiçbir şey kurmaz, vcpkg gerektirmez.
#
#   .\setup.cmd                  # Embree + OIDN, derle, test et
#   .\setup.cmd -Full            # + OpenUSD/MaterialX/Hydra, OpenColorIO, OpenVDB, Open CASCADE (uzun, bir kez)
#   .\setup.cmd -NoTests         # testleri atla
#   .\setup.cmd -SystemData      # kullanıcı verisi %APPDATA%\PhotonEngine'de kalsın
#   .\setup.cmd -Clean           # build\ silinip baştan derlenir (-CleanAll: third_party\ da)
#   .\setup.cmd -Jobs 8          # paralel derleme işi sayısı
# Sonra: .\run.cmd  (masaüstü uygulaması)    .\run.cmd --cli sahne.photon --out render.png
# (setup.cmd bu betiği yürütme ilkesine takılmadan çalıştırır; doğrudan da çağrılabilir:
#  powershell -ExecutionPolicy Bypass -File setup.ps1)
param(
    [switch]$Full,
    [switch]$NoTests,
    [switch]$SystemData,
    [switch]$Clean,
    [switch]$CleanAll,
    [int]$Jobs = [Environment]::ProcessorCount
)

$ErrorActionPreference = 'Stop'
$root = $PSScriptRoot
Set-Location -LiteralPath $root

function Step($text) { Write-Host ''; Write-Host "==> $text" -ForegroundColor Cyan }
function Fail($text) { Write-Host "Hata: $text" -ForegroundColor Red; exit 1 }
function Invoke-Checked($what, [scriptblock]$block) {
    & $block
    if ($LASTEXITCODE -ne 0) { Fail "$what başarısız (çıkış kodu $LASTEXITCODE)" }
}

# ── 1. MSVC ortamı ve araçlar ────────────────────────────────────────────────────────────────
Step 'Araçlar denetleniyor'
if (-not (Get-Command cl -ErrorAction SilentlyContinue)) {
    $vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
    if (-not (Test-Path -LiteralPath $vswhere)) {
        Fail 'Visual Studio bulunamadı. Visual Studio 2022 (ya da Build Tools) "C++ ile masaüstü geliştirme" iş yüküyle kurulmalı.'
    }
    $vs = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
    if ($vs -is [array]) { $vs = $vs[0] }
    if (-not $vs) { Fail 'MSVC araç takımı bulunamadı (Visual Studio Installer → "C++ ile masaüstü geliştirme").' }
    Import-Module (Join-Path $vs 'Common7\Tools\Microsoft.VisualStudio.DevShell.dll')
    Enter-VsDevShell -VsInstallPath $vs -SkipAutomaticLocation -DevCmdArguments '-arch=x64 -host_arch=x64' | Out-Null
    Set-Location -LiteralPath $root
}
if (-not (Get-Command cl -ErrorAction SilentlyContinue)) { Fail 'MSVC derleyicisi (cl) ortamda yok.' }
if (-not (Get-Command git -ErrorAction SilentlyContinue)) { Fail 'Git bulunamadı (https://git-scm.com). Bağımlılıkların sabit sürümleri Git ile indirilir.' }

# CMake ve Ninja: Visual Studio ile gelir; yoksa taşınabilir sürümleri kök klasörün içine iner.
$tools = Join-Path $root 'third_party\tools'
function Get-PortableTool($name, $url, $exeRelative) {
    $dest = Join-Path $tools $name
    $exe = Join-Path $dest $exeRelative
    if (-not (Test-Path -LiteralPath $exe)) {
        Write-Host "$name bulunamadı; taşınabilir sürümü indiriliyor: $url"
        New-Item -ItemType Directory -Force -Path $dest | Out-Null
        $zip = Join-Path $tools "$name.zip"
        Invoke-WebRequest -Uri $url -OutFile $zip
        Expand-Archive -Path $zip -DestinationPath $dest -Force
        Remove-Item -Force $zip
    }
    $env:PATH = (Split-Path -Parent $exe) + ';' + $env:PATH
}
$cmakeOk = $false
if (Get-Command cmake -ErrorAction SilentlyContinue) {
    # "cmake version 3.31.6-msvc6" gibi son ekler olabilir: yalnız baştaki sayı üçlüsü alınır.
    if ((cmake --version | Select-Object -First 1) -match '(\d+\.\d+(\.\d+)?)') {
        $cmakeOk = [version]$Matches[1] -ge [version]'3.21'
    }
}
if (-not $cmakeOk) {
    Get-PortableTool 'cmake' 'https://github.com/Kitware/CMake/releases/download/v3.31.6/cmake-3.31.6-windows-x86_64.zip' 'cmake-3.31.6-windows-x86_64\bin\cmake.exe'
}
if (-not (Get-Command ninja -ErrorAction SilentlyContinue)) {
    Get-PortableTool 'ninja' 'https://github.com/ninja-build/ninja/releases/download/v1.12.1/ninja-win.zip' 'ninja.exe'
}
Write-Host ((cmake --version | Select-Object -First 1) + ', Ninja ' + (ninja --version) + ", $Jobs iş")

# ── 2. Temizlik ──────────────────────────────────────────────────────────────────────────────
if ($Clean -or $CleanAll) {
    Step 'build\ siliniyor'
    if (Test-Path build) { Remove-Item -Recurse -Force build }
    if ($CleanAll) {
        Step 'third_party\ siliniyor'
        if (Test-Path third_party) { Remove-Item -Recurse -Force third_party }
    }
}

# ── 3. Bağımlılıklar (third_party\) ──────────────────────────────────────────────────────────
Step 'Embree ve Open Image Denoise (hazır paketler → third_party\)'
& (Join-Path $root 'scripts\fetch_deps.ps1')

if ($Full) {
    # Kaynaktan derlenenlerin ara dosyaları: OpenUSD'nin nesne yolları uzundur (Windows MAX_PATH),
    # bu yüzden kök klasörün yolu kısaysa build\deps altında, değilse sürücü kökünde kısa adlı geçici
    # bir klasörde derlenir ve o klasör iş bitince silinir. Kurulan kitaplıklar her durumda third_party\'dedir.
    $inside = $root.Length -le 24
    function Build-Dep($title, $script, $short) {
        Step $title
        $work = if ($inside) { Join-Path $root "build\deps\$short" } else { Join-Path $env:SystemDrive "pe-$short" }
        & (Join-Path $root "scripts\$script") -Work $work -Jobs $Jobs   # kitaplık zaten varsa betik kendisi atlar
        if ($LASTEXITCODE -ne 0) { Fail "$script başarısız" }
        if (-not $inside -and (Test-Path -LiteralPath $work)) { Remove-Item -Recurse -Force $work }
    }
    Build-Dep 'OpenUSD + MaterialX + OpenSubdiv + oneTBB (kaynaktan; uzun sürer, bir kez)' 'build_usd.ps1' 'usd'
    Build-Dep 'OpenColorIO (kaynaktan)' 'build_ocio.ps1' 'ocio'
    Build-Dep 'OpenVDB (kaynaktan)' 'build_openvdb.ps1' 'vdb'
    Build-Dep 'Open CASCADE (kaynaktan)' 'build_occt.ps1' 'occ'
}

# ── 4. Yapılandır ve derle (build\fetch-release) ─────────────────────────────────────────────
Step 'Yapılandırılıyor (diğer bağımlılıklar sabit sürümlerle build\ altına iner)'
New-Item -ItemType Directory -Force -Path (Join-Path $root 'build') | Out-Null
$cfgLog = Join-Path $root 'build\setup-configure.log'
# Çıktı cmd üzerinden dosyaya yönlendirilir: Windows PowerShell 5.1, yerel bir programın stderr'ini
# kendisi yönlendirince (ErrorActionPreference = Stop iken) CMake'in sıradan bir uyarısını hata sayar.
cmd /c "cmake --preset fetch-release > `"$cfgLog`" 2>&1"
if ($LASTEXITCODE -ne 0) {
    Get-Content $cfgLog -Tail 30
    Fail 'yapılandırma başarısız (ayrıntı: build\setup-configure.log)'
}
Select-String -Path $cfgLog -Pattern ': found|not found|disabled' | ForEach-Object { '  ' + ($_.Line -replace '^-- ', '') }

Step 'Derleniyor'
Invoke-Checked 'Derleme' { cmake --build --preset fetch-release -j $Jobs }

# ── 5. Kullanıcı verisi: taşınabilir klasör ──────────────────────────────────────────────────
if (-not $SystemData) { New-Item -ItemType Directory -Force -Path (Join-Path $root 'photon-data') | Out-Null }

# ── 6. Testler ───────────────────────────────────────────────────────────────────────────────
if (-not $NoTests) {
    Step 'Testler'
    Invoke-Checked 'Testler' { ctest --preset fetch-release --output-on-failure --timeout 900 }
}

# ── 7. Özet ──────────────────────────────────────────────────────────────────────────────────
Step 'Kurulum tamam'
function Have($dir) { if (Test-Path (Join-Path $root "third_party\$dir")) { 'var' } else { 'yok (.\setup.cmd -Full)' } }
$dataDir = if (Test-Path (Join-Path $root 'photon-data')) { 'photon-data\ (taşınabilir)' } else { '%APPDATA%\PhotonEngine' }
Write-Host "  Kök klasör         : $root"
Write-Host '  Embree, OIDN       : third_party\embree, third_party\oidn'
Write-Host "  OpenUSD + MaterialX: $(Have 'usd')"
Write-Host "  OpenColorIO        : $(Have 'ocio')"
Write-Host "  OpenVDB            : $(Have 'openvdb')"
Write-Host "  Open CASCADE (CAD) : $(Have 'occt')"
Write-Host "  Kullanıcı verisi   : $dataDir"
Write-Host ''
Write-Host '  Masaüstü uygulaması: .\run.cmd'
Write-Host '  Komut satırı       : .\run.cmd --cli bench\scenes\showcase.photon --res 1280x720 --spp 64 --out render.png'
Write-Host '  Her şeyi kaldırmak : bu klasörü silmek yeterlidir (sistemde başka iz kalmaz).'
