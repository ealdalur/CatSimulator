// Cat jumping: the player's charged jump (hold Space; camera pitch sets the launch angle; the walking / running
// velocity carries into the leap) with a predicted trajectory, exact ballistic jumps to a point for AI and tests,
// fight hops and pounces, and ledge mantling.
#pragma once

#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "CatJumpComponent.generated.h"

class ACatCharacter;
struct FCollisionShape;

DECLARE_DYNAMIC_MULTICAST_DELEGATE_OneParam(FOnCatLanded, bool, bOnPerch);

/** Where the predicted jump path ends. */
enum class ECatJumpPathEnd : uint8
{
	None,    // nothing hit within the prediction time (the path just stops)
	Landing, // a walkable surface: the cat lands there
	Blocked, // a wall or a too-steep surface: the cat hits it
};

UCLASS(ClassGroup = (Cat), meta = (BlueprintSpawnableComponent))
class CATSIMULATOR_API UCatJumpComponent : public UActorComponent
{
	GENERATED_BODY()
public:
	UCatJumpComponent();

	// ---- charged jump (player) -------------------------------------------------------------
	/** Launch speed of a tap and of a full charge at a flat angle (UU/s), along the launch angle; the ground velocity is added. */
	UPROPERTY(EditAnywhere, Category = "Jump") float MinLaunchSpeed = 450.f;
	UPROPERTY(EditAnywhere, Category = "Jump") float MaxLaunchSpeed = 800.f;
	/** Full-charge speed at the steepest angle: steep leaps get extra speed (eased in, so flat and medium jumps barely
	 *  change) - 910 reaches 2.5 m up, clearing the 1.7 m yard walls with room to move onto the top. */
	UPROPERTY(EditAnywhere, Category = "Jump") float MaxLaunchSpeedSteep = 910.f;
	/** Seconds of holding for a full charge; a release within TapTime is a tap (weakest jump). */
	UPROPERTY(EditAnywhere, Category = "Jump") float FullChargeTime = 1.f;
	UPROPERTY(EditAnywhere, Category = "Jump") float TapTime = 0.08f;
	/** Fraction of the walking / running velocity carried into the jump. */
	UPROPERTY(EditAnywhere, Category = "Jump") float MomentumCarry = 1.f;
	/** Camera pitch (deg, + = looking up) mapped linearly onto the launch elevation (deg above horizontal). The default
	 *  camera (-12) gives 40 deg; 20 deg up already gives the steepest leap, before the camera arm hits the floor. */
	UPROPERTY(EditAnywhere, Category = "Jump") FVector2D CameraPitchRange = FVector2D(-32.f, 20.f);
	UPROPERTY(EditAnywhere, Category = "Jump") FVector2D LaunchElevationRange = FVector2D(15.f, 80.f);
	/** Elevation for cats without a camera (AI). */
	UPROPERTY(EditAnywhere, Category = "Jump") float DefaultElevationDeg = 40.f;
	/** Crouched, the charge makes a pounce: the same camera control over a lower angle band, its own speeds (no steep
	 *  boost) - a flat, long leap for stalking, e.g. 2.9 m and 28 cm high at full charge from the default camera. */
	UPROPERTY(EditAnywhere, Category = "Pounce") FVector2D PounceElevationRange = FVector2D(10.f, 40.f);
	UPROPERTY(EditAnywhere, Category = "Pounce") float MinPounceSpeed = 420.f;
	UPROPERTY(EditAnywhere, Category = "Pounce") float MaxPounceSpeed = 820.f;
	/** How far ahead (s) the trajectory is predicted. */
	UPROPERTY(EditAnywhere, Category = "Jump") float PredictTime = 2.5f;

	// ---- mantle ----------------------------------------------------------------------------
	UPROPERTY(EditAnywhere, Category = "Mantle") float MinNormalZ = 0.68f;
	UPROPERTY(EditAnywhere, Category = "Mantle") float MantleMaxHeight = 35.f;
	UPROPERTY(EditAnywhere, Category = "Mantle") float MantleDuration = 0.25f;

	/** Space pressed: start charging (crouched: the charge makes a pounce). */
	bool BeginCharge();
	/** Space released: jump with the charge built up so far. */
	bool ReleaseCharge();
	/** Drop a charge without jumping (input lost, possession change, movement locked). */
	void CancelCharge();
	bool IsCharging() const { return bCharging; }
	/** 0 = tap, 1 = full charge. */
	float GetCharge01() const;
	/** An instant tap-strength jump (fight input without an opponent). */
	bool RequestJump();

	/** The launch velocity the charged jump would have right now. */
	FVector ChargedLaunchVelocity(float Charge01) const;
	/** Launch elevation (deg) from the camera pitch. */
	float LaunchElevationDeg() const;

	/** Predicted path of the feet while charging on the ground (world space, start at the cat). */
	bool HasTrajectory() const { return bHasTrajectory; }
	const TArray<FVector>& GetTrajectory() const { return Trajectory; }
	ECatJumpPathEnd GetTrajectoryEnd() const { return TrajectoryEnd; }
	const FVector& GetTrajectoryEndNormal() const { return TrajectoryEndNormal; }

	/** AI / verification: jump to an explicit perch location (feet position). */
	bool JumpToLocation(const FVector& TargetFeet, bool bSkipAnticipation = false);
	/** Lateral dodge hop for fights. */
	bool DodgeHop(const FVector& Direction);
	/** Lunge pounce (crouch + space, or fights). */
	bool Pounce(const FVector& Direction, float Distance = 200.f);

	/** Cat gravity (spec: g = 1600 UU/s^2). */
	static constexpr float CatGravity_Static() { return 1600.f; }
	/** Solve the exact launch velocity from feet start to feet target. */
	static bool SolveBallistic(const FVector& StartFeet, const FVector& TargetFeet, float Gravity, float ClearHeight, FVector& OutVelocity, float& OutTime, float& OutApexZ);
	bool IsArcClear(const FVector& StartFeet, const FVector& Velocity, float Time) const;

	bool IsJumping() const { return bInBallistic || bAnticipating; }
	bool IsMantling() const { return bMantling; }
	void NotifyLanded(const FHitResult& Hit);

	UPROPERTY(BlueprintAssignable) FOnCatLanded OnLanded;

	// stats for verification
	int32 NumPerchJumps = 0;
	int32 NumPerchLandings = 0;
	int32 NumChargedJumps = 0;
	FVector LastTargetFeet = FVector::ZeroVector;

	virtual void TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction) override;

protected:
	virtual void BeginPlay() override;

private:
	ACatCharacter* Cat() const;
	FVector FeetLocation() const;
	FVector AimDirection() const;
	void Launch(const FVector& Velocity, bool bBallistic);
	bool LaunchCharged(float Charge01);
	/** Capsule centre, shape and half height the launch will fly with; true when a crouched pounce stands up for it. */
	bool LaunchStance(FVector& OutCenter, FCollisionShape& OutShape, float& OutHalfH) const;
	void UpdateCharge(float Dt);
	void PredictTrajectory(const FVector& Velocity);
	void SetChargePose(bool bOn);
	bool TryMantle();
	void UpdateMantle(float Dt);

	bool bCharging = false;
	float ChargeHeld = 0.f;
	bool bChargePose = false;
	bool bHasTrajectory = false;
	TArray<FVector> Trajectory;
	ECatJumpPathEnd TrajectoryEnd = ECatJumpPathEnd::None;
	FVector TrajectoryEndNormal = FVector::UpVector;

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
