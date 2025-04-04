@echo off
set RED_LIBS=user32.lib gdi32.lib
if not exist bin mkdir bin || exit /b -1
cl /Os src\jumbo.c /Febin\red.exe %RED_LIBS% /link /SUBSYSTEM:CONSOLE || exit /b -1
del *.obj
bin\red.exe %*