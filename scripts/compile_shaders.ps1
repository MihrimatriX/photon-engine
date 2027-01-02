# compile_shaders.ps1 — compile_shaders.sh'nin Windows karşılığı: GLSL yol izleyici çekirdeklerini gömülü
# C++ SPIR-V başlıklarına derler. Üretilen başlıklar git'te izlenir; motoru derlemek için bu betik
# gerekmez, yalnız src\engine\shaders altındaki GLSL değişince çalıştırılır.
# glslang PATH'te ya da VULKAN_SDK'da yoksa sabit sürümü third_party\tools\glslang altına iner.
#   powershell -ExecutionPolicy Bypass -File scripts\compile_shaders.ps1
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path -LiteralPath (Join-Path $PSScriptRoot '..')).Path
$shaders = Join-Path $root 'src\engine\shaders'

$version = '16.7.0'
$glslang = $null
foreach ($n in 'glslangValidator', 'glslang') {
    $c = Get-Command $n -ErrorAction SilentlyContinue
    if ($c) { $glslang = $c.Source; break }
    if ($env:VULKAN_SDK -and (Test-Path (Join-Path $env:VULKAN_SDK "Bin\$n.exe"))) {
        $glslang = Join-Path $env:VULKAN_SDK "Bin\$n.exe"; break
    }
}
if (-not $glslang) {
    $dest = Join-Path $root 'third_party\tools\glslang'
    $find = { Get-ChildItem $dest -Recurse -File -ErrorAction SilentlyContinue |
        Where-Object { $_.Name -in 'glslang.exe', 'glslangValidator.exe' } | Select-Object -First 1 }
    $exe = & $find
    if (-not $exe) {
        $url = "https://github.com/KhronosGroup/glslang/releases/download/$version/glslang-$version-windows-x86_64-release.zip"
        Write-Host "glslang indiriliyor: $url"
        New-Item -ItemType Directory -Force -Path $dest | Out-Null
        $zip = Join-Path $dest 'glslang.zip'
        $ProgressPreference = 'SilentlyContinue'
        Invoke-WebRequest -Uri $url -OutFile $zip
        Expand-Archive -Path $zip -DestinationPath $dest -Force
        Remove-Item -Force $zip
        $exe = & $find
    }
    if (-not $exe) { throw 'glslang bulunamadı' }
    $glslang = $exe.FullName
}
Write-Host "glslang: $glslang"

# Çıktı biçimi compile_shaders.sh ile aynıdır (UTF-8, LF, satırda 8 sözcük).
Add-Type -TypeDefinition @'
using System; using System.Globalization; using System.IO; using System.Text;
public static class PhotonSpv {
    public static void Append(StringBuilder sb, string spv, string name) {
        byte[] d = File.ReadAllBytes(spv);
        if (d.Length == 0 || d.Length % 4 != 0) throw new Exception("SPIR-V boyutu: " + d.Length);
        sb.Append("inline constexpr uint32_t ").Append(name).Append("[] = {\n");
        int n = d.Length / 4;
        for (int i = 0; i < n; i += 8) {
            sb.Append("    ");
            for (int k = i; k < Math.Min(i + 8, n); ++k) {
                if (k > i) sb.Append(", ");
                sb.Append("0x").Append(BitConverter.ToUInt32(d, k * 4).ToString("x8", CultureInfo.InvariantCulture)).Append('u');
            }
            sb.Append(",\n");
        }
        sb.Append("};\ninline constexpr size_t ").Append(name).Append("Size = sizeof(").Append(name).Append(");\n\n");
    }
}
'@

$tmp = Join-Path ([IO.Path]::GetTempPath()) ("photon-spv-" + [Guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Force -Path $tmp | Out-Null
try {
    function Build-Header([string]$outName, [object[]]$modules) {
        $sb = New-Object System.Text.StringBuilder
        [void]$sb.Append("// Otomatik üretildi (scripts/compile_shaders.sh) — elle düzenlemeyin.`n")
        [void]$sb.Append("#pragma once`n#include <cstdint>`n#include <cstddef>`n`nnamespace photon::shaders {`n`n")
        foreach ($m in $modules) {
            Write-Host "  $($m.Src) $($m.Defs -join ' ') -> $outName ($($m.Var))"
            $spv = Join-Path $tmp "$($m.Var).spv"
            $log = & $glslang -V --target-env $m.Env @($m.Defs) "-I$shaders" (Join-Path $shaders $m.Src) -o $spv
            if ($LASTEXITCODE -ne 0) { $log | Write-Host; throw "$($m.Src) derlenemedi" }
            [PhotonSpv]::Append($sb, $spv, $m.Var)
        }
        [void]$sb.Append("} // namespace photon::shaders`n")
        [IO.File]::WriteAllText((Join-Path $shaders $outName), $sb.ToString(), (New-Object Text.UTF8Encoding $false))
    }
    $rq = '-DPHOTON_USE_RAY_QUERY'
    Build-Header 'pathtracer_spv.h' @(@{ Src = 'pathtracer.comp'; Env = 'vulkan1.1'; Defs = @(); Var = 'kPathTracerComputeSpv' })
    Build-Header 'pathtracer_rt_spv.h' @(@{ Src = 'pathtracer.comp'; Env = 'vulkan1.2'; Defs = @($rq); Var = 'kPathTracerRayQuerySpv' })
    Build-Header 'caustics_spv.h' @(
        @{ Src = 'caustics.comp'; Env = 'vulkan1.1'; Defs = @(); Var = 'kCausticsSpv' },
        @{ Src = 'caustics.comp'; Env = 'vulkan1.2'; Defs = @($rq); Var = 'kCausticsRtSpv' })
    $wf = 'wf_pathtracer.comp'
    Build-Header 'pathtracer_wf_spv.h' @(
        @{ Src = $wf; Env = 'vulkan1.1'; Defs = @('-DWF_STAGE=0'); Var = 'kWfGenSpv' },
        @{ Src = $wf; Env = 'vulkan1.1'; Defs = @('-DWF_STAGE=1'); Var = 'kWfIntersectSpv' },
        @{ Src = $wf; Env = 'vulkan1.1'; Defs = @('-DWF_STAGE=2'); Var = 'kWfShadeSpv' },
        @{ Src = $wf; Env = 'vulkan1.1'; Defs = @('-DWF_STAGE=3'); Var = 'kWfShadowSpv' },
        @{ Src = $wf; Env = 'vulkan1.2'; Defs = @('-DWF_STAGE=1', $rq); Var = 'kWfIntersectRtSpv' },
        @{ Src = $wf; Env = 'vulkan1.2'; Defs = @('-DWF_STAGE=2', $rq); Var = 'kWfShadeRtSpv' },
        @{ Src = $wf; Env = 'vulkan1.2'; Defs = @('-DWF_STAGE=3', $rq); Var = 'kWfShadowRtSpv' })
} finally {
    Remove-Item -Recurse -Force $tmp
}
Write-Host 'Tamamlandı.'
