// Coche del jugador en el trafico (ATrafficCar con ControlMode != AI).
//
// La IA percibe a los demas coches por las listas de carril (VehicleListComponent) y el registro: para que vea al
// jugador basta con que su coche este en el registro (BeginPlay) y en la lista del carril por el que va, con su S y su
// velocidad. Aqui se mantiene eso cada frame. No se ejecuta nada de la IA para este coche.
//  - PlayerDriven: el jugador conduce este mismo coche (fisica Chaos propia; coche de pruebas).
//  - PlayerProxy: doble invisible, sin fisica ni colision, de un vehiculo externo (p.ej. el de DRIVE_InteractionSystem).
#include "Objects/TrafficCar.h"
#include "Objects/SplineRoad.h"
#include "Components/SplineComponent.h"
#include "Components/VehicleListComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "ChaosWheeledVehicleMovementComponent.h"
#include "EngineUtils.h"

void ATrafficCar::UpdatePlayerProxy(const FVector& Location, const FRotator& Rotation, const FVector& Velocity)
{
	SetActorLocationAndRotation(Location, Rotation, false, nullptr, ETeleportType::TeleportPhysics);
	ProxyVelocity = Velocity;
}

void ATrafficCar::SetPlayerInputs(float Throttle, float Brake, float Steer, bool bHandbrake)
{
	if (!MoveComp || ControlMode != ETrafficCarControl::PlayerDriven)
	{
		return;
	}
	MoveComp->SetThrottleInput(FMath::Clamp(Throttle, 0.f, 1.f));
	MoveComp->SetBrakeInput(FMath::Clamp(Brake, 0.f, 1.f));
	MoveComp->SetSteeringInput(FMath::Clamp(Steer, -1.f, 1.f));
	MoveComp->SetHandbrakeInput(bHandbrake);
}

ASplineRoad* ATrafficCar::FindPlayerLane(const FVector& Loc, const FVector& Fwd, bool bAnyHeading) const
{
	ASplineRoad* Best = nullptr;
	float BestLat = 300.f; // mas lejos de cualquier carril: fuera de la calzada (sin carril)
	for (TActorIterator<ASplineRoad> It(GetWorld()); It; ++It)
	{
		ASplineRoad* L = *It;
		USplineComponent* Sp = L ? L->Spline : nullptr;
		if (!Sp || !Sp->Bounds.GetBox().ExpandBy(400.f).IsInsideOrOn(Loc))
		{
			continue;
		}
		const float Key = Sp->FindInputKeyClosestToWorldLocation(Loc);
		const FVector P = Sp->GetLocationAtSplineInputKey(Key, ESplineCoordinateSpace::World);
		const FVector T = Sp->GetDirectionAtSplineInputKey(Key, ESplineCoordinateSpace::World);
		const float Lat = FVector::Dist2D(P, Loc);
		const float S = Sp->GetDistanceAlongSplineAtSplineInputKey(Key);
		// En el sentido del carril y no pasado ya su final (en el final manda el siguiente).
		if ((bAnyHeading || FVector::DotProduct(T.GetSafeNormal2D(), Fwd.GetSafeNormal2D()) > 0.5f) && Lat < BestLat &&
			S < Sp->GetSplineLength() - 30.f)
		{
			BestLat = Lat;
			Best = L;
		}
	}
	return Best;
}

ASplineRoad* ATrafficCar::FindLaneUnderPoint(const FVector& P) const
{
	// Carril cuyo eje pasa a menos de medio carril (1,7 m) del punto, en cualquier sentido.
	ASplineRoad* Best = nullptr;
	float BestD = 170.f;
	for (TActorIterator<ASplineRoad> It(GetWorld()); It; ++It)
	{
		ASplineRoad* L = *It;
		USplineComponent* Sp = L ? L->Spline : nullptr;
		if (!Sp || !Sp->Bounds.GetBox().ExpandBy(300.f).IsInsideOrOn(P))
		{
			continue;
		}
		const float Key = Sp->FindInputKeyClosestToWorldLocation(P);
		const float D = FVector::Dist2D(Sp->GetLocationAtSplineInputKey(Key, ESplineCoordinateSpace::World), P);
		const float S = Sp->GetDistanceAlongSplineAtSplineInputKey(Key);
		if (D < BestD && S > 1.f && S < Sp->GetSplineLength() - 1.f)
		{
			BestD = D;
			Best = L;
		}
	}
	return Best;
}

void ATrafficCar::SetPlayerExtraLanes(const TArray<ASplineRoad*>& Lanes)
{
	for (ASplineRoad* Old : PlayerExtraLanes)
	{
		if (Old && !Lanes.Contains(Old) && Old->VehicleList)
		{
			Old->VehicleList->UnregisterVehicle(this);
		}
	}
	for (ASplineRoad* L : Lanes)
	{
		if (L && !PlayerExtraLanes.Contains(L) && L->VehicleList && L->Spline)
		{
			L->VehicleList->RegisterVehicle(this, GetCachedDistanceAlongSpline(L->Spline), GetForwardSpeedMs(), VehicleLengthCm * 0.5f, TrailerRearExtraCm);
		}
	}
	PlayerExtraLanes = Lanes;
}

void ATrafficCar::SetPlayerLane(ASplineRoad* NewLane)
{
	if (NewLane && PlayerExtraLanes.Contains(NewLane))
	{
		TArray<ASplineRoad*> Rest = PlayerExtraLanes;
		Rest.Remove(NewLane); // pasa a ser el principal
		SetPlayerExtraLanes(Rest);
	}
	if (SplineActor && SplineActor->VehicleList && bRegisteredInVehicleList)
	{
		SplineActor->VehicleList->UnregisterVehicle(this);
	}
	bRegisteredInVehicleList = false;
	SplineActor = NewLane;
	if (NewLane)
	{
		GatherVehicleData(EUpdateMode::Register);
	}
}

void ATrafficCar::UpdatePlayerLane(float DeltaTime)
{
	if (!bPlayerSetupDone)
	{
		bPlayerSetupDone = true;
		bNeverUseKinematicLOD = true;
		bCanBreakDown = false;
		if (ControlMode == ETrafficCarControl::PlayerProxy)
		{
			// Doble: ni se ve, ni choca, ni simula, ni suena (el vehiculo real ya hace todo eso).
			SetActorHiddenInGame(true);
			SetActorEnableCollision(false);
			EngineSound.bEnabled = false;
			if (USkeletalMeshComponent* M = GetMesh())
			{
				M->SetSimulatePhysics(false);
			}
			if (MoveComp)
			{
				MoveComp->Deactivate();
			}
		}
		else if (UChaosWheeledVehicleMovementComponent* W = Cast<UChaosWheeledVehicleMovementComponent>(MoveComp))
		{
			// Coche de pruebas: la caja la lleva Chaos (la de la IA va en su Tick, que el jugador no ejecuta).
			W->SetUseAutomaticGears(true);
			W->SetHandbrakeInput(false);
			W->SetBrakeInput(0.f);
		}
	}
	if (!bPoolActive)
	{
		return;
	}
	const FVector Loc = GetActorLocation();
	const FVector Fwd = GetActorForwardVector();
	// Parado o casi (cruzado, marcha atras, despues de un trompo): cuenta el carril que tiene debajo, mire hacia donde
	// mire; si no, al principio de una cola quedaba fuera de las listas y solo lo veia el sensor.
	const bool bSlow = FMath::Abs(GetForwardSpeedKmh()) < 15.f;
	bool bKeep = false;
	FVector LaneP = Loc, LaneT = Fwd;
	if (SplineActor && SplineActor->Spline)
	{
		USplineComponent* Sp = SplineActor->Spline;
		const float Key = Sp->FindInputKeyClosestToWorldLocation(Loc);
		LaneP = Sp->GetLocationAtSplineInputKey(Key, ESplineCoordinateSpace::World);
		LaneT = Sp->GetDirectionAtSplineInputKey(Key, ESplineCoordinateSpace::World).GetSafeNormal2D();
		const float S = Sp->GetDistanceAlongSplineAtSplineInputKey(Key);
		// Sigue en su carril: cerca del eje (medio carril y algo), en su sentido (o lento) y sin haber llegado al final.
		bKeep = FVector::Dist2D(LaneP, Loc) < (bSlow ? 300.f : 220.f) &&
			(bSlow || FVector::DotProduct(LaneT, Fwd.GetSafeNormal2D()) > 0.5f) && S < Sp->GetSplineLength() - 30.f;
	}
	PlayerLaneTimer -= DeltaTime;
	if (!bKeep && PlayerLaneTimer <= 0.f)
	{
		PlayerLaneTimer = 0.2f;
		ASplineRoad* Best = FindPlayerLane(Loc, Fwd, bSlow);
		if (Best != SplineActor)
		{
			SetPlayerLane(Best);
		}
	}
	if (SplineActor && bRegisteredInVehicleList)
	{
		GatherVehicleData(EUpdateMode::Update);
	}
	// Carriles que pisan las esquinas de la carroceria (a caballo entre dos, cruzado): tambien en sus listas.
	PlayerSecondTimer -= DeltaTime;
	if (PlayerSecondTimer <= 0.f)
	{
		PlayerSecondTimer = 0.2f;
		TArray<ASplineRoad*> Extra;
		const FVector F2 = Fwd.GetSafeNormal2D() * (VehicleLengthCm * 0.5f - 20.f);
		const FVector R2 = FVector::CrossProduct(FVector::UpVector, Fwd.GetSafeNormal2D()) * 80.f;
		for (const FVector& Corner : { Loc + F2 + R2, Loc + F2 - R2, Loc - F2 + R2, Loc - F2 - R2 })
		{
			ASplineRoad* L = FindLaneUnderPoint(Corner);
			if (L && L != SplineActor)
			{
				Extra.AddUnique(L);
			}
		}
		SetPlayerExtraLanes(Extra);
	}
	for (ASplineRoad* L : PlayerExtraLanes)
	{
		if (L && L->VehicleList && L->Spline)
		{
			L->VehicleList->UpdateVehicleData(this, GetCachedDistanceAlongSpline(L->Spline), GetForwardSpeedMs(), VehicleLengthCm * 0.5f, TrailerRearExtraCm);
		}
	}
}
