@echo off

pushd ..
vendor\bin\premake\premake5.exe vs2026
vendor\bin\premake\premake5.exe --file=plugins\premake5.lua vs2026
popd
pause
