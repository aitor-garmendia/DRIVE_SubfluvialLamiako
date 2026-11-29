@echo off
rem Ver el trafico del Subfluvial con camara libre, sin coche.
rem Modo de juego basico del motor y sin la demo de avance de obra del nivel (el mapa no se modifica).
rem Sale a 3 m sobre el carril derecho del tubo oeste, en la boca norte, mirando hacia el sur.
rem Teclado: WASD + raton, E/Q sube/baja, Mayus rapido. Sin colision: atraviesa paredes.
rem Argumentos (en cualquier orden):  Main  -> mapa DRIVE_Subfluvial_Main;  Tunel -> solo tunel y bocas (sin glorietas).
rem Por defecto: red completa con las glorietas de Artaza, Portu y Sestao.
set MAPA=/Game/Mapas/DRIVE_Subfluvial_SinRenderDoc
set NIVEL=/Game/TrafficSystem/Subfluvial/TraficoSubfluvial
for %%a in (%*) do (
  if /I "%%a"=="Main" set MAPA=/Game/Mapas/DRIVE_Subfluvial_Main
  if /I "%%a"=="Tunel" set NIVEL=/Game/TrafficSystem/Subfluvial/TraficoSubfluvialTunel
)
start "" "D:\UE_5.7\UE_5.7\Engine\Binaries\Win64\UnrealEditor.exe" "%~dp0DRIVE_Template.uproject" "%MAPA%?game=/Script/Engine.GameModeBase" -game -windowed -ResX=1600 -ResY=900 -TrafficLevel=%NIVEL% -TrafficQuitarActores=TunnelProgressController,ProgressDemoController -TrafficPlayer=libre -TrafficPlayerLane=Eje30D_T0_C1 -TrafficPlayerS=20 -nocrashreports
