// Universal surface jumping: continuous perch scanning, exact ballistic launch, ledge mantling.
#pragma once

#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "CatJumpComponent.generated.h"

class ACatCharacter;

USTRUCT(BlueprintType)
struct FCatPerchCandidate
{
	GENERATED_BODY()
	UPROPERTY(BlueprintReadOnly) bool bValid = false;
	UPROPERTY(BlueprintReadOnly) FVector Location = FVector::ZeroVector; // feet position on the perch
	UPROPERTY(BlueprintReadOnly) FVector Normal = FVector::UpVector;
	UPROPERTY(BlueprintReadOnly) float Gain = 0.f;  // Z gain (UU)
	UPROPERTY(BlueprintReadOnly) float Score = 0.f;
	UPROPERTY(BlueprintReadOnly) TWeakObjectPtr<UPrimitiveComponent> Component;
};

DECLARE_DYNAMIC_MULTICAST_DELEGATE_OneParam(FOnCatLanded, bool, bOnPerch);

UCLASS(ClassGroup = (Cat), meta = (BlueprintSpawnableComponent))
class CATSIMULATOR_API UCatJumpComponent : public UActorComponent
{
	GENERATED_BODY()
public:
	UCatJumpComponent();

	// scan parameters (spec 5.3)
	UPROPERTY(EditAnywhere, Category = "Perch") float ScanHalfAngleDeg = 22.f;
	UPROPERTY(EditAnywhere, Category = "Perch") float MaxReach = 260.f;
	UPROPERTY(EditAnywhere, Category = "Perch") float MinGain = -150.f;
	UPROPERTY(EditAnywhere, Category = "Perch") float MaxGain = 215.f;
	UPROPERTY(EditAnywhere, Category = "Perch") float MinNormalZ = 0.68f;
	UPROPERTY(EditAnywhere, Category = "Perch") float MinClearance = 22.f;
	UPROPERTY(EditAnywhere, Category = "Perch") float ElevatedThreshold = 24.f;
	UPROPERTY(EditAnywhere, Category = "Jump") float FreeJumpZVelocity = 370.f;
	UPROPERTY(EditAnywhere, Category = "Jump") float MantleMaxHeight = 35.f;
	UPROPERTY(EditAnywhere, Category = "Jump") float MantleDuration = 0.25f;

	/** Called by input (Spacebar). Uses the current perch target or a free leap. */
	bool RequestJump();
	/** AI / verification: jump to an explicit perch location (feet position). */
	bool JumpToLocation(const FVector& TargetFeet, bool bSkipAnticipation = false);
	/** Lateral dodge hop for fights. */
	bool DodgeHop(const FVector& Direction);
	/** Lunge pounce (crouch + space, or fights). */
	bool Pounce(const FVector& Direction, float Distance = 200.f);

	/** Solve the exact launch velocity from feet start to feet target. */
	/** Cat gravity (spec: g = 1600 UU/s^2). */
	static constexpr float CatGravity_Static() { return 1600.f; }
	static bool SolveBallistic(const FVector& StartFeet, const FVector& TargetFeet, float Gravity, float ClearHeight, FVector& OutVelocity, float& OutTime, float& OutApexZ);
	bool IsArcClear(const FVector& StartFeet, const FVector& Velocity, float Time) const;

	const FCatPerchCandidate& GetCurrentPerch() const { return Perch; }
	bool IsJumping() const { return bInBallistic || bAnticipating; }
	bool IsMantling() const { return bMantling; }
	void NotifyLanded(const FHitResult& Hit);

	/** Scan once now (also used by the verification gate). */
	FCatPerchCandidate ScanForPerch(const FVector& AimDirection) const;
	void SetScanEnabled(bool bEnabled) { bScanEnabled = bEnabled; }

	UPROPERTY(BlueprintAssignable) FOnCatLanded OnLanded;

	// stats for verification
	int32 NumPerchJumps = 0;
	int32 NumPerchLandings = 0;
	FVector LastTargetFeet = FVector::ZeroVector;

	virtual void TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction) override;

protected:
	virtual void BeginPlay() override;

private:
	ACatCharacter* Cat() const;
	FVector FeetLocation() const;
	FVector AimDirection() const;
	void Launch(const FVector& Velocity, bool bBallistic);
	bool TryMantle();
	void UpdateMantle(float Dt);
	void UpdateRing();
	bool ProbePerchAt(const FVector& FeetStart, const FVector& Probe, FCatPerchCandidate& Out) const;

	FCatPerchCandidate Perch;
	float ScanTimer = 0.f;
	bool bScanEnabled = true;
	bool bAnticipating = false;
	float AnticipationLeft = 0.f;
	FVector PendingVelocity = FVector::ZeroVector;
	bool bPendingBallistic = false;
	float PendingClearHeight = 26.f;
	bool bInBallistic = false;
	bool bTargetIsPerch = false;
	float SavedAirControl = 0.35f;
	float SavedBrakingFalling = 0.f;
	float SavedLateralFriction = 0.f;
	bool bMantling = false;
	float MantleT = 0.f;
	FVector MantleStart = FVector::ZeroVector;
	FVector MantleEnd = FVector::ZeroVector;
	float AirTime = 0.f;
};
