# python comparar_pruebas.py tag1[:json] tag2[:json] ...  (en la carpeta de los logs prueba_<tag>.log de las pruebas -game -RenderOffscreen)   -> incidentes a igual tiempo simulado + glorietas + carriles peores
# Los incidentes a menos de HUECO_M de un hueco del firme del mapa de pruebas (huecos_sinrenderdoc.json, de
# huecos_firme.py) se cuentan aparte: alli falta calzada en SinRenderDoc y no son fallos de la red.
import re, sys, json, collections, math, datetime as D
AQ = 'E:/MAIN/DRIVE/MOTODRIVE/MOISEBIM/DRIVE_SubfluvialLamiako/DRIVE_SubfluvialLamiako/Claude/trafico_landxml/'
JC = AQ + 'ue_subfluvial_marcas.json'
HUECO_M = 8.0
H = [(x, y) for _, _, x, y in json.load(open(AQ + 'huecos_sinrenderdoc.json', encoding='utf-8'))['huecos']]


def en_hueco(x, y):
    return any(math.hypot(x - a, y - b) <= HUECO_M * 100 for a, b in H)


def t(s): return D.datetime.strptime(s, '%Y.%m.%d-%H.%M.%S:%f')


for arg in sys.argv[1:]:
    tag, _, js = arg.partition(':')
    P = json.load(open(js or JC, encoding='utf-8'))['piezas']
    L = open(f'prueba_{tag}.log', encoding='utf-8', errors='ignore').read()
    m = re.search(r'\[(\S+?)\]\[\s*\d+\]LogTemp: Display: GLORIETA G_Eje60 t=60 ', L)
    if not m:
        print(tag, 'sin marca de tiempo'); continue
    t0 = t(m.group(1)) - D.timedelta(seconds=60)
    # Los 'empotrados' (tipo=empotrado, o RECUPERADO (empotrado...) detras) se cuentan aparte: antes del detector no se
    # veian y sin separarlos no se puede comparar con las pruebas de antes.
    emp = {(a, c) for a, c in re.findall(r'\[(\S+?)\]\[\s*\d+\]LogTrafficPopulator: Display: RECUPERADO BP_TrafficCar_(\S+) \(empotrado', L)}
    nemp = sum(1 for a, _ in emp if (t(a) - t0).total_seconds() <= 300)
    ev = [(t(a), int(b), en_hueco(float(x), float(y))) for a, c, b, x, y in re.findall(
        r'\[(\S+?)\]\[\s*\d+\]LogTrafficPopulator: Display: PARADO_FUERA (\S+) carril=SplineRoad_(\d+) .*?pos=\((-?[\d.]+),(-?[\d.]+)\)', L)
        if not any(x[1] == c and abs((t(x[0]) - t(a)).total_seconds()) < 0.1 for x in emp)]
    fin = max([e for e, _, _ in ev], default=t0)

    def c(mins, hueco=None):
        return sum(1 for e, _, h in ev if (e - t0).total_seconds() <= mins * 60 and (hueco is None or h == hueco))
    st = []
    for g in ('G_Eje60', 'G_Eje101', 'G_Eje103'):
        x = re.findall(g + r' t=180 entradas=(\d+) salidas=(\d+) en_anillo=(\d+)', L)
        st.append(g[2:] + '=' + ('/'.join(x[0]) if x else '-'))
    peor = collections.Counter(P[i]['id'] for e, i, h in ev if (e - t0).total_seconds() <= 180 and i < len(P) and not h)
    print(f'{tag:9s} RED 3min={c(3, False):3d} 5min={c(5, False):3d}   (huecos del mapa: {c(3, True)} / {c(5, True)})  '
          f'empotrados 5min={nemp}  cubierto={(fin - t0).total_seconds()/60:.1f}  t180 ent/sal/anillo: ' + ' '.join(st))
    print('          ' + ', '.join(f'{k}={v}' for k, v in peor.most_common(6)))
    # coches que se caen al vacio (linea CAIDO del populator): no estan parados y no salen arriba. El Eje122D_M0 no tiene
    # firme en el mapa de pruebas y se cuenta aparte.
    cae = collections.Counter(P[int(i)]['id'] for a, i in re.findall(
        r'\[(\S+?)\]\[\s*\d+\]LogTrafficPopulator: Display: CAIDO \S+ carril=SplineRoad_(\d+)', L)
        if (t(a) - t0).total_seconds() <= 300 and int(i) < len(P))
    vacio = cae.pop('Eje122D_M0', 0)
    print(f'          caidas 5min={sum(cae.values())} (Eje122, sin firme: {vacio}): ' + ', '.join(f'{k}={v}' for k, v in cae.most_common(5)))
