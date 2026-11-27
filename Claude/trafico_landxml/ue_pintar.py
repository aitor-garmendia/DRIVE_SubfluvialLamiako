"""Pinta la red (ue_subfluvial_tsl.json) como lineas de depuracion en el editor abierto (1 h, no se guardan)."""
import unreal, json
J = r'E:/MAIN/DRIVE/MOTODRIVE/MOISEBIM/DRIVE_SubfluvialLamiako/DRIVE_SubfluvialLamiako/Claude/trafico_landxml/ue_subfluvial_marcas.json'
doc = json.load(open(J, encoding='utf-8'))
world = unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem).get_editor_world()
unreal.SystemLibrary.flush_persistent_debug_lines(world)
COL = {'ring': unreal.LinearColor(0.8, 0, 1, 1), 'rb_approach': unreal.LinearColor(1, 0, 0.8, 1), 'rb_exit': unreal.LinearColor(1, 0, 0.8, 1),
       'merge': unreal.LinearColor(1, 0.5, 0, 1), 'aux': unreal.LinearColor(0, 1, 1, 1)}
n = 0
for p in doc['piezas']:
    c = unreal.LinearColor(0.1, 0.4, 1, 1) if p['type'] == 'enlace' else COL.get(p['role'], unreal.LinearColor(1, 1, 0, 1))
    P = [unreal.Vector(*q) + unreal.Vector(0, 0, 60) for q in p['pts']]
    if p.get('closed'):
        P.append(P[0])
    for a, b in zip(P, P[1:]):
        unreal.SystemLibrary.draw_debug_line(world, a, b, c, 3600.0, 25.0); n += 1
    # flecha en el centro
    if len(P) > 2:
        m = len(P) // 2
        unreal.SystemLibrary.draw_debug_arrow(world, P[m - 1], P[m], 600.0, c, 3600.0, 25.0)
print('segmentos', n)
