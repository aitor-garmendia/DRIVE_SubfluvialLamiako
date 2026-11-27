@echo off
rem Conducir entre el trafico dentro del tunel del Subfluvial (coche de pruebas con camara de persecucion).
rem Modo de juego basico del motor (sin el pawn ni la interfaz de DRIVE) y sin la demo de avance de obra del nivel
rem (TunnelProgressController: camara orbital, raton y tunel pintado de azul). El mapa no se modifica.
rem Sale en la boca norte, tubo oeste (Eje30, carril derecho) y entra en el tunel hacia el sur.
rem Teclado: flechas/WASD, espacio freno de mano. V: camara libre (WASD + raton, E/Q sube/baja, Mayus rapido); V otra vez vuelve al coche.
rem Otro carril: cambiar -TrafficPlayerLane (p.ej. Eje31D_T2_C1, tubo este hacia el norte) y -TrafficPlayerS (metros).
set MAPA=/Game/Mapas/DRIVE_Subfluvial_SinRenderDoc
if /I "%1"=="Main" set MAPA=/Game/Mapas/DRIVE_Subfluvial_Main
start "" "D:\UE_5.7\UE_5.7\Engine\Binaries\Win64\UnrealEditor.exe" "%~dp0DRIVE_Template.uproject" "%MAPA%?game=/Script/Engine.GameModeBase" -game -windowed -ResX=1600 -ResY=900 -TrafficLevel=/Game/TrafficSystem/Subfluvial/TraficoSubfluvial -TrafficQuitarActores=TunnelProgressController,ProgressDemoController -TrafficPlayer=teclado -TrafficPlayerLane=Eje30D_T0_C1 -TrafficPlayerS=20 -nocrashreports
