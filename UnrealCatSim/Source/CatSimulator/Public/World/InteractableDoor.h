// Swipe-able doors: hinged (swing ~85 deg away from the cat over 0.55 s), sliding, and the overhead garage door.
// The leaf mesh is authored in door-local space: hinge at the origin, leaf extending along +X (exporter contract).
#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "CatTypes.h"
#include "InteractableDoor.generated.h"

class UStaticMeshComponent;

UENUM(BlueprintType)
enum class ECatDoorType : uint8
{
	Hinged,
	Sliding,
	Overhead
};

UCLASS()
class CATSIMULATOR_API AInteractableDoor : public AActor, public ICatInteractable
{
	GENERATED_BODY()
public:
	AInteractableDoor();

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Door") TObjectPtr<UStaticMeshComponent> Leaf;
	/** The leaf's glass as a separate all-translucent mesh (ray-tracing instance masks are per mesh: glass merged
	 *  into the leaf was traced as opaque by Lumen). Moves with the leaf; solid like the leaf, no opaque shadow. */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Door") TObjectPtr<UStaticMeshComponent> LeafGlass;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Door") FName DoorId;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Door") FText Label;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Door") ECatDoorType DoorType = ECatDoorType::Hinged;
	/** Hinged: yaw (deg) of the closed leaf; the actor sits at the hinge. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Door") float ClosedYaw = 0.f;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Door") float OpenAngleMax = 85.f;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Door") float OpenDuration = 0.55f;
	/** Hinged: 0 = open away from the swiping cat; +1/-1 forces a swing direction (real door stops). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Door") int32 PreferredOpenSign = 0;
	/** Starting angle (deg, hinged) or fraction (sliding / overhead). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Door") float InitialOpen = 0.f;
	/** Sliding: world direction and travel (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Door") FVector SlideDirection = FVector(1, 0, 0);
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Door") float SlideTravel = 100.f;
	/** Overhead: direction the bottom edge swings toward when opening (into the garage). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Door") FVector OverheadInward = FVector(0, -1, 0);

	UFUNCTION(BlueprintCallable, Category = "Door") void Open(const FVector& AwayFrom);
	UFUNCTION(BlueprintCallable, Category = "Door") void Close();
	UFUNCTION(BlueprintCallable, Category = "Door") void Toggle(const FVector& InstigatorLocation);
	/** Snap back to the placed pose (InitialOpen), silently. */
	UFUNCTION(BlueprintCallable, Category = "Door") void ResetToInitial();
	UFUNCTION(BlueprintPure, Category = "Door") bool IsOpen() const { return FMath::Abs(Target) > 0.01f; }
	UFUNCTION(BlueprintPure, Category = "Door") bool IsMoving() const { return bMoving; }
	/** Signed open amount: degrees (hinged/overhead) or 0..1 (sliding). */
	float GetCurrentOpen() const { return Current; }
	/** Glass collision per cat.CollisionFixes (solid; off restores the old see-through-and-walk-through pane). */
	void ApplyCollisionFixes();
	/** Cats whose capsule or body spheres the leaf or its glass overlaps at the current pose. */
	TArray<ACatCharacter*> CatsInLeaf() const;
	/** Moves this door stopped short because a cat was in the way (verification). */
	int32 NumBlockedByCat = 0;

	// ICatInteractable
	virtual int32 GetSwipePriority() const override { return 1; }
	virtual bool HandlePawSwipe(ACatCharacter* Swiper, const FVector& PawLocation, const FVector& SwipeDirection) override;

	virtual void Tick(float DeltaSeconds) override;
	virtual void OnConstruction(const FTransform& Transform) override;

	int32 NumToggles = 0;

protected:
	virtual void BeginPlay() override;

private:
	void ApplyPose(float Value);
	void StartMove(float NewTarget);
	void SetAffectsNavigation(bool bAffects);

	FTransform ClosedTransform;
	float Current = 0.f;
	float Start = 0.f;
	float Target = 0.f;
	float MoveT = 0.f;
	float MoveDuration = 0.55f;
	bool bMoving = false;
	float OverheadSign = 1.f;
};
