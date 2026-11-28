@echo off
setlocal
cd /d "%~dp0"

where cl.exe   >nul 2>nul || (echo cl.exe not found - use the x64 Native Tools prompt & exit /b 1)
where ml64.exe >nul 2>nul || (echo ml64.exe not found & exit /b 1)
where rc.exe   >nul 2>nul || (echo rc.exe not found & exit /b 1)

rem Version resource
rc /nologo /fo endure_and_survive.res endure_and_survive.rc
if errorlevel 1 (echo RC FAILED & exit /b 1)

rem Hook stubs
ml64 /nologo /c /Fo hook_stub_loader.obj hook_stub.asm
if errorlevel 1 (echo ASSEMBLE hook_stub FAILED & exit /b 1)

rem Loader
cl /nologo /LD /O2 /EHsc /W4 /w14459 endure_and_survive.cpp hook_finder.cpp ^
   hook_stub_loader.obj endure_and_survive.res ^
   /link version.lib /OUT:endure_and_survive.asi /MAP:endure_and_survive.map
if errorlevel 1 (echo LOADER BUILD FAILED & exit /b 1)

del /q endure_and_survive.obj hook_finder.obj hook_stub_loader.obj ^
       endure_and_survive.exp endure_and_survive.lib ^
       endure_and_survive.res 2>nul

echo.
echo Built endure_and_survive.asi
exit /b 0
