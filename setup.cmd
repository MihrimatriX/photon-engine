@echo off
rem setup.cmd - setup.ps1 betigini yurutme ilkesine takilmadan calistirir (temiz kurulum, tek komut).
rem   setup.cmd [-Full] [-NoTests] [-SystemData] [-Clean] [-CleanAll] [-Jobs N]
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0setup.ps1" %*
exit /b %ERRORLEVEL%
