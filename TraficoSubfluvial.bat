@echo off
rem Subfluvial con trafico: abre el mapa en ventana de juego y carga encima el nivel de trafico
rem (/Game/TrafficSystem/Subfluvial/TraficoSubfluvial, generado de las marcas viales). El mapa principal no se toca.
rem Por defecto usa DRIVE_Subfluvial_SinRenderDoc (mismas coordenadas, mucha menos memoria). Para Main:
rem    TraficoSubfluvial.bat Main
set MAPA=/Game/Mapas/DRIVE_Subfluvial_SinRenderDoc
if /I "%1"=="Main" set MAPA=/Game/Mapas/DRIVE_Subfluvial_Main
start "" "D:\UE_5.7\UE_5.7\Engine\Binaries\Win64\UnrealEditor.exe" "%~dp0DRIVE_Template.uproject" %MAPA% -game -windowed -ResX=1600 -ResY=900 -TrafficLevel=/Game/TrafficSystem/Subfluvial/TraficoSubfluvial -nocrashreports
