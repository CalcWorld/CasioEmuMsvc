@echo off
rem A batch script waits for GUI executables too. User arguments take precedence.
"%~dp0CasioEmuMsvc.exe" %* headless=1
exit /b %errorlevel%
