// Replaces the stripped Blender 3D grass. The exporter cuts square patches out of the source's blade meshes (one
// set per family of blade materials: the lawn grass, the synthetic turf) and lists every lawn surface they grow on
// (lawns_manifest.json). This actor tiles each lawn with its family's patches on a world-aligned grid, one HISM per
// patch mesh, quarter patches along the edges, and feeds the cats' paw positions into MPC_CatWorld so blades bend
// underfoot.
#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "LawnGrassManager.generated.h"

class UHierarchicalInstancedStaticMeshComponent;
class UStaticMesh;
class UMaterialInterface;
class UMaterialParameterCollection;

/** One family of source blades (set by tools/ue_build_world.py from lawns_manifest.json). */
USTRUCT(BlueprintType)
struct FLawnGrassFamily
{
	GENERATED_BODY()
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Grass") FName Name;
	/** Full patches (PatchSize square) and the quarter patches for lawn edges. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Grass") TArray<TObjectPtr<UStaticMesh>> Patches;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Grass") TArray<TObjectPtr<UStaticMesh>> EdgePatches;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Grass") TObjectPtr<UMaterialInterface> Material;
	/** The lawn surfaces' materials: a trace that hits one of these is lawn of this family. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Grass") TArray<TObjectPtr<UMaterialInterface>> Surfaces;
	/** cm */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Grass") float PatchSize = 25.f;
};

UCLASS()
class CATSIMULATOR_API ALawnGrassManager : public AActor
{
	GENERATED_BODY()
public:
	ALawnGrassManager();

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Grass") TArray<FLawnGrassFamily> Families;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Grass") TObjectPtr<UMaterialParameterCollection> CatWorldMPC;
	/** Patches fade out between 80 % of this and this distance (cm); the flat lawn surface carries the look beyond. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Grass") float CullDistance = 6000.f;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Grass") int32 MaxInstances = 2000000;
	/** Grass is tiled only inside this box (the play area plus more than the draw distance); zero extent = all lawns.
	 *  The source's lawn material also covers the whole neighbourhood grade and its greenbelts (~200,000 m2). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Grass") FVector RegionCenter = FVector::ZeroVector;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Grass") FVector RegionExtent = FVector::ZeroVector;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Grass") int32 Seed = 7931;

	/** One HISM per patch mesh, made by Regenerate (saved with the map). */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Grass") TArray<TObjectPtr<UHierarchicalInstancedStaticMeshComponent>> PatchComponents;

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
	/** The family whose lawn the hit is (INDEX_NONE: not a lawn); Prefer breaks a tie between families that share
	 *  a physical material when the hit has no face index. */
	int32 LawnFamily(const FHitResult& Hit, int32 Prefer) const;
	UHierarchicalInstancedStaticMeshComponent* MakePatchComponent(UStaticMesh* Mesh, UMaterialInterface* Material, int32 Index);
	float WindTime = 0.f;
	bool bReducedDetail = false;
};
