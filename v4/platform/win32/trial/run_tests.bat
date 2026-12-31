@echo off
rem Runs the tests in order and writes everything into result.txt. START_HERE.txt says what should be seen.
rem Works in the cmd.exe of Windows XP too. Where output goes stands in front: "echo 0>> file" would mean handle 0.
setlocal enabledelayedexpansion
cd /d "%~dp0"
if not exist work mkdir work
set RESULT=result.txt
rem All that the client writes stays in this folder.
set TORIRS_PREFS=work\prefs.ini
set TORIRS_PLUGIN_PREFS=work\plugin_prefs.ini
set TORIRS_ACCOUNTS=work\accounts.ini
set TORIRS_V4_RUNS=work/runs

set HAS64=
if "%PROCESSOR_ARCHITECTURE%"=="AMD64" set HAS64=1
if "%PROCESSOR_ARCHITEW6432%"=="AMD64" set HAS64=1

>%RESULT% echo ToriRS v4, trial on Windows
>>%RESULT% ver
>>%RESULT% echo processors: %NUMBER_OF_PROCESSORS%, %PROCESSOR_ARCHITECTURE% %PROCESSOR_ARCHITEW6432%

echo.
echo 1. The machine test. Nothing to do: about 20 seconds.
call :machine_test 32
if defined HAS64 call :machine_test 64

echo.
echo 2. The client without a server. A window opens and closes by itself after 20 seconds.
call :manifest 127.0.0.1 1 1
call :client 32 "without a server" soft --seconds 20
if defined HAS64 call :client 64 "without a server" soft --seconds 20

set SERVER=
for /f "usebackq eol=; tokens=1-3" %%a in ("server.txt") do (
    set SERVER=%%a
    set GAME_PORT=%%b
    set WEB_PORT=%%c
)
if not defined SERVER (
    echo.
    echo 3. Left out: server.txt names no server.
    >>%RESULT% echo ==== no server was named
    goto :collect
)
echo.
echo 3. The game. Log in, play as START_HERE.txt says, then close the window.
call :manifest %SERVER% %GAME_PORT% %WEB_PORT%
call :client 32 "the game" soft
echo.
echo 4. The same once more, in the revision's low memory mode.
set TORIRS_LOW_MEMORY=1
call :client 32 "the game, low memory mode" soft
set TORIRS_LOW_MEMORY=
echo.
echo 5. The same, drawn by the graphics card with Direct3D 9.
rem Prints how many of the vertices are not as the client before this one made them.
set TORIRS_BAKE_TRACE=1
if defined HAS64 (call :client 64 "the game, Direct3D 9" d3d9) else call :client 32 "the game, Direct3D 9" d3d9
set TORIRS_BAKE_TRACE=

:collect
rem A run that crashed is found by the next one.
call :manifest 127.0.0.1 1 1
>work\last.log 2>&1 torirs4_32.exe --manifest work\289.ini --renderer soft --seconds 2
>>%RESULT% echo ==== crashes
if exist work\runs\died-*.txt (>>%RESULT% 2>nul type work\runs\died-*.txt) else >>%RESULT% echo none
>>%RESULT% echo ==== end
echo.
echo Done. Please send back the file result.txt from this folder, and nothing else.
pause
goto :eof

:machine_test
>>%RESULT% echo ==== machine_test_%1.exe
>work\machine_test.log 2>&1 machine_test_%1.exe
set CODE=%ERRORLEVEL%
>>%RESULT% type work\machine_test.log
>>%RESULT% echo exit code %CODE%
if "%CODE%"=="0" (echo    %1-bit: passed) else echo    %1-bit: something failed, it is in result.txt
goto :eof

rem :client BITS "WHAT" RENDERER [arguments]
:client
>>%RESULT% echo ==== torirs4_%1.exe, %~2
>work\client.log 2>&1 torirs4_%1.exe --manifest work\289.ini --renderer %3 --show %4 %5
set CODE=%ERRORLEVEL%
rem What was said in the chat stays here.
>>%RESULT% findstr /v /b "message_game:" work\client.log
>>%RESULT% echo exit code %CODE%
goto :eof

rem :manifest ADDRESS GAME_PORT WEB_PORT
:manifest
>work\289.ini type nul
for /f "usebackq delims=" %%l in ("manifests\289_template.ini") do (
    set "LINE=%%l"
    set "LINE=!LINE:@SERVER@=%1!"
    set "LINE=!LINE:@GAME_PORT@=%2!"
    set "LINE=!LINE:@WEB_PORT@=%3!"
    >>work\289.ini echo !LINE!
)
goto :eof
