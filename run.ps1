# run.ps1 — Derlenmiş uygulamayı kök klasörden başlatır (önce .\setup.cmd).
#   .\run.cmd [model ya da proje]                     masaüstü uygulaması (photon_app.exe)
#   .\run.cmd --cli <photon_render seçenekleri>       arayüzsüz render (photon_render.exe)
$ErrorActionPreference = 'Stop'
$build = Join-Path $PSScriptRoot 'build\fetch-release'
$rest = @($args)
if ($rest.Count -gt 0 -and $rest[0] -eq '--cli') {
    $exe = Join-Path $build 'photon_render.exe'
    $rest = @($rest | Select-Object -Skip 1)
} else {
    $exe = Join-Path $build 'src\app\photon_app.exe'
}
if (-not (Test-Path -LiteralPath $exe)) {
    Write-Host "Bulunamadı: $exe — önce .\setup.cmd çalıştırın." -ForegroundColor Red
    exit 1
}
& $exe @rest
exit $LASTEXITCODE
