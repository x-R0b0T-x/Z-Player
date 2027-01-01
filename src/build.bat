@echo off
setlocal
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" || exit /b 1
set "SRC=%~dp0"
set "OBJDIR=%TEMP%\zplayer_app_obj"
if not exist "%OBJDIR%" mkdir "%OBJDIR%"
if not exist "%~dp0dist" mkdir "%~dp0dist"

rc /nologo /fo "%OBJDIR%\ZPlayer.res" "%SRC%ZPlayer.rc" || exit /b 1

cl /nologo /O2 /GL /Gy /Gw /GF /DNDEBUG /MT /W3 /I"%SRC%lzma" /c ^
    "%SRC%lzma\LzmaDec.c" "%SRC%lzma\Lzma2Dec.c" "%SRC%lzma\Bra86.c" ^
    /Fo:"%OBJDIR%\\" || exit /b 1

cl /nologo /O2 /GL /Gy /Gw /GF /DNDEBUG /std:c++20 /EHsc /MT /W4 /utf-8 ^
    /DUNICODE /D_UNICODE /DWIN32_LEAN_AND_MEAN /DNOMINMAX ^
    /I"%SRC%ffmpeg_sdk\include" /I"%SRC%lzma" ^
    "%SRC%main.cpp" "%SRC%Settings.cpp" "%SRC%Favorites.cpp" "%SRC%Subtitles.cpp" "%SRC%FileAssoc.cpp" ^
    "%SRC%CodecRuntime.cpp" "%SRC%YtDlpRuntime.cpp" "%SRC%AudioTimeStretch.cpp" "%SRC%RadioArt.cpp" "%SRC%Chapters.cpp" "%SRC%InterpolationManager.cpp" ^
    "%SRC%RifeEngine.cpp" "%SRC%GpuEngine.cpp" "%SRC%MediaEngine.cpp" "%SRC%MainWindow.cpp" ^
    "%OBJDIR%\LzmaDec.obj" "%OBJDIR%\Lzma2Dec.obj" "%OBJDIR%\Bra86.obj" ^
    "%OBJDIR%\ZPlayer.res" ^
    /Fe:"%~dp0dist\Z-Player.exe" ^
    /Fo:"%OBJDIR%\\" ^
    /link /SUBSYSTEM:WINDOWS /LTCG /OPT:REF /OPT:ICF=5 /INCREMENTAL:NO /DEBUG:NONE ^
    d3d11.lib dxgi.lib d2d1.lib dwrite.lib dwmapi.lib mfplat.lib mfreadwrite.lib mfuuid.lib ^
    ole32.lib comdlg32.lib shell32.lib user32.lib gdi32.lib avrt.lib winmm.lib windowscodecs.lib ^
    advapi32.lib winhttp.lib bcrypt.lib
exit /b %ERRORLEVEL%
