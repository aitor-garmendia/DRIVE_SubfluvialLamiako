import unreal, json, time
OUT = r'E:/MAIN/DRIVE/MOTODRIVE/MOISEBIM/DRIVE_SubfluvialLamiako/DRIVE_SubfluvialLamiako/Claude/trafico_landxml/ue_ifc.json'
t0 = time.time()
ues = unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem)
eas = unreal.get_editor_subsystem(unreal.EditorActorSubsystem)
world = ues.get_editor_world()
res = {'world': world.get_path_name(), 'actors': [], 'datasmith': []}
def tr(a):
    t = a.get_actor_transform()
    return {'loc': [t.translation.x, t.translation.y, t.translation.z],
            'rot': [t.rotation.rotator().roll, t.rotation.rotator().pitch, t.rotation.rotator().yaw],
            'scale': [t.scale3d.x, t.scale3d.y, t.scale3d.z]}
for a in eas.get_all_level_actors():
    cls = a.get_class().get_name()
    folder = str(a.get_folder_path())
    if cls == 'DatasmithSceneActor':
        d = {'label': a.get_actor_label(), 'folder': folder}; d.update(tr(a))
        sc = a.get_editor_property('scene')
        d['scene'] = sc.get_path_name() if sc else None
        res['datasmith'].append(d); continue
    smcs = a.get_components_by_class(unreal.StaticMeshComponent)
    meshes = []
    for c in smcs:
        m = c.get_editor_property('static_mesh')
        if m: meshes.append(m.get_path_name())
    if not meshes: continue
    o, e = a.get_actor_bounds(False)
    d = {'label': a.get_actor_label(), 'cls': cls, 'folder': folder, 'meshes': meshes[:3],
         'center': [o.x, o.y, o.z], 'extent': [e.x, e.y, e.z]}
    d.update(tr(a))
    res['actors'].append(d)
res['secs'] = time.time() - t0
json.dump(res, open(OUT, 'w', encoding='utf-8'), indent=0)
print('actores', len(res['actors']), 'datasmith', len(res['datasmith']), 'secs', round(res['secs'], 1))
