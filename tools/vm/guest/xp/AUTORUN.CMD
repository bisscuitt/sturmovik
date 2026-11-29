@echo off
rem sturmovik XP test VM autorun: runs RUN.BAT from the test drive, then powers off.
rem Installed as C:\STURM\AUTORUN.CMD, started from HKLM\...\Run at every logon.
cd /d C:\STURM
if exist C:\STURM\SD.BAT del C:\STURM\SD.BAT
start /w C:\STURM\FINDRUN.EXE
set SD=
if exist C:\STURM\SD.BAT call C:\STURM\SD.BAT
if "%SD%"=="" goto none
rem the test disk may still be settling (PnP / mount manager): wait for it
set N=0
:wait
ping -n 3 127.0.0.1 > nul
if exist %SD%:\RUN.BAT goto ready
set /a N+=1
if %N% GEQ 20 goto none
goto wait
:ready
if exist %SD%:\NORUN.TXT goto none
echo @@STURM start drive %SD%> COM1
cd /d %SD%:\
call %SD%:\RUN.BAT > %SD%:\RUNBAT.LOG 2>&1
cd /d C:\
echo @@STURM done> COM1
if exist %SD%:\NOSHUT.TXT goto end
shutdown -s -f -t 0
goto end
:none
echo @@STURM idle (no RUN.BAT)> COM1
:end
exit
