"""Activa 'Used with Nanite' en el M_CarPaint_Master del Subfluvial (los coches de trafico son Nanite; sin esto la
pintura sale con el material por defecto en el juego). Copia previa en D:/Backups/DRIVE_Subfluvial_trafico_2026-11-27."""
import unreal
P = '/Game/AutomotiveMaterials/Masters/M_CarPaint_Master'
m = unreal.load_asset(P)
antes = m.get_editor_property('used_with_nanite')
if not antes:
    m.set_editor_property('used_with_nanite', True)
    unreal.MaterialEditingLibrary.recompile_material(m)
    ok = unreal.EditorAssetLibrary.save_loaded_asset(m, only_if_is_dirty=False)
    unreal.log('NANITE_CARPAINT activado, guardado=%s' % ok)
else:
    unreal.log('NANITE_CARPAINT ya estaba activado')
