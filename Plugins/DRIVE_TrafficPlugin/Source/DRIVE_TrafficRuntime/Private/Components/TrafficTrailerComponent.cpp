#include "Components/TrafficTrailerComponent.h"

#include "Components/BoxComponent.h"
#include "Components/PoseableMeshComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Components/TrafficVehicleLightsComponent.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Objects/TrafficCar.h"

DEFINE_LOG_CATEGORY_STATIC(LogTrafficTrailer, Log, All);

int32 UTrafficTrailerComponent::NumTrailers = 0;

namespace
{
	/** Transformada del hueso en la pose de referencia, en espacio de la malla. */
	bool FindRefBone(const USkeletalMesh* Mesh, const FName Bone, FTransform& Out)
	{
		if (!Mesh)
		{
			return false;
		}
		const FReferenceSkeleton& Ref = Mesh->GetRefSkeleton();
		int32 Index = Ref.FindBoneIndex(Bone);
		if (Index == INDEX_NONE)
		{
			return false;
		}
		Out = FTransform::Identity;
		while (Index != INDEX_NONE)
		{
			Out = Out * Ref.GetRefBonePose()[Index];
			Index = Ref.GetParentIndex(Index);
		}
		return true;
	}
}

UTrafficTrailerComponent::UTrafficTrailerComponent()
{
	PrimaryComponentTick.bCanEverTick = true;
	// Despues de la fisica: el camion ya esta en su sitio de este frame.
	PrimaryComponentTick.TickGroup = TG_PostPhysics;
	bWantsInitializeComponent = true;
}

void UTrafficTrailerComponent::InitializeComponent()
{
	Super::InitializeComponent();

	// Antes de los BeginPlay: el componente de luces busca ahi las mallas con el tag TrafficVisual.
	UWorld* World = GetWorld();
	Car = Cast<ATrafficCar>(GetOwner());
	if (!World || !World->IsGameWorld() || !Car.IsValid())
	{
		return;
	}
	// Diagnostico: -TrafficNoTrailer deja el camion sin remolque.
	if (FParse::Param(FCommandLine::Get(), TEXT("TrafficNoTrailer")))
	{
		SetComponentTickEnabled(false);
		return;
	}
	bReady = ReadGeometry();
	if (!bReady)
	{
		UE_LOG(LogTrafficTrailer, Warning, TEXT("%s: remolque sin geometria valida (mallas o huesos %s / %s); no se crea."),
			*GetOwner()->GetName(), *TruckHitchBone.ToString(), *TrailerHitchBone.ToString());
		SetComponentTickEnabled(false);
		return;
	}
	CreateParts();
	++NumTrailers;
	bCounted = true;
}

void UTrafficTrailerComponent::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	if (bCounted)
	{
		bCounted = false;
		--NumTrailers;
	}
	if (ATrafficCar* C = Car.Get())
	{
		C->TrailerRearExtraCm = 0.f;
	}
	Super::EndPlay(EndPlayReason);
}

bool UTrafficTrailerComponent::ReadGeometry()
{
	const USkeletalMeshComponent* TruckMesh = Car.IsValid() ? Car->GetMesh() : nullptr;
	FTransform T;
	if (!TruckMesh || !BodyMesh || !FindRefBone(TruckMesh->GetSkeletalMeshAsset(), TruckHitchBone, T))
	{
		return false;
	}
	HitchOnTruck = T.GetLocation();
	if (!FindRefBone(WheelMesh, TrailerHitchBone, T))
	{
		return false;
	}
	HitchOnTrailer = T.GetLocation();

	WheelBones.Reset();
	FVector Sum = FVector::ZeroVector;
	const FReferenceSkeleton& Ref = WheelMesh->GetRefSkeleton();
	for (int32 i = 0; i < Ref.GetNum(); ++i)
	{
		const FName Bone = Ref.GetBoneName(i);
		if (Bone.ToString().StartsWith(WheelBonePrefix) && FindRefBone(WheelMesh, Bone, T))
		{
			FWheel W;
			W.Bone = Bone;
			W.RefRotation = T.GetRotation();
			WheelBones.Add(W);
			Sum += T.GetLocation();
		}
	}
	if (WheelBones.Num() == 0)
	{
		return false;
	}
	const FVector MeanAxle = Sum / WheelBones.Num();
	WheelRadiusCm = FMath::Max(10.f, (float)MeanAxle.Z);   // el suelo de la malla esta en z = 0
	AxleGround = FVector(MeanAxle.X, 0.f, 0.f);
	BodyBox = BodyMesh->GetBoundingBox();
	return HitchOnTrailer.X - AxleGround.X > 100.f;
}

void UTrafficTrailerComponent::CreateParts()
{
	AActor* Owner = GetOwner();
	USceneComponent* Root = Owner->GetRootComponent();

	auto Setup = [&](USceneComponent* C)
	{
		C->SetupAttachment(Root);
		// Posicion propia: no hereda el movimiento del camion (pero si su visibilidad y su destruccion).
		C->SetUsingAbsoluteLocation(true);
		C->SetUsingAbsoluteRotation(true);
		C->SetUsingAbsoluteScale(true);
		C->SetMobility(EComponentMobility::Movable);
		C->RegisterComponent();
		Owner->AddInstanceComponent(C);
	};

	Body = NewObject<UStaticMeshComponent>(Owner, TEXT("TrailerBody"));
	Body->SetStaticMesh(BodyMesh);
	Body->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	Body->ComponentTags.Add(UTrafficVehicleLightsComponent::VisualTag);
	Setup(Body);

	Wheels = NewObject<UPoseableMeshComponent>(Owner, TEXT("TrailerWheels"));
	Wheels->SetSkinnedAssetAndUpdate(WheelMesh);
	Wheels->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	Setup(Wheels);

	const float FrontX = FMath::Max((float)BodyBox.Min.X + 100.f, (float)HitchOnTrailer.X - CollisionStartBehindHitchCm);
	const FVector Min(BodyBox.Min.X, BodyBox.Min.Y, CollisionBottomCm);
	const FVector Max(FrontX, BodyBox.Max.Y, BodyBox.Max.Z);
	Box = NewObject<UBoxComponent>(Owner, TEXT("TrailerBox"));
	Box->SetBoxExtent(0.5f * (Max - Min));
	Box->BodyInstance.bAutoWeld = false;
	Box->SetCollisionObjectType(ECC_Vehicle);
	Box->SetCollisionEnabled(ECollisionEnabled::QueryAndPhysics);
	Box->SetCollisionResponseToAllChannels(ECR_Ignore);
	Box->SetCollisionResponseToChannel(ECC_Vehicle, ECR_Block);
	Box->SetCollisionResponseToChannel(ECC_PhysicsBody, ECR_Block);
	Box->SetCollisionResponseToChannel(ECC_Pawn, ECR_Block);
	Box->SetCollisionResponseToChannel(ECC_Visibility, ECR_Block);
	Box->SetGenerateOverlapEvents(false);
	Box->SetCanEverAffectNavigation(false);
	Setup(Box);

	RearFromTruckCenterCm = -HitchOnTruck.X + (HitchOnTrailer.X - BodyBox.Min.X);
	if (ATrafficCar* C = Car.Get())
	{
		C->TrailerComponent = this;
	}
	UpdateRearExtra();
	UE_LOG(LogTrafficTrailer, Log, TEXT("%s: remolque de %.0f cm, enganche a %.0f cm del eje, trasera a %.0f cm del centro del camion."),
		*Owner->GetName(), BodyBox.GetSize().X, HitchOnTrailer.X - AxleGround.X, RearFromTruckCenterCm);
}

void UTrafficTrailerComponent::UpdateRearExtra()
{
	// Lo que el conjunto sobresale por detras respecto al camion solo (los demas lo ven como parte del vehiculo).
	if (ATrafficCar* C = Car.Get())
	{
		C->TrailerRearExtraCm = FMath::Max(0.f, RearFromTruckCenterCm - C->GetHalfVehicleLengthCm());
	}
}

FVector UTrafficTrailerComponent::GetHitchWorld() const
{
	const USkeletalMeshComponent* Mesh = Car.IsValid() ? Car->GetMesh() : nullptr;
	return Mesh ? Mesh->GetComponentTransform().TransformPosition(HitchOnTruck) : FVector::ZeroVector;
}

bool UTrafficTrailerComponent::TraceGround(const FVector& At, FVector& OutPoint, FVector& OutNormal) const
{
	const UWorld* World = GetWorld();
	if (!World)
	{
		return false;
	}
	// Desde poco por encima del suelo esperado, para no dar en el techo de un tunel.
	FCollisionQueryParams Params(SCENE_QUERY_STAT(TrafficTrailerGround), false, GetOwner());
	FCollisionObjectQueryParams Objects;
	Objects.AddObjectTypesToQuery(ECC_WorldStatic);
	FHitResult Hit;
	if (!World->LineTraceSingleByObjectType(Hit, At + FVector(0.f, 0.f, 150.f), At - FVector(0.f, 0.f, 800.f), Objects, Params))
	{
		return false;
	}
	OutPoint = Hit.ImpactPoint;
	OutNormal = Hit.ImpactNormal.Z > 0.3f ? Hit.ImpactNormal.GetSafeNormal() : FVector::UpVector;
	return true;
}

void UTrafficTrailerComponent::AlignBehindTruck()
{
	if (!bReady || !Car.IsValid())
	{
		return;
	}
	UpdateRearExtra();   // el largo del camion se mide en su BeginPlay, despues de crear el remolque
	const FVector Hitch = GetHitchWorld();
	const FVector Fwd = Car->GetActorForwardVector().GetSafeNormal2D();
	const float Len = HitchOnTrailer.X - AxleGround.X;
	AxlePoint = Hitch - Fwd * Len;
	AxlePoint.Z = Hitch.Z - HitchOnTrailer.Z;
	LastHitch = Hitch;
	GroundTraceTimer = 0.f;
	bHasPose = true;
	ApplyPose(0.f, true);
}

void UTrafficTrailerComponent::ApplyPose(float DeltaTime, bool bSnap)
{
	const FVector Hitch = GetHitchWorld();
	const float Len = HitchOnTrailer.X - AxleGround.X;

	// 1) Plano: el eje no patina de lado, asi que siempre avanza hacia el enganche (tractriz).
	FVector Dir = (Hitch - AxlePoint).GetSafeNormal2D();
	const FVector TruckFwd = Car->GetActorForwardVector().GetSafeNormal2D();
	if (Dir.IsNearlyZero())
	{
		Dir = TruckFwd;
	}
	float Angle = FMath::RadiansToDegrees(FMath::Atan2(FVector::CrossProduct(Dir, TruckFwd).Z, FVector::DotProduct(Dir, TruckFwd)));
	if (FMath::Abs(Angle) > MaxArticulationDeg)
	{
		// Tope: el remolque gira con el camion sin cerrarse mas.
		Angle = FMath::Sign(Angle) * MaxArticulationDeg;
		Dir = FRotator(0.f, -Angle, 0.f).RotateVector(TruckFwd);
	}
	ArticulationDeg = Angle;
	const FVector OldAxle = AxlePoint;
	AxlePoint = FVector(Hitch.X - Dir.X * Len, Hitch.Y - Dir.Y * Len, AxlePoint.Z);
	RolledCm = FVector::DotProduct(AxlePoint - OldAxle, Dir);

	// 2) Suelo bajo los ejes (trazado cada 0,1 s; entre medias, el plano de la ultima vez).
	GroundTraceTimer -= DeltaTime;
	if (bSnap || GroundTraceTimer <= 0.f)
	{
		GroundTraceTimer = 0.1f;
		FVector P, N;
		if (TraceGround(AxlePoint, P, N))
		{
			GroundPoint = P;
			GroundNormal = N;
		}
		else if (bSnap)
		{
			GroundPoint = AxlePoint;
			GroundNormal = FVector::UpVector;
		}
	}
	const float PlaneZ = GroundPoint.Z - (GroundNormal.X * (AxlePoint.X - GroundPoint.X) + GroundNormal.Y * (AxlePoint.Y - GroundPoint.Y)) / GroundNormal.Z;
	const float Alpha = bSnap ? 1.f : 1.f - FMath::Exp(-12.f * DeltaTime);
	SmoothedGroundZ = FMath::Lerp(SmoothedGroundZ, PlaneZ, Alpha);
	SmoothedNormal = FMath::Lerp(SmoothedNormal, GroundNormal, Alpha).GetSafeNormal();
	AxlePoint.Z = SmoothedGroundZ;

	// 3) Cabeceo: la linea suelo del eje -> enganche de la malla coincide con la del mundo. Balanceo: el del suelo.
	const FVector Local = HitchOnTrailer - AxleGround;
	const float LocalAngle = FMath::Atan2(Local.Z, Local.X);
	const float WorldAngle = FMath::Atan2(Hitch.Z - AxlePoint.Z, FMath::Max(1.f, (float)FVector::Dist2D(Hitch, AxlePoint)));
	const float PitchDeg = FMath::Clamp(FMath::RadiansToDegrees(WorldAngle - LocalAngle), -20.f, 20.f);
	const FVector Forward = FRotator(PitchDeg, Dir.Rotation().Yaw, 0.f).Vector();
	const FQuat Rotation = FRotationMatrix::MakeFromXZ(Forward, SmoothedNormal).ToQuat();
	const FVector Location = Hitch - Rotation.RotateVector(HitchOnTrailer);

	Body->SetWorldLocationAndRotation(Location, Rotation);
	Wheels->SetWorldLocationAndRotation(Location, Rotation);
	const FVector BoxCenter(
		0.5f * (BodyBox.Min.X + FMath::Max((float)BodyBox.Min.X + 100.f, (float)HitchOnTrailer.X - CollisionStartBehindHitchCm)),
		0.5f * (BodyBox.Min.Y + BodyBox.Max.Y),
		0.5f * (CollisionBottomCm + BodyBox.Max.Z));
	// Salto de pool: sin barrido y como teletransporte, para no lanzar a los coches que haya en medio.
	Box->SetWorldLocationAndRotation(Location + Rotation.RotateVector(BoxCenter), Rotation, false, nullptr,
		bSnap ? ETeleportType::TeleportPhysics : ETeleportType::None);
}

void UTrafficTrailerComponent::SpinWheels(float DeltaTime)
{
	if (FMath::Abs(RolledCm) < 0.01f)
	{
		return;
	}
	WheelAngleDeg = FMath::Fmod(WheelAngleDeg + FMath::RadiansToDegrees(RolledCm / WheelRadiusCm), 360.f);
	const FQuat Spin = FRotator(-WheelAngleDeg, 0.f, 0.f).Quaternion();
	for (const FWheel& W : WheelBones)
	{
		Wheels->SetBoneRotationByName(W.Bone, (Spin * W.RefRotation).Rotator(), EBoneSpaces::ComponentSpace);
	}
}

void UTrafficTrailerComponent::TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction)
{
	Super::TickComponent(DeltaTime, TickType, ThisTickFunction);

	const ATrafficCar* C = Car.Get();
	if (!bReady || !C || !C->IsPoolActive())
	{
		// En el pool: al volver a salir se colocara recto.
		bHasPose = false;
		return;
	}
	const FVector Hitch = GetHitchWorld();
	if (!bHasPose || FVector::DistSquared(Hitch, LastHitch) > FMath::Square(TeleportDistanceCm))
	{
		AlignBehindTruck();
		return;
	}
	LastHitch = Hitch;
	ApplyPose(FMath::Min(DeltaTime, 0.1f), false);

	// Las ruedas solo si se ven.
	if (Body->WasRecentlyRendered(0.5f))
	{
		SpinWheels(DeltaTime);
	}
}

bool UTrafficTrailerComponent::GetTrailerFootprint(FVector& OutCenter, FVector& OutForward, float& OutHalfLengthCm) const
{
	if (!bReady || !bHasPose || !Body)
	{
		return false;
	}
	const FTransform& T = Body->GetComponentTransform();
	OutForward = T.GetUnitAxis(EAxis::X).GetSafeNormal2D();
	OutCenter = T.TransformPosition(FVector(BodyBox.GetCenter().X, 0.f, 0.f));
	OutHalfLengthCm = 0.5f * BodyBox.GetSize().X;
	return true;
}
