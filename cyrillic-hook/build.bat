@echo off
call "D:\Progs\Visual Studio\VC\Auxiliary\Build\vcvars64.bat"
cl /nologo /std:c++20 /utf-8 /O2 /MT /LD /EHsc /W4 xinput9_1_0.cpp user32.lib gdi32.lib /link /DEF:xinput9_1_0.def /OUT:XINPUT9_1_0.dll
