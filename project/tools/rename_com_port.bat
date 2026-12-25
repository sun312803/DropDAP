@echo off
rem Double-click: asks for administrator rights, then renames the DropDAP COM port.
powershell -NoProfile -Command "Start-Process powershell -Verb RunAs -ArgumentList '-NoProfile -ExecutionPolicy Bypass -File ""%~dp0rename_com_port.ps1""; pause'"
