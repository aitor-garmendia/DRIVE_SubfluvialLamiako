// Herramientas de editor sobre los Blueprints de coche del trafico.
//
// drive.Trafico.QuitarTickCoches [aplicar] [carpeta]
//   Quita de cada Blueprint de coche el Event Tick que encendia la luz de emergencia (EmergencyState -> Set Visibility
//   de EmerencySphere y EmergencyLight). Desde el 2026-12-05 eso lo hace ATrafficCar::UpdateEmergencyVisuals en C++ solo
//   cuando cambia el estado; el Tick costaba 1,1-1,9 ms por fotograma con ~300 coches.
//   Sin "aplicar" solo dice que haria. Solo borra si lo que cuelga del Tick son exactamente esos nodos; si hay algo mas,
//   no toca ese Blueprint y lo dice. Compila y guarda cada uno; si no compila, no lo guarda.
//   Carpeta por defecto: /Game/TrafficSystem/Blueprints/Vehicle. Haz copia de los .uasset antes (Content no esta en git).

#include "Algo/AnyOf.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "Engine/Blueprint.h"
#include "EdGraph/EdGraph.h"
#include "EdGraph/EdGraphPin.h"
#include "FileHelpers.h"
#include "HAL/IConsoleManager.h"
#include "K2Node_CallFunction.h"
#include "K2Node_CommutativeAssociativeBinaryOperator.h"
#include "K2Node_EnumEquality.h"
#include "K2Node_Event.h"
#include "K2Node_IfThenElse.h"
#include "K2Node_VariableGet.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "Modules/ModuleManager.h"

namespace
{
	bool IsAllowedTickNode(const UEdGraphNode* N)
	{
		if (const UK2Node_CallFunction* F = Cast<UK2Node_CallFunction>(N))
		{
			if (Cast<UK2Node_CommutativeAssociativeBinaryOperator>(N))
			{
				return true;   // el OR
			}
			return F->FunctionReference.GetMemberName() == TEXT("SetVisibility");
		}
		if (const UK2Node_VariableGet* V = Cast<UK2Node_VariableGet>(N))
		{
			const FName Var = V->VariableReference.GetMemberName();
			return Var == TEXT("EmergencyState") || Var == TEXT("EmerencySphere") || Var == TEXT("EmergencyLight");
		}
		return Cast<UK2Node_Event>(N) || Cast<UK2Node_IfThenElse>(N) || Cast<UK2Node_EnumEquality>(N);
	}

	/** Nodos que cuelgan del Event Tick: los que se ejecutan desde el y los puros que solo los alimentan a ellos. */
	void CollectTickNodes(UK2Node_Event* Tick, TSet<UEdGraphNode*>& Out)
	{
		TArray<UEdGraphNode*> Stack = { Tick };
		while (Stack.Num())
		{
			UEdGraphNode* N = Stack.Pop();
			if (!N || Out.Contains(N))
			{
				continue;
			}
			Out.Add(N);
			for (UEdGraphPin* P : N->Pins)
			{
				if (P->Direction == EGPD_Output && P->PinType.PinCategory == TEXT("exec"))
				{
					for (UEdGraphPin* L : P->LinkedTo) { Stack.Add(L->GetOwningNode()); }
				}
			}
		}
		// Entradas de datos (hacia atras), hasta que no se anada nada.
		bool bAdded = true;
		while (bAdded)
		{
			bAdded = false;
			for (UEdGraphNode* N : TArray<UEdGraphNode*>(Out.Array()))
			{
				for (UEdGraphPin* P : N->Pins)
				{
					if (P->Direction != EGPD_Input || P->PinType.PinCategory == TEXT("exec"))
					{
						continue;
					}
					for (UEdGraphPin* L : P->LinkedTo)
					{
						UEdGraphNode* Src = L->GetOwningNode();
						if (Src && !Out.Contains(Src))
						{
							Out.Add(Src);
							bAdded = true;
						}
					}
				}
			}
		}
	}

	/** Ningun nodo del conjunto puede estar conectado a algo de fuera (seria un nodo compartido con otra logica). */
	bool IsSelfContained(const TSet<UEdGraphNode*>& Nodes)
	{
		for (const UEdGraphNode* N : Nodes)
		{
			for (const UEdGraphPin* P : N->Pins)
			{
				for (const UEdGraphPin* L : P->LinkedTo)
				{
					if (!Nodes.Contains(L->GetOwningNode()))
					{
						return false;
					}
				}
			}
		}
		return true;
	}

	void RemoveCarTicks(const TArray<FString>& Args)
	{
		const bool bApply = Args.Contains(TEXT("aplicar"));
		FString Folder = TEXT("/Game/TrafficSystem/Blueprints/Vehicle");
		for (const FString& A : Args)
		{
			if (A.StartsWith(TEXT("/Game"))) { Folder = A; }
		}

		IAssetRegistry& Registry = FModuleManager::LoadModuleChecked<FAssetRegistryModule>("AssetRegistry").Get();
		TArray<FAssetData> Assets;
		Registry.GetAssetsByPath(FName(*Folder), Assets, false);

		int32 Done = 0, Skipped = 0, Without = 0;
		TArray<UPackage*> ToSave;
		for (const FAssetData& AD : Assets)
		{
			UBlueprint* BP = Cast<UBlueprint>(AD.GetAsset());
			if (!BP)
			{
				continue;
			}
			UK2Node_Event* Tick = nullptr;
			for (UEdGraph* G : BP->UbergraphPages)
			{
				for (UEdGraphNode* N : G->Nodes)
				{
					UK2Node_Event* E = Cast<UK2Node_Event>(N);
					if (E && E->EventReference.GetMemberName() == TEXT("ReceiveTick"))
					{
						Tick = E;
					}
				}
			}
			if (!Tick)
			{
				++Without;
				UE_LOG(LogTemp, Display, TEXT("QUITAR_TICK %s: sin Event Tick"), *BP->GetName());
				continue;
			}
			TSet<UEdGraphNode*> Nodes;
			CollectTickNodes(Tick, Nodes);
			FString Bad;
			for (const UEdGraphNode* N : Nodes)
			{
				if (!IsAllowedTickNode(N)) { Bad += N->GetNodeTitle(ENodeTitleType::ListView).ToString() + TEXT("; "); }
			}
			const bool bSetVis = Algo::AnyOf(Nodes, [](const UEdGraphNode* N) { return Cast<UK2Node_CallFunction>(N) && !Cast<UK2Node_CommutativeAssociativeBinaryOperator>(N); });
			if (!Bad.IsEmpty() || !bSetVis || !IsSelfContained(Nodes))
			{
				++Skipped;
				UE_LOG(LogTemp, Warning, TEXT("QUITAR_TICK %s: NO se toca (%d nodos; distintos de lo esperado: %s%s)"), *BP->GetName(), Nodes.Num(),
					Bad.IsEmpty() ? TEXT("ninguno") : *Bad, IsSelfContained(Nodes) ? TEXT("") : TEXT(" conectados a otra logica"));
				continue;
			}
			if (!bApply)
			{
				UE_LOG(LogTemp, Display, TEXT("QUITAR_TICK %s: se quitarian %d nodos"), *BP->GetName(), Nodes.Num());
				++Done;
				continue;
			}
			BP->Modify();
			for (UEdGraphNode* N : Nodes)
			{
				FBlueprintEditorUtils::RemoveNode(BP, N, true);
			}
			FBlueprintEditorUtils::MarkBlueprintAsStructurallyModified(BP);
			FKismetEditorUtilities::CompileBlueprint(BP);
			if (BP->Status == BS_Error)
			{
				++Skipped;
				UE_LOG(LogTemp, Error, TEXT("QUITAR_TICK %s: no compila tras quitar el Tick; NO se guarda (cierra sin guardar o restaura la copia)"), *BP->GetName());
				continue;
			}
			ToSave.Add(BP->GetOutermost());
			++Done;
			UE_LOG(LogTemp, Display, TEXT("QUITAR_TICK %s: quitados %d nodos, compila bien"), *BP->GetName(), Nodes.Num());
		}
		const bool bSaved = ToSave.IsEmpty() || UEditorLoadingAndSavingUtils::SavePackages(ToSave, false);
		UE_LOG(LogTemp, Display, TEXT("QUITAR_TICK FIN: %s %d, sin tocar %d, sin Tick %d%s"), bApply ? TEXT("quitados") : TEXT("se quitarian"),
			Done, Skipped, Without, bApply ? (bSaved ? TEXT(", guardados") : TEXT(", FALLO AL GUARDAR")) : TEXT(" (prueba: pon 'aplicar' para hacerlo)"));
	}
}

static FAutoConsoleCommand CmdRemoveCarTicks(TEXT("drive.Trafico.QuitarTickCoches"),
	TEXT("Quita de los Blueprints de coche el Event Tick de la luz de emergencia (ya lo hace el C++). Sin 'aplicar' solo informa."),
	FConsoleCommandWithArgsDelegate::CreateStatic(&RemoveCarTicks));
