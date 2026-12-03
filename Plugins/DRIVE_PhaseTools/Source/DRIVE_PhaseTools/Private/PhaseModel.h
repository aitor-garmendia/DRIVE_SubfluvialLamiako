// Fases de obra: cada actor lleva su fase como etiqueta ("Fase 1", "Fase Final"...). Aqui se leen, se asignan y se aplican.
#pragma once

#include "CoreMinimal.h"

class AActor;
class UWorld;

struct FPhaseInfo
{
	FName Tag;
	int32 Actors = 0;
	int32 Meshes = 0;
	int32 Shown = 0;
	bool bWanted = true;
};

enum class EPhaseIssue : uint8 { InvisibleCollision, TwoPhases, Overlap };

struct FPhaseIssue
{
	EPhaseIssue Type = EPhaseIssue::InvisibleCollision;
	TWeakObjectPtr<AActor> A;
	TWeakObjectPtr<AActor> B;
	FString Text;
};

namespace PhaseModel
{
	/** El usuario ya ha cambiado las fases desde que se abrio el mapa. */
	extern bool bTouchedByUser;

	bool IsPhaseTag(const FName& Tag);
	TArray<FName> PhasesOf(const AActor& Actor);
	/** Carpeta del IFC (o grupo de mallas) de la que viene: /Game/IFC/<esto>/... */
	FString SourceOf(const AActor& Actor);
	bool IsShown(const AActor& Actor);
	bool Collides(const AActor& Actor);

	/** Fases del mapa, mas las que el usuario acaba de crear y aun no tienen piezas. */
	TArray<FPhaseInfo> Read(UWorld* World, const TArray<FName>& Extra, int32& OutWithoutPhase);

	/** Muestra las fases pedidas y oculta las demas. bPermanent: tambien en partida y con su colision (cambia el mapa); si no,
	 *  solo en el editor y sin guardar nada. Las piezas sin fase no se tocan. Devuelve cuantas piezas han cambiado. */
	int32 Apply(UWorld* World, const TSet<FName>& Wanted, bool bPermanent);

	/** Recuerda las fases elegidas para este mapa y, al abrirlo, las vuelve a aplicar en la vista (no cambia el mapa). */
	void Remember(UWorld* World, const TSet<FName>& Wanted);
	bool Recall(UWorld* World, TSet<FName>& OutWanted);

	/** Pone la fase (None = quitarla) a los actores y a lo que llevan colgado. Devuelve cuantos han cambiado. */
	int32 Assign(const TArray<AActor*>& Actors, FName Phase);

	TArray<FPhaseIssue> FindIssues(UWorld* World, bool bOverlaps);

	/** Quita la colision a los actores. */
	int32 RemoveCollision(const TArray<AActor*>& Actors);
}
