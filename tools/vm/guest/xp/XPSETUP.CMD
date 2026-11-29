@echo off
rem First-logon provisioning for the XP test VM (GuiRunOnce from WINNT.SIF).
mkdir C:\STURM
copy /y A:\STURM\*.* C:\STURM\
regedit /s A:\XPTWEAK.REG
powercfg /setactive "Always On"
powercfg /hibernate off
echo @@STURM xpsetup done> COM1
shutdown -s -f -t 10
