@echo off
rem Ver el trafico del tunel del Subfluvial con camara libre, sin coche.
rem Modo de juego basico del motor y sin la demo de avance de obra del nivel (el mapa no se modifica).
rem Sale a 3 m sobre el carril derecho del tubo oeste, en la boca norte, mirando hacia el sur.
rem Teclado: WASD + raton, E/Q sube/baja, Mayus rapido. Sin colision: atraviesa paredes.
set MAPA=/Game/Mapas/DRIVE_Subfluvial_SinRenderDoc
if /I "%1"=="Main" set MAPA=/Game/Mapas/DRIVE_Subfluvial_Main
start "" "D:\UE_5.7\UE_5.7\Engine\Binaries\Win64\UnrealEditor.exe" "%~dp0DRIVE_Template.uproject" "%MAPA%?game=/Script/Engine.GameModeBase" -game -windowed -ResX=1600 -ResY=900 -TrafficLevel=/Game/TrafficSystem/Subfluvial/TraficoSubfluvial -TrafficQuitarActores=TunnelProgressController,ProgressDemoController -TrafficPlayer=libre -TrafficPlayerLane=Eje30D_T0_C1 -TrafficPlayerS=20 -nocrashreports
