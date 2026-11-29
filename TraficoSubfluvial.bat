@echo off
rem Subfluvial con trafico: abre el mapa en ventana de juego, con su propio modo de juego, y carga encima el nivel de
rem trafico (red completa con las glorietas, generada de las marcas viales y del trazado). El mapa principal no se toca.
rem Por defecto usa DRIVE_Subfluvial_SinRenderDoc (mismas coordenadas, mucha menos memoria).
rem Argumentos (en cualquier orden):  Main  -> mapa DRIVE_Subfluvial_Main;  Tunel -> solo tunel y bocas (sin glorietas).
rem Para mirar el trafico sin la demo de avance de obra: TraficoSubfluvial_CamaraLibre.bat o _ConducirTunel.bat.
set MAPA=/Game/Mapas/DRIVE_Subfluvial_SinRenderDoc
set NIVEL=/Game/TrafficSystem/Subfluvial/TraficoSubfluvial
for %%a in (%*) do (
  if /I "%%a"=="Main" set MAPA=/Game/Mapas/DRIVE_Subfluvial_Main
  if /I "%%a"=="Tunel" set NIVEL=/Game/TrafficSystem/Subfluvial/TraficoSubfluvialTunel
)
start "" "D:\UE_5.7\UE_5.7\Engine\Binaries\Win64\UnrealEditor.exe" "%~dp0DRIVE_Template.uproject" %MAPA% -game -windowed -ResX=1600 -ResY=900 -TrafficLevel=%NIVEL% -nocrashreports
