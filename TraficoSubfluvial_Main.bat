@echo off
rem Ver el trafico en el mapa PRINCIPAL del Subfluvial (con todo el entorno). Doble clic.
rem Ocupa unos 25 GB al cargar: cerrar navegador, Blender y otros Unreal antes. Puede tardar varios minutos en abrir.
rem Camara libre: WASD + raton, E/Q sube/baja, Mayus rapido. Arriba a la derecha, los fotogramas por segundo.
rem Para conducir: TraficoSubfluvial_Main.bat conducir   (flechas/WASD, espacio freno de mano, V camara libre).
rem El mapa no se modifica: la red de trafico se carga encima y se quita la demo de avance de obra solo mientras juegas.
set MODO=libre
if /I "%1"=="conducir" set MODO=teclado
start "" "D:\UE_5.7\UE_5.7\Engine\Binaries\Win64\UnrealEditor.exe" "%~dp0DRIVE_Template.uproject" "/Game/Mapas/DRIVE_Subfluvial_Main?game=/Script/Engine.GameModeBase" -game -windowed -ResX=1600 -ResY=900 -TrafficLevel=/Game/TrafficSystem/Subfluvial/TraficoSubfluvial -TrafficQuitarActores=TunnelProgressController,ProgressDemoController -TrafficPlayer=%MODO% -TrafficPlayerLane=Eje70D_M1 -TrafficPlayerS=700 -nocrashreports "-ExecCmds=stat fps"
