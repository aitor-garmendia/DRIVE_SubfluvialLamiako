"""Captura cenital del viewport. Antes de ejecutar se antepone: ARGS = (X, Y, Z, pitch, yaw, nombre)."""
import unreal, sys
X, Y, Z, PITCH, YAW, NAME = ARGS
ues = unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem)
ues.set_level_viewport_camera_info(unreal.Vector(X, Y, Z), unreal.Rotator(roll=0, pitch=PITCH, yaw=YAW))
unreal.AutomationLibrary.take_high_res_screenshot(1600, 1000, NAME + '.png', None, False, False)
print('captura pedida', NAME)
