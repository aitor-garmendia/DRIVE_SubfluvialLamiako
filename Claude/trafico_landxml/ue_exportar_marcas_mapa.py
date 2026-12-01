"""Marcas viales tal como estan en el mapa (lo que se ve): vertices en coordenadas del mundo de las mallas C_M/D_M/T_M/M-
(material Pintura_Blanca) del mapa. Los carriles se recentran entre ellas (ajuste_firme.ajustar_a_marcas).

Uso (sin ventana):
  UnrealEditor-Cmd <proyecto>.uproject -run=pythonscript -script=<este fichero>
Salida: MARCAS_SALIDA (por defecto marcas_mapa.json junto a este fichero); luego comprimir con
  python -c "import ajuste_firme as A; A.compactar_marcas_mapa()"   ->  marcas_mapa.json.gz (rejilla de 10 cm)
Las marcas del mapa no son exactamente las de los IFC de 2025 de los que sale la red (red_marcas.py): un 27 % de
las mallas esta a 20-100 cm y faltan lineas en ambos sentidos.
"""
import unreal, json, re, os

AQUI = os.path.dirname(os.path.abspath(__file__))
MAPA = os.environ.get('MARCAS_MAPA', '/Game/Mapas/DRIVE_Subfluvial_SinRenderDoc')
SALIDA = os.environ.get('MARCAS_SALIDA', os.path.join(AQUI, 'marcas_mapa.json'))

unreal.EditorLoadingAndSavingUtils.load_map(MAPA)
mallas = []
for a in unreal.get_editor_subsystem(unreal.EditorActorSubsystem).get_all_level_actors():
    lab = a.get_actor_label()
    if not re.search(r'(^|_)(C_M|D_M|T_M|M-\d)', lab):
        continue
    for c in a.get_components_by_class(unreal.StaticMeshComponent):
        sm = c.static_mesh
        if sm is None:
            continue
        tr = c.get_world_transform(); pts = []
        for sec in range(max(1, sm.get_num_sections(0))):
            try:
                verts = unreal.ProceduralMeshLibrary.get_section_from_static_mesh(sm, 0, sec)[0]
            except Exception:
                continue
            for v in verts:
                w = tr.transform_location(v)
                pts.append([round(w.x, 1), round(w.y, 1), round(w.z, 1)])
        mat = c.get_material(0)
        mallas.append({'lab': lab, 'mat': mat.get_name() if mat else '', 'pts': pts})
json.dump({'mapa': MAPA, 'mallas': mallas}, open(SALIDA, 'w'))
unreal.log('MARCAS_MAPA %d mallas, %d vertices -> %s' % (len(mallas), sum(len(m['pts']) for m in mallas), SALIDA))
