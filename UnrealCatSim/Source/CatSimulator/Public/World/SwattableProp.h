// Small physics prop a cat can knock off shelves: sleeping Chaos body, CCD, hit-notify modal impact audio.
#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "CatTypes.h"
#include "SwattableProp.generated.h"

class UStaticMeshComponent;

UCLASS()
class CATSIMULATOR_API ASwattableProp : public AActor, public ICatInteractable
{
	GENERATED_BODY()
public:
	ASwattableProp();

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Prop") TObjectPtr<UStaticMeshComponent> Mesh;
	/** The prop's glass parts as a separate all-translucent mesh (Lumen's ray masks are per mesh). Rides on the
	 *  simulated body; no collision of its own. */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Prop") TObjectPtr<UStaticMeshComponent> GlassPart;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Prop") FName PropId;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Prop") FName Category;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Prop") float MassKg = 0.3f;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Prop") ECatImpactMaterial ImpactMaterial = ECatImpactMaterial::Default;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Prop") float SizeCm = 15.f;

	/** Map manifest category -> mass (kg) and impact material. */
	static void CategoryDefaults(FName Category, float& OutMassKg, ECatImpactMaterial& OutMaterial);
	/** Apply category, mass and physics settings (called by the world builder and at BeginPlay). */
	UFUNCTION(BlueprintCallable, Category = "Prop") void ConfigureProp(FName InPropId, FName InCategory, float InMassKg, float InSizeCm);

	virtual int32 GetSwipePriority() const override { return 4; }
	virtual bool HandlePawSwipe(ACatCharacter* Swiper, const FVector& PawLocation, const FVector& SwipeDirection) override;

	bool WasKnockedOff() const { return bKnockedOff; }
	/** Teleport back to the placed (rest) transform, at rest and asleep, as if never touched. */
	UFUNCTION(BlueprintCallable, Category = "Prop") void ResetToRest();
	/** Glass part collision per cat.CollisionFixes: welded into the prop's body (solid) or none (the old behaviour). */
	void ApplyCollisionFixes();
	/** Moved off its placed transform (or still moving). */
	bool IsAwayFromRest() const;
	int32 NumImpacts = 0;
	static int32 NumKnockedOffTotal;

	virtual void Tick(float DeltaSeconds) override;

protected:
	virtual void BeginPlay() override;

private:
	UFUNCTION() void OnPropHit(UPrimitiveComponent* HitComp, AActor* Other, UPrimitiveComponent* OtherComp, FVector NormalImpulse, const FHitResult& Hit);
	void ApplyPhysicsSettings();

	FVector RestLocation = FVector::ZeroVector;
	FTransform RestTransform = FTransform::Identity;
	double LastImpactTime = -1.0;
	bool bKnockedOff = false;
	TWeakObjectPtr<ACatCharacter> LastSwiper;
};
