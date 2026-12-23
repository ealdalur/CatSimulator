// Replaces the stripped Blender 3D grass: scatters SM_GrassTuft over every lawn in lawns_manifest.json with
// HISM (hero + neighbourhood), and feeds the cats' paw positions into MPC_CatWorld so blades bend underfoot.
#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "LawnGrassManager.generated.h"

class UHierarchicalInstancedStaticMeshComponent;
class UStaticMesh;
class UMaterialInterface;
class UMaterialParameterCollection;

UCLASS()
class CATSIMULATOR_API ALawnGrassManager : public AActor
{
	GENERATED_BODY()
public:
	ALawnGrassManager();

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Grass") TObjectPtr<UHierarchicalInstancedStaticMeshComponent> HeroGrass;
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Grass") TObjectPtr<UHierarchicalInstancedStaticMeshComponent> NeighborGrass;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Grass") TObjectPtr<UStaticMesh> TuftMesh;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Grass") TObjectPtr<UMaterialInterface> GrassMaterial;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Grass") TObjectPtr<UMaterialParameterCollection> CatWorldMPC;
	/** Tufts per square metre. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Grass") float HeroDensity = 14.f;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Grass") float NeighborDensity = 4.f;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Grass") int32 MaxInstances = 160000;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Grass") int32 Seed = 7931;

	/** Rebuild all instances from the manifest (editor: called by tools/ue_build_world.py). */
	UFUNCTION(CallInEditor, BlueprintCallable, Category = "Grass") void Regenerate();
	UFUNCTION(BlueprintPure, Category = "Grass") int32 GetNumInstances() const;
	/** Low graphics level: half the draw distance, no shadows, not in the ray-tracing scene. */
	void SetReducedDetail(bool bReduced);

	virtual void Tick(float DeltaSeconds) override;
	virtual bool ShouldTickIfViewportsOnly() const override { return false; }

protected:
	virtual void BeginPlay() override;

private:
	bool IsLawnHit(const FHitResult& Hit) const;
	float WindTime = 0.f;
	bool bReducedDetail = false;
	// the authored cull distances of HeroGrass [0] and NeighborGrass [1], restored when the level goes up again
	int32 FullCullStart[2] = { 0, 0 };
	int32 FullCullEnd[2] = { 0, 0 };
};
