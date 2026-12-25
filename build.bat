@echo off
setlocal
rem ------------------------------------------------------------------
rem  Builds native\capture.dll (32-bit) with MSYS2's mingw32 gcc and,
rem  if NOITA_DIR exists, copies the mod into Noita's mods folder.
rem  Close Noita before running, Windows locks a loaded DLL.
rem ------------------------------------------------------------------
rem  Where Noita is: the NOITA_DIR variable, else the first line of noita_dir.txt next to this file, else Steam's usual place
if not defined NOITA_DIR if exist "%~dp0noita_dir.txt" set /p NOITA_DIR=<"%~dp0noita_dir.txt"
if not defined NOITA_DIR set "NOITA_DIR=%ProgramFiles(x86)%\Steam\steamapps\common\Noita"
set "GCC32=C:\msys64\mingw32\bin"

if not exist "%GCC32%\gcc.exe" goto nogcc
set "PATH=%GCC32%;%PATH%"

cd /d "%~dp0native"
if not exist new mkdir new
gcc -O2 -msse2 -mfpmath=sse -Wall -Wextra -Wno-cast-function-type -shared -static-libgcc -o new\capture.dll src\*.c -lwinmm -lgdi32 -luser32 -lopengl32 -lole32 -lshell32
if errorlevel 1 goto fail
move /y new\capture.dll capture.dll >nul
if errorlevel 1 goto fail
rmdir new
echo.
echo Built capture.dll

if not exist "%~dp0ffmpeg.exe" echo NOTE: ffmpeg.exe is not next to mod.xml yet. Video recording needs it.

if not defined NOITA_DIR goto done
if not exist "%NOITA_DIR%\mods" goto nomods
robocopy "%~dp0." "%NOITA_DIR%\mods\noita_capture" /E /XD out src test docs dist .git /XF .gitignore noita_dir.txt /NFL /NDL /NJH /NJS >nul
if errorlevel 8 goto copyfail
echo Installed to the Noita mods folder.
goto done

:nomods
echo Noita mods folder not found, so nothing was copied.
echo Put the path of your Noita folder into noita_dir.txt, or copy this folder to Noita\mods yourself.
goto done

:copyfail
echo Copy failed. Is Noita still running?
goto done

:nogcc
echo Could not find gcc at %GCC32%
echo Edit GCC32 at the top of build.bat to point at your MSYS2 mingw32\bin folder.
goto done

:fail
echo.
echo BUILD FAILED, see the messages above.

:done
echo.
pause
