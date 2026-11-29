@echo off
rem sturmovik test VM autorun: runs RUN.BAT from the test drive, then powers off.
rem Installed as C:\STURM\AUTORUN.BAT, started from HKLM\...\Run at every logon.
C:
cd \STURM
if exist C:\STURM\SD.BAT del C:\STURM\SD.BAT
start /w C:\STURM\FINDRUN.EXE
set SD=
if exist C:\STURM\SD.BAT call C:\STURM\SD.BAT
if "%SD%"=="" goto none
if exist %SD%:\NORUN.TXT goto none
echo @@STURM start drive %SD%> COM1
%SD%:
cd \
call %SD%:\RUN.BAT
C:
cd \
echo @@STURM done> COM1
if exist %SD%:\NOSHUT.TXT goto end
C:\STURM\W98SHUT.EXE
goto end
:none
echo @@STURM idle (no RUN.BAT)> COM1
:end
cls
exit
