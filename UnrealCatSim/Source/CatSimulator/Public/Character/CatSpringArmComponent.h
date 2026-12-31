// The player cat's camera boom (cat.MotionFixes 1; 0 is the plain engine spring arm):
//  - the pivot's height follows the cat through a critically damped spring, so steps, kerbs and stoops glide instead of
//    jolting the view (side to side the camera stays tight);
//  - after a collision pulls the camera in, it eases back out instead of popping (it still snaps in at once);
//  - it keeps out of the cat's body: closer than KeepOut it rises over the cat and tilts down onto it, and if it still
//    ends up inside (a low table above), the cat is hidden from the camera for those frames.
#pragma once

#include "CoreMinimal.h"
#include "GameFramework/SpringArmComponent.h"
#include "CatSpringArmComponent.generated.h"

class ACatCharacter;

UCLASS(ClassGroup = (Cat))
class CATSIMULATOR_API UCatSpringArmComponent : public USpringArmComponent
{
	GENERATED_BODY()
public:
	UCatSpringArmComponent();

	/** Spring rate of the pivot's height on the ground / in the air (rad/s; higher follows faster). */
	UPROPERTY(EditAnywhere, Category = "Cat|Camera") float HeightOmegaGround = 7.f;
	UPROPERTY(EditAnywhere, Category = "Cat|Camera") float HeightOmegaAir = 12.f;
	/** The pivot never trails the cat by more than this (cm); a bigger jump (a teleport) snaps. */
	UPROPERTY(EditAnywhere, Category = "Cat|Camera") float HeightMaxLag = 30.f;
	/** How fast the boom grows back after a collision released it (1/s). */
	UPROPERTY(EditAnywhere, Category = "Cat|Camera") float RecoverSpeed = 4.f;
	/** Ease-out while the player is turning the camera: quick, so the boom does not stay short after the obstruction has gone. */
	UPROPERTY(EditAnywhere, Category = "Cat|Camera") float RecoverSpeedSteer = 14.f;
	/** Closer to the body's surface than this (cm), the camera rises over the cat. */
	UPROPERTY(EditAnywhere, Category = "Cat|Camera") float KeepOut = 25.f;
	/** Closer than this after rising (cm), the cat is hidden from the camera. */
	UPROPERTY(EditAnywhere, Category = "Cat|Camera") float HideInside = 3.f;
	/** The boom starts this far over the capsule centre (cm, less where something is above): a fully collapsed boom
	 *  leaves the camera over the cat's head, not inside it. The socket offset is lowered by the same amount. */
	UPROPERTY(EditAnywhere, Category = "Cat|Camera") float PivotLift = 30.f;
	/** When the boom is blocked (the steps behind a cat going down, a low wall), the view tilts up by up to this much
	 *  (deg) to pass over it instead of collapsing; looking ahead along the cat's motion by LookAhead seconds. Only while
	 *  the player leaves the camera alone (AutoAfter seconds without look input) and the cat moves: the player's mouse /
	 *  stick always wins, and a swing in progress is handed over to the control rotation when they take over. */
	UPROPERTY(EditAnywhere, Category = "Cat|Camera") float MaxSwingDeg = 48.f;
	UPROPERTY(EditAnywhere, Category = "Cat|Camera") float LookAhead = 0.3f;
	UPROPERTY(EditAnywhere, Category = "Cat|Camera") float AutoAfter = 0.6f;
	/** What blocks the boom a moment ahead shortens it already, at most this fast (boom fractions per second), so a
	 *  stairwell ceiling or a wall the cat walks under draws the camera in over a few frames instead of in one. */
	UPROPERTY(EditAnywhere, Category = "Cat|Camera") float PreShortenRate = 2.5f;

	/** Verification: this frame's numbers. */
	float GetBodyClearance() const { return LastClearance; }
	float GetRise() const { return Rise; }
	bool IsHidingCat() const { return bHidingCat; }
	float GetCollisionFraction() const { return EaseFrac; }
	float GetSwing() const { return Swing; }
	float GetPreFraction() const { return PreFrac; }
	float GetLift() const { return Lift; }
	bool IsSteering() const { return !bAutoNow; }
	/** No look input for AutoAfter seconds: the camera may adjust its own angle. */
	bool IsAutoMode() const;

	virtual void TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction) override;

protected:
	virtual void UpdateDesiredArmLocation(bool bDoTrace, bool bDoLocationLag, bool bDoRotationLag, float DeltaTime) override;
	virtual FVector BlendLocations(const FVector& DesiredArmLocation, const FVector& TraceHitLocation, bool bHitSomething, float DeltaTime) override;

private:
	ACatCharacter* Cat() const;
	void SetCatHidden(bool bHide);
	/** Boom clear fraction (0..1) from Origin at Rot, as the engine's trace would see it. */
	float ClearFraction(const FVector& Origin, const FRotator& Rot) const;

	bool bHeightInit = false;
	bool bWasWalking = false;
	FVector LastPivot = FVector::ZeroVector;
	/** The step offset (cm) gliding back to zero, and its rate. */
	float SmoothZ = 0.f;
	float SmoothZVel = 0.f;
	float EaseFrac = 1.f;
	float Rise = 0.f;
	float Lift = 0.f;
	float Swing = 0.f;
	float PreFrac = 1.f;
	bool bAutoNow = false;
	FRotator LastView = FRotator::ZeroRotator;
	bool bHasLastView = false;
	float LastLookTime = -100.f;
	bool bOwnRotation = false;
	float LastClearance = 1000.f;
	bool bHidingCat = false;
};
