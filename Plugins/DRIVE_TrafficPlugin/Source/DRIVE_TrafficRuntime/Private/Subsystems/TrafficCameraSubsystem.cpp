#include "Subsystems/TrafficCameraSubsystem.h"
#include "Camera/PlayerCameraManager.h"
#include "Components/PrimitiveComponent.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "GameFramework/DefaultPawn.h"
#include "GameFramework/FloatingPawnMovement.h"
#include "GameFramework/PlayerController.h"
#include "HAL/IConsoleManager.h"
#include "InputCoreTypes.h"

static TAutoConsoleVariable<int32> CVarDriveCamera(
	TEXT("drive.Camara"), 1,
	TEXT("Camara libre como la del visor IFC: rueda acerca al cursor, boton derecho orbita, rueda pulsada desplaza. 0 = la de Unreal."), ECVF_Default);

static TAutoConsoleVariable<float> CVarDriveCameraSpeed(
	TEXT("drive.Camara.Velocidad"), 1.f,
	TEXT("Multiplica la velocidad de vuelo y del zoom de la camara libre."), ECVF_Default);

namespace
{
	constexpr float OrbitDegreesPerPixel = 0.25f;
}

TStatId UTrafficCameraSubsystem::GetStatId() const
{
	RETURN_QUICK_DECLARE_CYCLE_STAT(UTrafficCameraSubsystem, STATGROUP_Tickables);
}

bool UTrafficCameraSubsystem::DoesSupportWorldType(const EWorldType::Type WorldType) const
{
	return WorldType == EWorldType::Game || WorldType == EWorldType::PIE;
}

bool UTrafficCameraSubsystem::IsEnabled()
{
	return CVarDriveCamera.GetValueOnGameThread() != 0;
}

void UTrafficCameraSubsystem::Start(APlayerController& PC)
{
	bActive = true;
	Controller = &PC;
	Pawn = PC.GetPawn();
	bOldCursor = PC.bShowMouseCursor;
	// La camara no es un cuerpo: los coches chocaban con ella y ella con las paredes.
	bOldCollision = Pawn->GetActorEnableCollision();
	Pawn->SetActorEnableCollision(false);
	PC.bShowMouseCursor = true;
	// La camara solo gira con la orbita, no al mover el raton.
	PC.SetIgnoreLookInput(true);
	FInputModeGameAndUI Mode;
	Mode.SetLockMouseToViewportBehavior(EMouseLockMode::DoNotLock);
	Mode.SetHideCursorDuringCapture(false);
	PC.SetInputMode(Mode);
	if (GEngine)
	{
		GEngine->AddOnScreenDebugMessage(0x64726976, 10.f, FColor(255, 220, 120),
			TEXT("Rueda: acercar.  Boton derecho: girar.  Rueda pulsada: desplazar.  WASD, Q y E: volar.  Mayus: mas rapido.  T: ver desde arriba"));
	}
}

void UTrafficCameraSubsystem::Stop()
{
	if (!bActive)
	{
		return;
	}
	bActive = bOrbiting = bPanning = false;
	if (APawn* P = Pawn.Get())
	{
		P->SetActorEnableCollision(bOldCollision);
	}
	if (APlayerController* PC = Controller.Get())
	{
		PC->bShowMouseCursor = bOldCursor;
		PC->SetIgnoreLookInput(false);
		PC->SetInputMode(FInputModeGameOnly());
	}
	Controller.Reset();
	Pawn.Reset();
}

void UTrafficCameraSubsystem::Tick(float DeltaTime)
{
	UWorld* W = GetWorld();
	APlayerController* PC = W ? W->GetFirstPlayerController() : nullptr;
	APawn* P = PC ? PC->GetPawn() : nullptr;
	// Solo la camara libre de Unreal: un coche, un personaje o un visor VR llevan sus propios mandos.
	const bool bWanted = IsEnabled() && P && P->IsA<ADefaultPawn>() && PC->IsLocalController() && PC->PlayerInput != nullptr;
	if (!bWanted || (bActive && (Pawn.Get() != P || Controller.Get() != PC)))
	{
		Stop();
	}
	if (!bWanted)
	{
		return;
	}
	if (!bActive)
	{
		Start(*PC);
	}

	if (PC->WasInputKeyJustPressed(EKeys::MouseScrollUp)) { Zoom(*PC, 1.f); }
	if (PC->WasInputKeyJustPressed(EKeys::MouseScrollDown)) { Zoom(*PC, -1.f); }
	const bool bShift = PC->IsInputKeyDown(EKeys::LeftShift) || PC->IsInputKeyDown(EKeys::RightShift);
	if (PC->WasInputKeyJustPressed(EKeys::RightMouseButton)) { BeginDrag(*PC, true); }
	if (PC->WasInputKeyJustPressed(EKeys::MiddleMouseButton)) { BeginDrag(*PC, bShift); }
	if (!PC->IsInputKeyDown(EKeys::RightMouseButton) && !PC->IsInputKeyDown(EKeys::MiddleMouseButton))
	{
		bOrbiting = bPanning = false;
	}
	UpdateDrag(*PC);
	if (PC->WasInputKeyJustPressed(EKeys::T))
	{
		// Desde arriba, sobre lo que se esta mirando.
		FVector Loc, Point;
		FRotator Rot;
		PC->GetPlayerViewPoint(Loc, Rot);
		const FVector Center = TraceVisible(Loc, Rot.Vector(), Point) ? Point : Loc + Rot.Vector() * PivotDistance;
		const float Height = FMath::Clamp((float)FVector::Dist(Loc, Center), 5000.f, 60000.f);
		P->SetActorLocation(Center + FVector(0.f, 0.f, Height));
		PC->SetControlRotation(FRotator(-89.5f, Rot.Yaw, 0.f));
		Pivot = Center;
		PivotDistance = Height;
	}
	UpdateFly(*PC, DeltaTime);
}

bool UTrafficCameraSubsystem::TraceVisible(const FVector& Origin, const FVector& Direction, FVector& OutPoint) const
{
	UWorld* W = GetWorld();
	FCollisionQueryParams Q(SCENE_QUERY_STAT(TrafficCamera), true, Pawn.Get());
	FVector From = Origin;
	const FVector End = Origin + Direction * 3.0e6;
	for (int32 Guard = 0; Guard < 12 && W; ++Guard)
	{
		FHitResult Hit;
		if (!W->LineTraceSingleByChannel(Hit, From, End, ECC_Visibility, Q))
		{
			return false;
		}
		const UPrimitiveComponent* C = Hit.GetComponent();
		if (C && C->IsVisible() && !C->bHiddenInGame && Hit.GetActor() && !Hit.GetActor()->IsHidden())
		{
			OutPoint = Hit.ImpactPoint;
			return true;
		}
		Q.AddIgnoredComponent(C);
		From = Hit.ImpactPoint;
	}
	return false;
}

bool UTrafficCameraSubsystem::CursorRay(const APlayerController& PC, FVector& Origin, FVector& Direction) const
{
	if (PC.DeprojectMousePositionToWorld(Origin, Direction))
	{
		return true;
	}
	FRotator Rot;
	PC.GetPlayerViewPoint(Origin, Rot);
	Direction = Rot.Vector();
	return false;
}

void UTrafficCameraSubsystem::BeginDrag(APlayerController& PC, bool bOrbit)
{
	APawn* P = Pawn.Get();
	if (!P || !PC.GetMousePosition(LastMouse.X, LastMouse.Y))
	{
		return;
	}
	// Se gira y se desplaza respecto a lo que hay bajo el cursor.
	FVector Origin, Dir, Point;
	CursorRay(PC, Origin, Dir);
	if (TraceVisible(Origin, Dir, Point))
	{
		Pivot = Point;
		PivotDistance = FVector::Dist(P->GetActorLocation(), Point);
	}
	else
	{
		Pivot = P->GetActorLocation() + PC.GetControlRotation().Vector() * PivotDistance;
	}
	bOrbiting = bOrbit;
	bPanning = !bOrbit;
}

void UTrafficCameraSubsystem::UpdateDrag(APlayerController& PC)
{
	APawn* P = Pawn.Get();
	FVector2D Mouse;
	if ((!bOrbiting && !bPanning) || !P || !PC.GetMousePosition(Mouse.X, Mouse.Y))
	{
		return;
	}
	const FVector2D Delta = Mouse - LastMouse;
	LastMouse = Mouse;
	if (Delta.IsNearlyZero())
	{
		return;
	}
	const FVector Loc = P->GetActorLocation();
	const FRotator Rot = PC.GetControlRotation();
	if (bOrbiting)
	{
		const FRotator New(FMath::Clamp(FRotator::NormalizeAxis(Rot.Pitch) - (float)Delta.Y * OrbitDegreesPerPixel, -89.5f, 89.5f),
			Rot.Yaw + (float)Delta.X * OrbitDegreesPerPixel, 0.f);
		P->SetActorLocation(Pivot + New.RotateVector(Rot.UnrotateVector(Loc - Pivot)));
		PC.SetControlRotation(New);
	}
	else
	{
		// El punto agarrado sigue al cursor.
		int32 SX = 0, SY = 0;
		PC.GetViewportSize(SX, SY);
		const float HalfFov = FMath::DegreesToRadians((PC.PlayerCameraManager ? PC.PlayerCameraManager->GetFOVAngle() : 90.f) * 0.5f);
		const float PerPixel = 2.f * FMath::Max(PivotDistance, 50.f) * FMath::Tan(HalfFov) / FMath::Max(SX, 1);
		const FRotationMatrix M(Rot);
		const FVector Move = (-M.GetUnitAxis(EAxis::Y) * Delta.X + M.GetUnitAxis(EAxis::Z) * Delta.Y) * PerPixel;
		P->SetActorLocation(Loc + Move);
		Pivot += Move;
	}
}

void UTrafficCameraSubsystem::Zoom(APlayerController& PC, float Direction)
{
	APawn* P = Pawn.Get();
	if (!P)
	{
		return;
	}
	FVector Origin, Dir, Point;
	CursorRay(PC, Origin, Dir);
	const float Distance = TraceVisible(Origin, Dir, Point) ? (float)FVector::Dist(Origin, Point) : PivotDistance;
	// Una fraccion de la distancia: de lejos avanza mucho, de cerca poco, y nunca se atraviesa.
	const float F = FMath::Clamp(0.2f * CVarDriveCameraSpeed.GetValueOnGameThread(), 0.05f, 0.6f);
	const float Step = Direction > 0.f ? Distance * F : -Distance * F / (1.f - F);
	P->SetActorLocation(P->GetActorLocation() + Dir * FMath::Sign(Step) * FMath::Max(FMath::Abs(Step), 10.f));
	PivotDistance = FMath::Max(Distance - Step, 50.f);
}

void UTrafficCameraSubsystem::UpdateFly(APlayerController& PC, float DeltaTime)
{
	APawn* P = Pawn.Get();
	UFloatingPawnMovement* Move = P ? Cast<UFloatingPawnMovement>(P->GetMovementComponent()) : nullptr;
	if (!Move)
	{
		return;
	}
	SpeedTimer -= DeltaTime;
	if (SpeedTimer <= 0.f)
	{
		SpeedTimer = 0.25f;
		// Segun lo lejos que esta lo que se mira y la altura sobre el suelo: rapido desde arriba, fino a pie de calle.
		const FVector Loc = P->GetActorLocation();
		FVector A, B;
		float D = PivotDistance;
		if (TraceVisible(Loc, PC.GetControlRotation().Vector(), A)) { D = FVector::Dist(Loc, A); }
		if (TraceVisible(Loc, FVector::DownVector, B)) { D = FMath::Min(D, FMath::Max(2.f * (float)(Loc.Z - B.Z), 3000.f)); }
		FlySpeed = FMath::Clamp(D * 0.9f, 1500.f, 60000.f);
	}
	const bool bShift = PC.IsInputKeyDown(EKeys::LeftShift) || PC.IsInputKeyDown(EKeys::RightShift);
	const float Speed = FlySpeed * CVarDriveCameraSpeed.GetValueOnGameThread() * (bShift ? 4.f : 1.f);
	Move->MaxSpeed = Speed;
	Move->Acceleration = Speed * 6.f;
	Move->Deceleration = Speed * 10.f;
}
