// Los deportivos (RS4, Golf GTI, Clio RS, GR Yaris) llevan la mecanica de su version normal.
// Coches del trafico de los mapas de prueba y cuanto sale cada uno (peso relativo; 0 = no sale).
// Es la unica lista: la usan TrafficCircuitMapCommandlet (al generar el mapa) y Tools/VehiclePipeline/scripts/
// ue_traffic_fleet.py (al ponerla en un mapa ya hecho), que lee este archivo: una linea { TEXT("Coche"), peso } por coche.
#pragma once

#include "CoreMinimal.h"

struct FTrafficFleetEntry
{
	const TCHAR* Name;
	int32 Weight;
};

static const FTrafficFleetEntry TrafficFleet[] =
{
	{ TEXT("SeatLeon"), 6 },
	{ TEXT("SeatIbiza"), 6 },
	{ TEXT("HyundaiTucson"), 5 },
	{ TEXT("NissanQashqai"), 5 },
	{ TEXT("RenaultClio"), 4 },
	{ TEXT("SkodaOctavia"), 4 },
	{ TEXT("KiaSportage"), 4 },
	{ TEXT("RenaultMegane"), 3 },
	{ TEXT("ToyotaCorollaCross"), 3 },
	{ TEXT("VWCaddy"), 3 },
	{ TEXT("FordTransit"), 3 },
	{ TEXT("VWGolfGTI"), 4 },
	{ TEXT("BMWX5"), 2 },
	{ TEXT("AudiRS4"), 2 },
	{ TEXT("ToyotaGRYaris"), 2 },
	// Camiones (Subfluvial, 2026-12-04): Scania con remolque y la tractora sola (sin el componente de remolque).
	// Fuera del trafico hasta arreglarlos (2026-12-04): van 2,5-3,5 m fuera del centro del carril y el remolque empuja coches.
	{ TEXT("ScaniaS730"), 0 },
	{ TEXT("ScaniaS730Tractora"), 0 },
};
