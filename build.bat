@echo off
rem build.bat           -> build\PackfileLoader.asi (32-bit)
rem build.bat selftest  -> also build\selftest.exe (offline checks, usage in tests\selftest.cpp) and what the
rem                        scripts in tests\ need
rem Needs Visual Studio 2022 or its Build Tools with the C++ x86 tools.
setlocal
cd /d "%~dp0"
call :vcvars || exit /b 1
if not exist build mkdir build
cl.exe /nologo /LD /O2 /EHsc /MT /D_CRT_SECURE_NO_WARNINGS /std:c++latest /I third_party\safetyhook_zydis ^
  /Fobuild\ /Fe:build\PackfileLoader.dll ^
  src\srtt_packfile_loader.cpp src\vpp.cpp src\inflate.cpp src\xtbl_merge.cpp src\asm_merge.cpp src\asm_xml.cpp ^
  src\bnk_merge.cpp src\media_merge.cpp src\peg_merge.cpp src\comp_merge.cpp src\strings_merge.cpp src\str2_merge.cpp ^
  src\deflate.cpp src\merge_cache.cpp src\report.cpp src\content.cpp src\mod_files.cpp src\mod_anims.cpp src\mod_sims.cpp src\crushers.cpp src\added_names.cpp src\needs.cpp ^
  third_party\safetyhook_zydis\safetyhook.cpp third_party\safetyhook_zydis\Zydis.c /link /MACHINE:X86 || exit /b 1
copy /y build\PackfileLoader.dll build\PackfileLoader.asi >nul
echo built build\PackfileLoader.asi
if /i not "%~1"=="selftest" exit /b 0
cl.exe /nologo /O2 /EHsc /MT /D_CRT_SECURE_NO_WARNINGS /std:c++latest /I src /Fobuild\ /Fe:build\selftest.exe ^
  tests\selftest.cpp src\vpp.cpp src\inflate.cpp src\xtbl_merge.cpp src\asm_merge.cpp src\asm_xml.cpp ^
  src\bnk_merge.cpp src\media_merge.cpp src\merge_cache.cpp src\peg_merge.cpp src\comp_merge.cpp src\strings_merge.cpp ^
  src\str2_merge.cpp src\deflate.cpp || exit /b 1
cl.exe /nologo /LD /O2 /EHsc /MT /D_CRT_SECURE_NO_WARNINGS /Fobuild\ /Fe:build\boot_files.dll tests\boot_files.cpp ^
  /link /MACHINE:X86 || exit /b 1
if not exist build\offline mkdir build\offline
cl.exe /nologo /O2 /EHsc /MT /D_CRT_SECURE_NO_WARNINGS /Fobuild\ /Fe:build\offline\runner.exe tests\runner.cpp || exit /b 1
cl.exe /nologo /LD /O2 /EHsc /MT /D_CRT_SECURE_NO_WARNINGS /Fobuild\ /Fe:build\offline\LimitAdjuster.asi tests\fake_adjuster.cpp ^
  /link /MACHINE:X86 || exit /b 1
cl.exe /nologo /O2 /EHsc /MT /D_CRT_SECURE_NO_WARNINGS /std:c++latest /I src /Fobuild\ /Fe:build\media_limit_test.exe ^
  tests\media_limit_test.cpp src\media_merge.cpp src\merge_cache.cpp src\report.cpp src\vpp.cpp src\inflate.cpp || exit /b 1
echo built build\selftest.exe, build\boot_files.dll, build\offline\, build\media_limit_test.exe
exit /b 0

:vcvars
where cl.exe >nul 2>nul && exit /b 0
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
set "VSDIR="
if exist "%VSWHERE%" for /f "usebackq delims=" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSDIR=%%i"
if not defined VSDIR for %%p in ("%ProgramFiles%" "%ProgramFiles(x86)%") do for %%e in (Enterprise Professional Community BuildTools) do (
  if not defined VSDIR if exist "%%~p\Microsoft Visual Studio\2022\%%e\VC\Auxiliary\Build\vcvarsall.bat" set "VSDIR=%%~p\Microsoft Visual Studio\2022\%%e"
)
if not defined VSDIR (
  echo Visual Studio C++ build tools not found.
  exit /b 1
)
call "%VSDIR%\VC\Auxiliary\Build\vcvarsall.bat" x86 >nul
exit /b 0
