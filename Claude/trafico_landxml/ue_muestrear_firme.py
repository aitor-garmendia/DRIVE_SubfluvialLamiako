"""Perfiles transversales del firme bajo cada carril, con rayos verticales contra la colision del mapa.

Uso (sin ventana):
  UnrealEditor-Cmd <proyecto>.uproject -run=pythonscript -script=<este fichero>
Variables de entorno opcionales: FIRME_RED (json de la red), FIRME_MAPA (mapa), FIRME_SALIDA (json de salida).

Para cada pieza (menos los anillos) y cada estacion cada PASO_S cm: cota del suelo respecto al carril (cm, entera) en
laterales de -LAT_MAX a +LAT_MAX cada PASO_LAT cm (positivo = derecha en el sentido de marcha); null = sin suelo.
ajuste_firme.py lo usa para recentrar los carriles en el firme (red_marcas.a_ue). Guardar la salida comprimida como
firme_muestras.json.gz junto a este fichero.
"""
import unreal, json, math, os, time

AQUI = os.path.dirname(os.path.abspath(__file__))
RED = os.environ.get('FIRME_RED', os.path.join(AQUI, 'ue_subfluvial_marcas.json'))
MAPA = os.environ.get('FIRME_MAPA', '/Game/Mapas/DRIVE_Subfluvial_SinRenderDoc')
SALIDA = os.environ.get('FIRME_SALIDA', os.path.join(AQUI, 'firme_muestras.json'))
PASO_S, PASO_LAT, LAT_MAX = 200.0, 25.0, 350.0
ARRIBA, ABAJO = 200.0, 200.0

unreal.EditorLoadingAndSavingUtils.load_map(MAPA)
world = unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem).get_editor_world()
# Sin anadir un nivel, en el commandlet las colisiones del mapa no responden a los rayos (todo sale sin suelo). El de
# trafico vale y no estorba: los impactos se cuentan por nivel y se comprueba que el suelo es del mapa.
NIVEL_EXTRA = os.environ.get('FIRME_NIVEL', '/Game/TrafficSystem/Subfluvial/TraficoSubfluvial')
unreal.EditorLevelUtils.add_level_to_world(world, NIVEL_EXTRA, unreal.LevelStreamingAlwaysLoaded)
import collections
NIVELES = collections.Counter()
SL = unreal.SystemLibrary
OBJ = [unreal.ObjectTypeQuery.OBJECT_TYPE_QUERY1, unreal.ObjectTypeQuery.OBJECT_TYPE_QUERY2]
NODBG = unreal.DrawDebugTrace.NONE


def suelo(x, y, z):
    h = SL.line_trace_single_for_objects(world, unreal.Vector(x, y, z + ARRIBA), unreal.Vector(x, y, z - ABAJO), OBJ,
                                         True, [], NODBG, True)
    if h is None:
        return None
    t = h.to_tuple()
    if not t[0]:
        return None
    try:
        NIVELES[t[9].get_level().get_outer().get_name()] += 1
    except Exception:
        NIVELES['?'] += 1
    return int(round(t[5].z - z))


doc = json.load(open(RED, encoding='utf-8'))
if doc.get('firme_ajustado', {}).get('ajustadas'):
    raise SystemExit('FIRME_ERROR: la red ya esta ajustada al firme; exportarla con red_marcas.a_ue(red, firme=False)')
nl = int(round(2 * LAT_MAX / PASO_LAT)) + 1
out = {'paso_s': PASO_S, 'paso_lat': PASO_LAT, 'lat_max': LAT_MAX, 'mapa': MAPA, 'piezas': {}}
t0 = time.time(); n = 0
for p in doc['piezas']:
    if p.get('role') == 'ring':
        continue
    P = p['pts']
    acum = [0.0]
    for i in range(1, len(P)):
        acum.append(acum[-1] + math.dist(P[i - 1][:2], P[i][:2]))
    est = []
    s = 0.0; i = 1
    while s <= acum[-1] and len(P) > 1:
        while i < len(P) - 1 and acum[i] < s:
            i += 1
        u = (s - acum[i - 1]) / max(1e-6, acum[i] - acum[i - 1])
        x = P[i - 1][0] + u * (P[i][0] - P[i - 1][0]); y = P[i - 1][1] + u * (P[i][1] - P[i - 1][1])
        z = P[i - 1][2] + u * (P[i][2] - P[i - 1][2])
        dx, dy = P[i][0] - P[i - 1][0], P[i][1] - P[i - 1][1]; L = math.hypot(dx, dy) or 1.0; dx, dy = dx / L, dy / L
        fila = [suelo(x - dy * lat, y + dx * lat, z) for lat in (-LAT_MAX + k * PASO_LAT for k in range(nl))]
        est.append([round(s, 1), fila])
        n += 1
        s += PASO_S
    out['piezas'][p['id']] = {'largo': round(acum[-1], 1), 'est': est}
out['niveles_impactados'] = dict(NIVELES)
json.dump(out, open(SALIDA, 'w', encoding='utf-8'), separators=(',', ':'))
unreal.log(f'FIRME_NIVELES {dict(NIVELES)}')
unreal.log(f'FIRME_MUESTRAS {n} estaciones en {time.time() - t0:.0f} s -> {SALIDA}')
