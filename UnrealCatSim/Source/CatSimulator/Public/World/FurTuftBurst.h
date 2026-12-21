// Fur-tuft burst for fights: drifting, fluttering tufts in both coat colours that settle on the floor.
// Uses /Game/FX/NS_FurTufts (Niagara, user params ColorA/ColorB/Count/Direction) when present,
// otherwise a self-simulated instanced-mesh burst with identical behaviour.
#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "FurTuftBurst.generated.h"

class UInstancedStaticMeshComponent;
class UMaterialInstanceDynamic;

UCLASS(NotPlaceable)
class CATSIMULATOR_API AFurTuftBurst : public AActor
{
	GENERATED_BODY()
public:
	AFurTuftBurst();

	static void Spawn(UWorld* World, const FVector& Location, const FVector& Direction, const FLinearColor& ColorA, const FLinearColor& ColorB, int32 Count);
	/** Creates idle, hidden bursts up front (during the loading screen) so a fight never spawns actors,
	 *  components or material instances mid-game. Bursts are reused, never destroyed. */
	static void Prewarm(UWorld* World, int32 Num);
	static int32 NumBurstsSpawned;
	/** Diagnostics: busy / hidden / instance counts / render proxies. */
	FString DebugState() const;

	virtual void Tick(float DeltaSeconds) override;

private:
	void Init(const FVector& Direction, const FLinearColor& A, const FLinearColor& B, int32 Count);
	void MakeMaterials();
	void Release();
	static AFurTuftBurst* SpawnIdle(UWorld* World);

	struct FTuft
	{
		FVector P;
		FVector V;
		FRotator R;
		FRotator W;
		float Life;
		float MaxLife;
		float Phase;
		float Size;
		int32 Set;
		int32 Instance;
		bool bLanded;
	};

	UPROPERTY() TObjectPtr<UInstancedStaticMeshComponent> SetA;
	UPROPERTY() TObjectPtr<UInstancedStaticMeshComponent> SetB;
	UPROPERTY() TObjectPtr<UMaterialInstanceDynamic> MatA;
	UPROPERTY() TObjectPtr<UMaterialInstanceDynamic> MatB;
	bool bBusy = false;
	TArray<FTuft> Tufts;
	float FloorZ = -1.0e9f;
	float Age = 0.f;
};
