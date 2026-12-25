@echo off
rem Creates lna-low.zip and lna-high.zip for PCBWay from the same board.
rem The only difference is the band label on the front silkscreen.
setlocal
cd /d "%~dp0"
set "KICAD=C:\Program Files\KiCad\10.0\bin\kicad-cli.exe"
if not exist "%KICAD%" echo KiCad not found: "%KICAD%" & exit /b 1

"%KICAD%" pcb drc --schematic-parity --exit-code-violations -o "%TEMP%\lna-drc.txt" lna.kicad_pcb
if errorlevel 1 echo DRC failed, no files created. See "%TEMP%\lna-drc.txt" & exit /b 1

call :make low "LOW 40-50 MHz" || exit /b 1
call :make high "HIGH 180-200 MHz" || exit /b 1
echo.
echo Created lna-low.zip and lna-high.zip
exit /b 0

:make
set "OUT=%TEMP%\lna-gerber-%1"
if exist "%OUT%" rmdir /s /q "%OUT%"
mkdir "%OUT%" || exit /b 1
"%KICAD%" pcb export gerbers --check-zones --define-var "BAND=%~2" -l F.Cu,In1.Cu,In2.Cu,B.Cu,F.Paste,B.Paste,F.Silkscreen,B.Silkscreen,F.Mask,B.Mask,Edge.Cuts -o "%OUT%" lna.kicad_pcb || exit /b 1
"%KICAD%" pcb export drill --format excellon --excellon-units mm --excellon-separate-th -o "%OUT%" lna.kicad_pcb || exit /b 1
if exist "lna-%1.zip" del "lna-%1.zip"
"%SystemRoot%\System32\tar.exe" -a -c -f "lna-%1.zip" -C "%OUT%" . || exit /b 1
rmdir /s /q "%OUT%"
exit /b 0
