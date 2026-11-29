"""Red reducida: solo el tunel (Eje30/31) y los ramales de sus bocas. Las glorietas quedan fuera: los ramales que van a
ellas se cortan antes (los coches desaparecen ahi) y los que vienen de ellas empiezan despues (aparecen ahi)."""
import sys, os, json, math, collections
import numpy as np
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import red_marcas as RM
import red_landxml as RL

EJES = {30, 31, 32, 33, 34, 35, 36, 37, 100, 105, 106, 111, 120, 121, 122}
CORTE_GLORIETA_M = 30.0
INCORPORACION_MIN_M = 60.0


def n_eje(p):
    return int(p.eje.name[3:]) if p.eje is not None else None


def recortar(p, metros, desde_inicio):
    P = np.array(p.pts); acum = np.r_[0, np.cumsum(np.hypot(np.diff(P[:, 0]), np.diff(P[:, 1])))]
    if acum[-1] <= metros + 10:
        return False
    if desde_inicio:
        j = int(np.searchsorted(acum, metros)); p.pts = p.pts[j:]; p.heads = p.heads[j:]
    else:
        j = int(np.searchsorted(acum, acum[-1] - metros)); p.pts = p.pts[:j + 1]; p.heads = p.heads[:j + 1]
    return True


def solo_tunel(red):
    anillos = {g['ring'] for g in red.glorietas}
    fuera = set()
    for p in red.piezas:
        if p.closed or p in anillos:
            fuera.add(p)
        elif p.kind == 'carril' and n_eje(p) not in EJES:
            fuera.add(p)
    # enlaces: solo si unen dos piezas que se quedan
    for p in red.piezas:
        if p.kind == 'enlace' and (any(q in fuera for q in p.prev) or any(q in fuera for q in p.next) or not p.prev or not p.next):
            fuera.add(p)
    for p in list(red.piezas):
        if p in fuera:
            continue
        # cortar antes / despues de la glorieta. Solo las piezas que tocan el anillo: un acceso partido en dos conserva
        # el papel 'rb_approach' en su primera mitad y se recortaba tambien (hueco de 30 m en Eje100D_M0 -> M0b).
        if any(q in anillos for q in p.next):
            if not recortar(p, CORTE_GLORIETA_M, False):
                fuera.add(p); continue
            for q in [q for q in p.next if q in anillos]:
                red.unlink(p, q)
            p.role = 'exit'
        if any(q in anillos for q in p.prev):
            if not recortar(p, CORTE_GLORIETA_M, True):
                fuera.add(p); continue
            p.prev = [q for q in p.prev if q not in anillos]
            p.role = 'approach'
    for p in fuera:
        if p in red.piezas:
            red.quitar(p)
    # Incorporaciones cortas sin nada detras (quedan como entrada de coches tras el recorte): los coches aparecerian en
    # un carril de 26 m que se pierde y tendrian que incorporarse nada mas nacer (Eje106D_M1). Fuera.
    for p in [p for p in red.piezas if p.merge_target is not None and not p.prev and p.length() < INCORPORACION_MIN_M]:
        red.notas.append(f"{p.id}: incorporacion de {p.length():.0f} m sin entrada, se quita")
        red.quitar(p)
    red.glorietas = []
    red.cruces = [c for c in red.cruces if all(q in red.piezas for q, _ in c['entries']) and all(x in red.piezas for x in c['exits'])]
    # entradas y salidas del borde
    for p in red.piezas:
        p.next_w = [w for q, w in zip(p.next, p.next_w)] if len(p.next_w) == len(p.next) else [1.0] * len(p.next)
        p.open_end = not p.next and not p.merge_target
        p.source = not p.prev
    return red


def generar():
    return solo_tunel(RM.generar())


if __name__ == '__main__':
    red = generar()
    doc = RM.a_ue(red)
    # intensidades de entrada: tubos y A8 mas cargados
    for e in doc['entradas']:
        e['vph'] = 700 if e['lane'].startswith(('Eje30', 'Eje31', 'Eje120', 'Eje121', 'Eje122')) else 300
    doc['origen'] += ' | SOLO TUNEL Y BOCAS (sin glorietas)'
    json.dump(doc, open(os.path.join(os.path.dirname(os.path.abspath(__file__)), 'ue_subfluvial_tunel.json'), 'w', encoding='utf-8'), ensure_ascii=False)
    r = red.resumen()
    print(json.dumps({k: r[k] for k in ('piezas', 'enlaces', 'km_carril', 'fuentes', 'finales_abiertos', 'incorporaciones', 'cruces')}, ensure_ascii=False))
    print('ejes:', sorted(collections.Counter(p.eje.name for p in red.piezas if p.eje is not None).items()))
