// Universal paw swipe (LMB): one input, context-resolved target with priority Door > Easter egg > Cat > Props.
#pragma once

#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "CatTypes.h"
#include "CatPawSwipeComponent.generated.h"

class ACatCharacter;

DECLARE_DYNAMIC_MULTICAST_DELEGATE_TwoParams(FOnSwipeResolved, ESwipeTargetKind, Kind, int32, NumHits);

UCLASS(ClassGroup = (Cat), meta = (BlueprintSpawnableComponent))
class CATSIMULATOR_API UCatPawSwipeComponent : public UActorComponent
{
	GENERATED_BODY()
public:
	UCatPawSwipeComponent();

	/** Sweep reach in front of the capsule (UU). */
	UPROPERTY(EditAnywhere, Category = "Swipe") float SweepLength = 48.f;
	UPROPERTY(EditAnywhere, Category = "Swipe") float SweepRadius = 13.f;
	/** Time into the swing at which the sweep fires (s). */
	UPROPERTY(EditAnywhere, Category = "Swipe") float HitTime = 0.07f;
	UPROPERTY(EditAnywhere, Category = "Swipe") float Cooldown = 0.32f;
	UPROPERTY(EditAnywhere, Category = "Swipe") int32 MaxPropHits = 6;
	/** Base impulse for swattable props, scaled by mass (UU/s velocity change ~ this / sqrt(mass)). */
	UPROPERTY(EditAnywhere, Category = "Swipe") float PropImpulse = 260.f;

	bool RequestSwipe();
	bool IsSwiping() const { return bSwinging; }

	/** Performs the resolution sweep immediately (also used by AI & verification). */
	ESwipeTargetKind ResolveSwipe();

	UPROPERTY(BlueprintAssignable) FOnSwipeResolved OnSwipeResolved;

	// stats
	ESwipeTargetKind LastKind = ESwipeTargetKind::None;
	int32 LastNumHits = 0;
	int32 NumSwipes = 0;
	TWeakObjectPtr<AActor> LastTarget;

	virtual void TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction) override;

private:
	ACatCharacter* Cat() const;
	bool bSwinging = false;
	bool bResolved = false;
	bool bRightPaw = false;
	float SwingT = 0.f;
	float CooldownLeft = 0.f;
};
