@echo off
cd /d "%~dp0"
if exist spinball.sms (
  ggfrontend.exe spinball.sms
) else if exist spinball.gg (
  ggfrontend.exe spinball.gg
) else (
  echo Put your own Sonic Spinball ROM in this folder as spinball.sms ^(Master System^) or spinball.gg ^(Game Gear^).
  pause
)
