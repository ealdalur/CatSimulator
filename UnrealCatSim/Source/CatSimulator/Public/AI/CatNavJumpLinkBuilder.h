// Generates bidirectional UNavLinkCustomComponent "ballistic jump links" between the floor and every perch in
// perches_manifest.json (sofas, counters, dining table, beds, cat trees, sills...). AI cats traverse them with
// the same exact parabolic UCatJumpComponent solve the player uses.
#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "CatNavJumpLinkBuilder.generated.h"

class UNavLinkCustomComponent;

USTRUCT()
struct FCatJumpLinkInfo
{
	GENERATED_BODY()
	UPROPERTY() FName PerchId;
	UPROPERTY() FVector Low = FVector::ZeroVector;
	UPROPERTY() FVector High = FVector::ZeroVector;
};

UCLASS()
class CATSIMULATOR_API ACatNavJumpLinkBuilder : public AActor
{
	GENERATED_BODY()
public:
	ACatNavJumpLinkBuilder();

	UPROPERTY(EditAnywhere, Category = "Links") float MinGain = 24.f;
	UPROPERTY(EditAnywhere, Category = "Links") float MaxGain = 215.f;
	UPROPERTY(EditAnywhere, Category = "Links") float MaxHorizontal = 200.f;
	UPROPERTY(EditAnywhere, Category = "Links") int32 LinksPerPerch = 3;

	/** Build (or rebuild) all links now. Returns number of links. */
	UFUNCTION(BlueprintCallable, Category = "Links") int32 BuildLinks();
	int32 GetNumLinks() const { return Links.Num(); }
	const TArray<FCatJumpLinkInfo>& GetLinkInfo() const { return Info; }

protected:
	virtual void BeginPlay() override;

private:
	void OnLinkReached(UNavLinkCustomComponent* Link, UObject* PathComp, const FVector& DestPoint);
	bool FindFloorNear(const FVector& PerchTop, const FVector2D& Extent, const FVector& Dir, FVector& OutFloor, FVector& OutEdge) const;

	UPROPERTY(Transient) TArray<TObjectPtr<UNavLinkCustomComponent>> Links;
	UPROPERTY() TArray<FCatJumpLinkInfo> Info;
	FTimerHandle RetryTimer;
	int32 Attempts = 0;
};
