// Container actor for UInstancedStaticMeshComponent groups (neighbour houses, furniture kits, parked cars
// with NumCustomDataFloats = 3 paint colours). Populated by tools/ue_build_world.py.
#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "CatInstancedGroup.generated.h"

class UInstancedStaticMeshComponent;
class UStaticMesh;

UCLASS()
class CATSIMULATOR_API ACatInstancedGroup : public AActor
{
	GENERATED_BODY()
public:
	ACatInstancedGroup();

	/**
	 * Adds one ISM component for Mesh with the given world transforms.
	 * CustomData is laid out per instance (NumCustomFloats values each), e.g. RGB car paint.
	 */
	UFUNCTION(BlueprintCallable, Category = "Instancing")
	UInstancedStaticMeshComponent* AddInstancedMesh(UStaticMesh* Mesh, const TArray<FTransform>& Transforms, const TArray<float>& CustomData,
		int32 NumCustomFloats, bool bCollision, float CullDistance);

	UFUNCTION(BlueprintPure, Category = "Instancing") int32 GetTotalInstances() const;
	UFUNCTION(BlueprintPure, Category = "Instancing") int32 GetNumGroups() const { return Groups.Num(); }

private:
	UPROPERTY(VisibleAnywhere, Category = "Instancing") TArray<TObjectPtr<UInstancedStaticMeshComponent>> Groups;
};
