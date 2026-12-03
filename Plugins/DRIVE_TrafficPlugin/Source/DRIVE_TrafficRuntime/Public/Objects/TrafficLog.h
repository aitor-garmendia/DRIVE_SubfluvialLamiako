#pragma once

#include "Logging/LogMacros.h"

/** Mensajes de depuracion por coche y por cruce. Callado por defecto: con la depuracion de los blueprints activada llegaba a
 *  escribir 450 lineas por segundo. Para verlos: "Log LogTrafficCar Log" en la consola. */
DRIVE_TRAFFICRUNTIME_API DECLARE_LOG_CATEGORY_EXTERN(LogTrafficCar, Warning, All);
