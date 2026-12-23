@echo off
rem Tick on Windows XP in a virtual machine that is thrown back afterwards; started from the CD by tick-xp.sh.
if exist C:\tickw goto end
mkdir C:\tickw
copy D:\*.exe C:\tickw >nul
cd /d C:\tickw
set H=10.0.2.2
nput %H% 5899 hello
ver > ver.txt
nput %H% 5899 ver.txt ver.txt
call :socket sock1 std
call :socket sock2 raw
rem what Windows does with an OVERLAPPED it ignores: without Tick, then with it; both must be the same
mkdir C:\sockets
fakesocket.exe 5811 plain %H%
move C:\sockets\fields-5811-32.txt C:\sockets\ref.txt > nul
call :socket sock3 plain
nput %H% 5899 fields-ref.txt C:\sockets\ref.txt
nput %H% 5899 fields-tick.txt C:\sockets\fields-5811-32.txt
start DemoInstrument.exe
call :pause 3
start Tick.exe /run C:\tickw\DemoMeter.exe /connect /gain4
call :pause 14
call :finish demonet
start MeterCom.exe /com1 /connect /gain4
call :pause 4
start Tick.exe /start
call :pause 16
call :finish democom
call :pause 2
tasklist > tasks.txt
nput %H% 5899 tasks.txt tasks.txt
nput %H% 5899 last.shot
nput %H% 5899 done
goto end

:socket
start Tick.exe /run C:\tickw\fakesocket.exe 5811 %2 %H%
call :pause 14
tasklist > %1.tasks
nput %H% 5899 %1.tasks %1.tasks
:finish
tickctl status > %1.status
nput %H% 5899 %1.status %1.status
nput %H% 5899 %1.shot
tickctl close > nul
call :pause 2
for /r TickSessions %%f in (events.jsonl session.json) do if exist "%%f" nput %H% 5899 %1/%%~nxf "%%f"
move TickSessions %1.sessions > nul
goto end

:pause
ping -n %1 127.0.0.1 > nul
ping -n 2 127.0.0.1 > nul
:end
