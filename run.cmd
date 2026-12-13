@echo off
rem run.cmd - derlenmis uygulamayi baslatir: run.cmd [dosya]  ya da  run.cmd --cli <photon_render secenekleri>
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0run.ps1" %*
exit /b %ERRORLEVEL%
